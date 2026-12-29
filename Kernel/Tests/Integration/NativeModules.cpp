#include <Kernel/Tests/Integration/NativeModules.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Runtime/New.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Modules/EmbeddedModules.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>

namespace Zos::Kernel::Tests::Integration::NativeModules {
    namespace {
        using namespace Memory;

        inline constexpr Processes::ProcessId ModuleProcessId{ 21 };
        inline constexpr Scheduling::ThreadId ModuleThreadId{ 21 };
        inline constexpr Processes::ProcessId RollbackProcessId{ 22 };
        inline constexpr Scheduling::ThreadId RollbackThreadId{ 22 };
        inline constexpr Uint64 KernelStackPages{ 8 };
        inline constexpr VirtualAddress StackBase{ 0x0000000060000000ULL };
        inline constexpr Uint64 StackPages{ 16 };

        constinit Processes::UserProcessInstance g_ModuleProcess{};
        constinit Processes::UserProcessInstance g_RollbackProcess{};

        [[nodiscard]] Executables::UserExecutableLoadOptions Options() noexcept {
            return { .StackBase = StackBase, .StackPageCount = StackPages };
        }

        void VerifyRollback(KernelRuntime& runtime) noexcept {
            const auto error = g_RollbackProcess.Prepare(RollbackProcessId, RollbackThreadId, Executables::ModuleRollbackTestImage(), Options(), KernelStackPages, runtime.Memory.Physical,
                runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, 0, nullptr, &Modules::EmbeddedModuleRepository());

            if (error != Processes::UserProcessLaunchError::ModuleLinkFailed || g_RollbackProcess.ProcessObject().Modules().ModuleCount() != 0 ||
                !g_RollbackProcess.ProcessObject().Modules().RuntimeBootstrap().IsNull())
                Diagnostics::Fatal("ZDL", "failed dependency did not roll back the partial module graph");
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        VerifyRollback(runtime);

        const auto prepare = g_ModuleProcess.Prepare(ModuleProcessId, ModuleThreadId, Executables::ModuleTestImage(),
            Options(), KernelStackPages, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses,
            runtime.Memory.KernelPageMap, 0, nullptr, &Modules::EmbeddedModuleRepository());
        if (prepare != Processes::UserProcessLaunchError::Success)
            Diagnostics::Fatal("ZDL", Processes::UserProcessInstance::Describe(prepare));

        const Modules::ModuleManager& manager = g_ModuleProcess.ProcessObject().Modules();
        if (!manager.IsLinked() || manager.ModuleCount() != 1 || manager.RuntimeBootstrap().IsNull())
            Diagnostics::Fatal("ZDL", "linked module graph did not publish expected state");

        const Modules::LoadedModule& module = manager.Module(0);
        if (module.State != Modules::ModuleState::Loaded || module.SegmentCount < 2 || module.ExportCount == 0)
            Diagnostics::Fatal("ZDL", "loaded ZDL ownership record is incomplete");

        for (Uint64 index = 0; index < module.SegmentCount; index++) {
            const auto& segment = module.Segments[index];
            const PageAccess access = segment.Mapping.Access;
            if (!HasAccess(access, PageAccess::Read) || !HasAccess(access, PageAccess::User) ||
                HasAccess(access, PageAccess::Global) ||
                (HasAccess(access, PageAccess::Write) && HasAccess(access, PageAccess::Execute)))
                Diagnostics::Fatal("ZDL", "module segment violates final permission policy");

            for (Uint64 page = 0; page < segment.Virtual.PageCount; page++)
                if (runtime.Memory.KernelPageMap.IsMapped(segment.Virtual.Base + page * PageSize))
                    Diagnostics::Fatal("ZDL", "module mapping leaked into the kernel address space");
        }

        const auto start = g_ModuleProcess.Start(runtime.Scheduling.BootstrapScheduler);
        if (start != Processes::UserProcessLaunchError::Success)
            Diagnostics::Fatal("ZDL", Processes::UserProcessInstance::Describe(start));

        const Uint64 deadline = runtime.Time.Clock.Nanoseconds() + 1'000'000'000ULL;
        while (g_ModuleProcess.ProcessObject().State() != Processes::ProcessState::Terminated) {
            if (runtime.Time.Clock.Nanoseconds() >= deadline)
                Diagnostics::Fatal("ZDL", "module test process timed out");

            __asm__ volatile("pause");
        }

        if (!g_ModuleProcess.ProcessObject().ExitRecord().Valid || g_ModuleProcess.ProcessObject().ExitRecord().Status != 0)
            Diagnostics::Fatal("ZDL", "module import or initializer returned an unexpected result");

        if (!g_ModuleProcess.Reclaim() || !g_RollbackProcess.ResourcesReclaimed())
            Diagnostics::Fatal("ZDL", "module launch reclamation failed");
        // Reuse storage only after the process and thread owner references drain.
        alignas(Processes::UserProcessInstance) static Uint8 storage[sizeof(Processes::UserProcessInstance)]{};
        Memory::PhysicalMemoryStatistics physical{};
        Memory::KernelHeapStatistics heap{};
        Memory::VirtualAddressAllocatorStatistics addresses{};
        Architecture::AMD64::PageMapStatistics paging{};
        for (Uint64 cycle = 0; cycle < 4; ++cycle) {
            auto* instance = new (storage) Processes::UserProcessInstance{};
            if (instance->Prepare(0x1100, 0x1100, Executables::ModuleTestImage(), Options(), KernelStackPages,
                runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap,
                0, nullptr, &Modules::EmbeddedModuleRepository()) != Processes::UserProcessLaunchError::Success ||
                instance->Start(runtime.Scheduling.BootstrapScheduler) != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("ZDL", "repeat launch failed");
            const auto end = runtime.Time.Clock.Nanoseconds() + 1'000'000'000ULL;
            while (instance->ProcessObject().State() != Processes::ProcessState::Terminated) {
                if (runtime.Time.Clock.Nanoseconds() >= end) Diagnostics::Fatal("ZDL", "repeat launch timed out");
                __asm__ volatile("pause");
            }
            if (!instance->ProcessObject().ExitRecord().Valid || instance->ProcessObject().ExitRecord().Status != 0 ||
                !instance->Reclaim() || !instance->ResourcesReclaimed() ||
                instance->ProcessObject().LifecycleState() != Objects::ObjectState::Destroyed ||
                instance->MainThread().LifecycleState() != Objects::ObjectState::Destroyed)
                Diagnostics::Fatal("ZDL", "repeat launch reclamation failed");
            instance->~UserProcessInstance();
            const auto p = runtime.Memory.Physical.Statistics();
            const auto h = runtime.Memory.Heap.Statistics();
            const auto a = runtime.Memory.KernelAddresses.Statistics();
            const auto m = runtime.Memory.KernelPageMap.Statistics();
            if (cycle < 2) { physical = p; heap = h; addresses = a; paging = m; }
            else if (p.FreePages != physical.FreePages || p.AllocatedPages != physical.AllocatedPages ||
                h.AllocationCount != heap.AllocationCount || h.RequestedBytes != heap.RequestedBytes ||
                a.ReservedPages != addresses.ReservedPages || a.ActiveReservations != addresses.ActiveReservations ||
                m.TablePages != paging.TablePages || m.MappedPages != paging.MappedPages)
                Diagnostics::Fatal("ZDL", "repeat launch leaked backing or metadata");
        }
        Diagnostics::Write("[zOS/Process] Repeated native process and ZDL reclamation verified.\n");
        Diagnostics::Write("[zOS/ZDL] Native ZDL imports, initialization, permissions, and rollback verified.\n");
    }
}
