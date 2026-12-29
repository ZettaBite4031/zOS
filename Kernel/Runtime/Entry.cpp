#include <Kernel/Runtime/Entry.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Scheduling/SchedulerState.hpp>
#include <Kernel/Services/ServiceManager.hpp>
#include <Kernel/Time/LocalApicTimer.hpp>

namespace Zos::Kernel::Runtime {
    namespace {
        inline constexpr Scheduling::ThreadId WorkerId{ 0xFFFFFFFFFFFFFFFDULL };

        void PollServices(void* context) noexcept {
            auto& state = *static_cast<State*>(context);
            if (!Architecture::AMD64::InterruptsEnabled() || state.Scheduler->CurrentThread() != &state.Worker)
                Diagnostics::Fatal("Runtime", "service supervision executed outside its worker");

            const auto error = state.Services->Poll(*state.Scheduler);
            if (error != Services::ServiceManagerError::Success)
                Diagnostics::Fatal("Service", Services::ServiceManager::Describe(error));

            state.Services->ReclaimTerminated();
            ++state.PollCount;
            if (!state.Entered && state.Work.WakeCount() >= 2 &&
                state.Scheduler->IdleDispatchCount() > state.IdleBaseline) {
                if (state.Bootstrap->State() != Scheduling::ThreadState::Terminated ||
                    state.Bootstrap->HasContext() || !state.Scheduler->Validate())
                    Diagnostics::Fatal("Runtime", "bootstrap retirement or worker scheduling state invalid");
                state.Entered = true;
                Diagnostics::Write("[zOS/Runtime] Bootstrap retired; IRQ-submitted supervision slept and woke repeatedly.\n");
                Diagnostics::Write("[zOS/Kernel] Permanent kernel runtime entered.\n");
            }
        }

        // Called by the BSP LAPIC timer with IF clear, before preemption.
        // It publishes work only; service policy is evaluated in thread context.
        void OnTick(void* context) noexcept {
            auto& state = *static_cast<State*>(context);
            const auto result = state.Work.Submit({ &PollServices, &state });
            if (result != WorkSubmission::Accepted && result != WorkSubmission::Coalesced)
                Diagnostics::Fatal("Runtime", "service supervision work could not be published");
        }

        [[noreturn]] void WorkerEntry(void* context) noexcept {
            auto& state = *static_cast<State*>(context);
            if (!state.Bootstrap->ReclaimExecution() || !state.BootstrapStack->Release())
                Diagnostics::Fatal("Runtime", "bootstrap reclamation failed");
            Diagnostics::Write("[zOS/Runtime] Bootstrap execution resources reclaimed.\n");
            for (;;) {
                const WorkItem work = state.Work.WaitForWork();
                if (work.Function == nullptr || !Architecture::AMD64::InterruptsEnabled())
                    Diagnostics::Fatal("Runtime", "invalid deferred work execution context");
                work.Function(work.Context);
            }
        }
    }

    [[noreturn]] void Enter(State& state, Services::ServiceManager& services, Processes::Process& process,
        Memory::State& memory, Scheduling::State& scheduling, Time::LocalApicTimer& timer) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        auto& scheduler = scheduling.BootstrapScheduler;
        if (state.Scheduler != nullptr || !scheduler.IsLocal() || !scheduler.PreemptionEnabled() ||
            scheduler.CurrentThread() != &scheduling.BootstrapThread || !scheduler.Validate())
            Diagnostics::Fatal("Runtime", "invalid permanent runtime transition");

        state.Scheduler = &scheduler;
        state.Services = &services;
        state.Bootstrap = &scheduling.BootstrapThread;
        state.BootstrapStack = &memory.PrimaryStack;
        state.IdleBaseline = scheduler.IdleDispatchCount();

        const auto error = state.Worker.InitializeKernel(WorkerId, process, &WorkerEntry, &state,
            memory.Physical, memory.KernelAddresses, memory.KernelPageMap, 8);
        if (error != Scheduling::ThreadInitializationError::Success)
            Diagnostics::Fatal("Thread", Scheduling::Thread::Describe(error));

        if (!state.Work.Initialize(scheduler, state.Worker) ||
            scheduler.RegisterThread(state.Worker) != Scheduling::SchedulerRegistrationError::Success ||
            !timer.BindTickWork(&OnTick, &state))
            Diagnostics::Fatal("Runtime", "failed to publish deferred system worker");

        // No bootstrap stack frame may be resumed after this point. The
        // completion marker comes from the worker only after real IRQ wakes.
        scheduler.TerminateCurrent();
    }
}
