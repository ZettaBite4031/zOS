#include <Kernel/Tests/Integration/MemorySerialization.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Tests::Integration::MemorySerialization {
    namespace {
        using namespace Memory;

        struct Worker final {
            KernelRuntime* Runtime{};
            Uint64 Index{};
            PhysicalAddress LivePhysical{};
            VirtualAddress LiveVirtual{};
            void* LiveHeap{};
            Scheduling::Thread Thread{};
        };

        constinit Worker g_Workers[2]{};

        void Require(bool condition, const char* message) noexcept {
            if (!condition) Diagnostics::Fatal("Memory", message);
        }

        void Entry(void* argument) noexcept {
            auto& worker = *static_cast<Worker*>(argument);
            auto& runtime = *worker.Runtime;
            auto& peer = g_Workers[1 - worker.Index];
            for (Uint64 iteration = 0; iteration < 64; ++iteration) {
                PhysicalAllocation backing{};
                VirtualReservation reservation{};
                void* heap{};
                Require(runtime.Memory.Physical.AllocatePage(backing) == PhysicalAllocationError::Success, "stress physical allocation failed");
                Require(runtime.Memory.KernelAddresses.Reserve(1, reservation) == VirtualAllocationError::Success, "stress virtual reservation failed");
                Require(runtime.Memory.Heap.Allocate(128, heap) == KernelHeapError::Success, "stress heap allocation failed");
                Require(runtime.Memory.KernelPageMap.MapPage(reservation.Base(), backing.Base(),
                    { PageAccess::Read | PageAccess::Write | PageAccess::Global, CachePolicy::WriteBack }) == Architecture::AMD64::MappingError::Success,
                    "stress page mapping failed");
                {
                    Architecture::AMD64::ScopedInterruptDisable guard{};
                    Require(backing.Base() != peer.LivePhysical && reservation.Base() != peer.LiveVirtual && heap != peer.LiveHeap,
                        "preempted allocators published duplicate live ownership");
                    worker.LivePhysical = backing.Base();
                    worker.LiveVirtual = reservation.Base();
                    worker.LiveHeap = heap;
                }
                const Uint64 tag = 0x5A4F5341544F4D49ULL ^ (worker.Index << 48) ^ iteration;
                auto* physical = reinterpret_cast<volatile Uint64*>(Layout::DirectMapAddress(backing.Base()).Value());
                auto* mapped = reinterpret_cast<volatile Uint64*>(reservation.Base().Value());
                auto* bytes = static_cast<volatile Uint64*>(heap);
                physical[0] = tag;
                physical[PageSize / sizeof(Uint64) - 1] = ~tag;
                bytes[0] = tag;
                bytes[15] = ~tag;
                const Uint64 tick = runtime.Time.Timer.InterruptCount();
                while (runtime.Time.Timer.InterruptCount() - tick < 3) __asm__ volatile("pause" ::: "memory");
                Require(mapped[0] == tag && physical[PageSize / sizeof(Uint64) - 1] == ~tag && bytes[0] == tag && bytes[15] == ~tag,
                    "live allocation contents changed across preemption");
                {
                    Architecture::AMD64::ScopedInterruptDisable guard{};
                    worker.LivePhysical = {};
                    worker.LiveVirtual = {};
                    worker.LiveHeap = nullptr;
                }
                Require(runtime.Memory.KernelPageMap.UnmapPage(reservation.Base()) == Architecture::AMD64::MappingError::Success, "stress unmap failed");
                Require(runtime.Memory.KernelAddresses.Release(reservation) == VirtualAllocationError::Success, "stress virtual release failed");
                Require(runtime.Memory.Physical.Release(backing) == PhysicalAllocationError::Success, "stress physical release failed");
                Require(runtime.Memory.Heap.Free(heap) == KernelHeapError::Success, "stress heap release failed");
            }
            Architecture::AMD64::ScopedInterruptDisable guard{};
            runtime.Scheduling.BootstrapScheduler.TerminateCurrent();
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        for (Uint64 index = 0; index < 2; ++index) {
            auto& worker = g_Workers[index];
            worker.Runtime = &runtime;
            worker.Index = index;
            Require(worker.Thread.InitializeKernel(60 + index, runtime.Processes.KernelProcess, &Entry, &worker,
                runtime.Memory.Physical, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, 8) == Scheduling::ThreadInitializationError::Success,
                "stress worker preparation failed");
            Require(runtime.Scheduling.BootstrapScheduler.RegisterThread(worker.Thread) == Scheduling::SchedulerRegistrationError::Success,
                "stress worker registration failed");
        }
        const Uint64 start = runtime.Time.Clock.Nanoseconds();
        while (g_Workers[0].Thread.State() != Scheduling::ThreadState::Terminated || g_Workers[1].Thread.State() != Scheduling::ThreadState::Terminated) {
            Require(runtime.Time.Clock.Nanoseconds() - start < 8'000'000'000ULL, "allocator preemption stress timed out");
            __asm__ volatile("pause" ::: "memory");
        }
        Require(runtime.Memory.Heap.Validate() && runtime.Memory.KernelAddresses.Validate() && runtime.Memory.KernelPageMap.Validate(),
            "allocator metadata was corrupted by preemption stress");
        for (auto& worker : g_Workers)
            Require(worker.Thread.ReclaimExecution(), "stress worker reclamation failed");
        Diagnostics::Write("[zOS/Memory] BSP allocator preemption stress verified.\n");
    }
}
