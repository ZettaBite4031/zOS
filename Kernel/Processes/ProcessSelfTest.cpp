#include <Kernel/Processes/ProcessSelfTest.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>
#include <Kernel/Runtime/New.hpp>

namespace Zos::Kernel::Processes::SelfTest {
    namespace {
        inline constexpr Memory::VirtualAddress ProbeAddress{ 0x0000010000000000ULL };
        inline constexpr Uint64 ProbeValue{ 0x5A4F535041434531ULL };
    }

    void VerifyLifecycle(Memory::State& memory) noexcept {
        if (memory.PrimaryStack.Release() || memory.KernelPageMap.DestroyRuntime())
            Diagnostics::Fatal("Process", "active or permanent execution resources were reclaimable");
        alignas(UserProcessInstance) static Uint8 storage[sizeof(UserProcessInstance)]{};
        const Executables::UserExecutableLoadOptions options{
            .StackBase = Memory::VirtualAddress(0x0000000070001000ULL), .StackPageCount = 4,
        };
        const Uint8 invalid_image[64]{};
        Memory::PhysicalMemoryStatistics physical{};
        Memory::KernelHeapStatistics heap{};
        Memory::VirtualAddressAllocatorStatistics addresses{};
        Architecture::AMD64::PageMapStatistics paging{};
        for (Uint64 cycle = 0; cycle < 5; ++cycle) {
            for (Uint64 scenario = 0; scenario < 3; ++scenario) {
                auto* instance = new (storage) UserProcessInstance{};
                const auto image = scenario == 1 ? Executables::ExecutableImageView{ invalid_image, sizeof(invalid_image) } :
                    Executables::SystemServiceImage();
                const auto error = instance->Prepare(0x1000, 0x1000, image, options,
                    scenario == 2 ? ~Uint64{0} : 8, memory.Physical, memory.Heap, memory.KernelAddresses, memory.KernelPageMap);
                if (scenario == 0) {
                    Objects::ObjectReference<Process> process{};
                    Objects::ObjectReference<Scheduling::Thread> thread{};
                    if (error != UserProcessLaunchError::Success ||
                        !Objects::ObjectReference<Process>::Acquire(instance->ProcessObject(), process) ||
                        !Objects::ObjectReference<Scheduling::Thread>::Acquire(instance->MainThread(), thread) ||
                        instance->ProcessObject().ReleaseOwner() || instance->MainThread().ReleaseOwner() ||
                        !instance->Reclaim() ||
                        instance->ProcessObject().LifecycleState() != Objects::ObjectState::Closing ||
                        instance->MainThread().LifecycleState() != Objects::ObjectState::Closing ||
                        instance->ProcessObject().Id() != 0x1000 || instance->MainThread().Id() != 0x1000)
                        Diagnostics::Fatal("Process", "prepared instance ownership or teardown failed");
                    thread.Reset();
                    process.Reset();
                    if (instance->ProcessObject().LifecycleState() != Objects::ObjectState::Destroyed ||
                        instance->MainThread().LifecycleState() != Objects::ObjectState::Destroyed)
                        Diagnostics::Fatal("Process", "final process/thread reference failed to drain");
                } else if (error != (scenario == 1 ? UserProcessLaunchError::ImageLoadFailed : UserProcessLaunchError::ThreadInitializationFailed)) {
                    Diagnostics::Fatal("Process", "unexpected launch rollback result");
                }
                if (!instance->ResourcesReclaimed() || instance->ProcessObject().AddressSpace() != nullptr ||
                    instance->MainThread().Stack() != nullptr || instance->Reclaim())
                    Diagnostics::Fatal("Process", "launch teardown left resources or allowed double reclaim");
                instance->~UserProcessInstance();
            }
            const auto current_physical = memory.Physical.Statistics();
            const auto current_heap = memory.Heap.Statistics();
            const auto current_addresses = memory.KernelAddresses.Statistics();
            const auto current_paging = memory.KernelPageMap.Statistics();
            if (cycle < 2) {
                physical = current_physical;
                heap = current_heap;
                addresses = current_addresses;
                paging = current_paging;
            } else if (physical.AllocatedPages != current_physical.AllocatedPages || physical.FreePages != current_physical.FreePages ||
                heap.AllocationCount != current_heap.AllocationCount || heap.RequestedBytes != current_heap.RequestedBytes ||
                addresses.ReservedPages != current_addresses.ReservedPages || addresses.ActiveReservations != current_addresses.ActiveReservations ||
                paging.TablePages != current_paging.TablePages || paging.MappedPages != current_paging.MappedPages ||
                !memory.Heap.Validate() || !memory.KernelAddresses.Validate() || !memory.KernelPageMap.Validate()) {
                Diagnostics::Fatal("Process", "repeated launch rollback leaked resources");
            }
        }
        Diagnostics::Write("[zOS/Process] Prepared launch rollback and reclamation verified.\n");
    }

    void VerifyKernelProcess(Process& process, Architecture::AMD64::PageMap& kernel_page_map) noexcept {
        const auto& object = static_cast<const Objects::Object&>(process);

        if (!process.IsInitialized() || process.Id() != 0 || process.State() != ProcessState::Active ||
            process.ThreadCount() != 0 || process.OwnsAddressSpace() || process.AddressSpace() != &kernel_page_map ||
            !object.IsObjectInitialized() || object.Type() != Objects::ObjectType::Process || object.Id() == 0 ||
            object.ReferenceCount() != 1 || !process.Handles().IsInitialized() || process.Handles().ActiveCount() != 0 ||
            !process.Handles().Validate() || process.Mappings().IsInitialized())
            Diagnostics::Fatal("Process", "kernel process initial state is invalid");

        Diagnostics::Write("[zOS/Process] Kernel process object and handle table verified.\n");
    }

    void VerifyIsolatedAddressSpace(Process& process, Memory::State& memory) noexcept {
        using namespace Memory;

        auto* process_space = process.AddressSpace();

        const auto& object = static_cast<const Objects::Object&>(process);

        if (!process.IsInitialized() || !process.OwnsAddressSpace() || process.State() != ProcessState::Active ||
            process_space == nullptr || process_space->RootTable() == memory.KernelPageMap.RootTable() ||
            !object.IsObjectInitialized() || object.Type() != Objects::ObjectType::Process || object.Id() == 0 ||
            object.ReferenceCount() != 1 || !process.Handles().IsInitialized() || process.Handles().ActiveCount() != 0 ||
            !process.Handles().Validate() || !process.Mappings().IsInitialized() || process.Mappings().ViewCount() != 0 ||
            !process.Mappings().Validate())
            Diagnostics::Fatal("Process", "isolated process ownership state is invalid");

        if (memory.KernelPageMap.IsMapped(ProbeAddress) || process_space->IsMapped(ProbeAddress))
            Diagnostics::Fatal("Process", "private test address is not initially isolated");

        PhysicalAllocation private_page{};

        const auto allocation_error = memory.Physical.AllocatePage(private_page);
        if (allocation_error != PhysicalAllocationError::Success)
            Diagnostics::Fatal("Process", PhysicalMemoryManager::Describe(allocation_error));

        const VirtualAddress direct = Layout::DirectMapAddress(private_page.Base());
        if (direct.IsNull())
            Diagnostics::Fatal("Process", "private test page is outside the direct map");

        auto* direct_value = reinterpret_cast<volatile Uint64*>(direct.Value());

        *direct_value = ProbeValue;

        const MappingOptions user_private{
            .Access = PageAccess::Read | PageAccess::Write | PageAccess::User,
            .Cache = CachePolicy::WriteBack,
        };

        const auto mapping_error = process_space->MapPage(ProbeAddress, private_page.Base(), user_private);
        if (mapping_error != Architecture::AMD64::MappingError::Success)
            Diagnostics::Fatal("Process", Architecture::AMD64::PageMap::Describe(mapping_error));

        const auto translation = process_space->Translate(ProbeAddress);
        if (!translation.Mapped || translation.Physical != private_page.Base() ||
            !HasAccess(translation.Options.Access, PageAccess::Read) ||
            !HasAccess(translation.Options.Access, PageAccess::Write) ||
            !HasAccess(translation.Options.Access, PageAccess::User) ||
            HasAccess(translation.Options.Access, PageAccess::Execute) ||
            HasAccess(translation.Options.Access, PageAccess::Global) ||
            memory.KernelPageMap.IsMapped(ProbeAddress) || *direct_value != ProbeValue)
            Diagnostics::Fatal("Process", "private user mapping failed isolation validation");

        if (process_space->UnmapPage(ProbeAddress ) !=Architecture::AMD64::MappingError::Success)
            Diagnostics::Fatal("Process", "failed to unmap process isolation probe");

        if (memory.Physical.Release(private_page) != PhysicalAllocationError::Success)
            Diagnostics::Fatal("Process", "failed to release process isolation probe");

        Diagnostics::Write("[zOS/Process] Independent process address space established.\n");
        Diagnostics::Write("[zOS/Process] Private user mapping isolation verified.\n");
    }
}
