#include <Kernel/Scheduling/SchedulerSelfTest.hpp>
#include <Kernel/Kernel.hpp>

#include <Kernel/Architecture/AMD64/ProcessorLocal.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Synchronization/Timer.hpp>
#include <Kernel/Synchronization/Mutex.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Scheduling::SelfTest {
    namespace {
        using namespace Memory;
        using namespace Architecture::AMD64;

        inline constexpr ThreadId WorkerThreadId{ 1 };
        inline constexpr Uint64 WorkerStackPages{ 8 };
        inline constexpr Uint64 RoundRobinRounds{ 4 };
        inline constexpr Uint64 MinimumPreemptions{ 6 };
        inline constexpr Uint64 PreemptionTimeoutNanoseconds{ 1'000'000'000ULL };

        constinit Thread g_WorkerThread{};
        constinit Synchronization::Timer g_IdleWakeTimer{};

        constinit Thread g_ClosureWorker{};
        constinit Synchronization::Timer g_ClosureTimer{};
        volatile bool g_CancellationObserved{};

        [[noreturn]] void ClosureWorkerEntry(void* context) noexcept {
            auto& runtime = *static_cast<KernelRuntime*>(context);
            auto& scheduler = runtime.Scheduling.BootstrapScheduler;
            using Error = Synchronization::SynchronizationError;
            if (g_ClosureTimer.Wait(scheduler) != Error::Cancelled)
                Diagnostics::Fatal("Timer", "cancelled wait returned the wrong completion");
            g_CancellationObserved = true;
            if (g_ClosureTimer.Wait(scheduler) != Error::Closed)
                Diagnostics::Fatal("Timer", "closed wait returned the wrong completion");
            ScopedInterruptDisable guard{};
            scheduler.TerminateCurrent();
        }

        void VerifyClosure(KernelRuntime& runtime) noexcept {
            using Error = Synchronization::SynchronizationError;
            auto& scheduler = runtime.Scheduling.BootstrapScheduler;
            const Uint64 blocked_before = scheduler.BlockedCount();
            if (g_ClosureTimer.Initialize() != Error::Success ||
                g_ClosureTimer.Arm(runtime.Time.Clock, 60'000'000'000ULL) != Error::Success ||
                g_ClosureWorker.InitializeKernel(0x1220, runtime.Processes.KernelProcess, &ClosureWorkerEntry, &runtime,
                    runtime.Memory.Physical, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, WorkerStackPages) != ThreadInitializationError::Success ||
                scheduler.RegisterThread(g_ClosureWorker) != SchedulerRegistrationError::Success)
                Diagnostics::Fatal("Timer", "closure worker preparation failed");
            auto deadline = runtime.Time.Clock.Nanoseconds() + PreemptionTimeoutNanoseconds;
            while (g_ClosureWorker.State() != ThreadState::Blocked || g_ClosureTimer.WaiterCount() != 1) {
                if (runtime.Time.Clock.Nanoseconds() >= deadline) Diagnostics::Fatal("Timer", "cancel test did not block");
                __asm__ volatile("pause");
            }
            if (g_ClosureTimer.Cancel(scheduler) != Error::Success)
                Diagnostics::Fatal("Timer", "timer cancellation failed");
            deadline = runtime.Time.Clock.Nanoseconds() + PreemptionTimeoutNanoseconds;
            while (!g_CancellationObserved || g_ClosureWorker.State() != ThreadState::Blocked || g_ClosureTimer.WaiterCount() != 1) {
                if (runtime.Time.Clock.Nanoseconds() >= deadline) Diagnostics::Fatal("Timer", "cancelled waiter did not reblock");
                __asm__ volatile("pause");
            }
            {
                ScopedInterruptDisable guard{};
                if (g_ClosureTimer.Arm(runtime.Time.Clock, 60'000'000'000ULL) != Error::Success ||
                    g_ClosureTimer.Close(scheduler) != Error::Success || g_ClosureTimer.IsArmed() ||
                    g_ClosureTimer.WaiterCount() != 0 || !g_ClosureTimer.ReleaseOwner() ||
                    g_ClosureTimer.ReferenceCount() != 1)
                    Diagnostics::Fatal("Timer", "timer closure failed to unlink armed and wait queues");
            }
            deadline = runtime.Time.Clock.Nanoseconds() + PreemptionTimeoutNanoseconds;
            while (g_ClosureWorker.State() != ThreadState::Terminated) {
                if (runtime.Time.Clock.Nanoseconds() >= deadline) Diagnostics::Fatal("Timer", "closed waiter did not retire");
                __asm__ volatile("pause");
            }
            if (g_ClosureTimer.LifecycleState() != Objects::ObjectState::Destroyed ||
                g_ClosureTimer.ReferenceCount() != 0 || !g_ClosureWorker.ReclaimExecution() ||
                scheduler.BlockedCount() != blocked_before || !scheduler.Validate())
                Diagnostics::Fatal("Timer", "closed timer or thread leaked references");
            Diagnostics::Write("[zOS/Sync] Timer cancellation and close drained blocked operations.\n");
        }

        bool g_WorkerEntered{};
        bool g_WorkerStackVerified{};
        volatile Uint64 g_RoundRobinIterations{};
        volatile Uint64 g_PreemptionIterations{};
        volatile bool g_PreemptionComplete{};

        [[noreturn]] void WorkerEntry(void* context) noexcept {
            if (context == nullptr)
                Diagnostics::Fatal("Thread", "scheduler test worker received a null context");

            auto& runtime = *static_cast<KernelRuntime*>(context);

            ProcessorLocal* processor = CurrentProcessor();

            if (processor != &runtime.Platform.BootstrapProcessor ||
                processor->CurrentThread != &g_WorkerThread)
                Diagnostics::Fatal("Thread", "scheduler test worker does not own the current processor");

            Uint64 rsp{};
            __asm__ volatile("movq %%rsp, %0" : "=r"(rsp));

            const Memory::KernelStack* stack = g_WorkerThread.Stack();

            if (stack == nullptr || !stack->Contains(VirtualAddress(rsp)))
                Diagnostics::Fatal("Thread", "scheduler test worker is not executing on its own stack");

            g_WorkerEntered = true;
            g_WorkerStackVerified = true;

            Diagnostics::Write("[zOS/Thread] Worker thread entered on dedicated stack.\n");

            const auto switch_error = g_WorkerThread.SwitchTo(runtime.Scheduling.BootstrapThread);
            if (switch_error != ThreadSwitchError::Success)
                Diagnostics::Fatal("Thread", Thread::Describe(switch_error));

            processor = CurrentProcessor();
            if (processor != &runtime.Platform.BootstrapProcessor ||
                processor->CurrentThread != &g_WorkerThread ||
                processor->LocalScheduler == nullptr ||
                !processor->LocalScheduler->IsInitialized())
                Diagnostics::Fatal("Scheduler", "scheduler test worker resumed without a valid local scheduler");

            Diagnostics::Write("[zOS/Scheduler] Worker thread joined scheduler rotation.\n");

            for (;;) {
                processor = CurrentProcessor();

                if (processor == nullptr || processor->LocalScheduler == nullptr)
                    Diagnostics::Fatal("Scheduler", "scheduler test worker lost its local scheduler");

                if (processor->LocalScheduler->PreemptionEnabled()) {
                    __asm__ volatile("sti" ::: "memory");

                    while (!g_PreemptionComplete) {
                        g_PreemptionIterations = g_PreemptionIterations + 1;
                        __asm__ volatile("pause");
                    }

                    Architecture::AMD64::ScopedInterruptDisable guard{};
                    // Bootstrap has already attached itself to the timer wait
                    // queue. Arm only now, with IF clear, so it cannot become
                    // runnable before this worker selects the idle target.
                    if (g_IdleWakeTimer.Arm(runtime.Time.Clock, 100'000'000ULL) != Synchronization::SynchronizationError::Success)
                        Diagnostics::Fatal("Scheduler", "idle wake timer arm failed");
                    processor->LocalScheduler->TerminateCurrent();
                }

                g_RoundRobinIterations = g_RoundRobinIterations + 1;

                const auto yield_error = processor->LocalScheduler->Yield();
                if (yield_error != SchedulerYieldError::Success)
                    Diagnostics::Fatal("Scheduler", Scheduler::Describe(yield_error));

                processor = CurrentProcessor();
                if (processor != &runtime.Platform.BootstrapProcessor ||
                    processor->CurrentThread != &g_WorkerThread ||
                    processor->LocalScheduler != &runtime.Scheduling.BootstrapScheduler)
                    Diagnostics::Fatal("Scheduler", "scheduler test worker resumed with invalid scheduler ownership");
            }
        }
    }

    void PrepareWorker(KernelRuntime& runtime) noexcept {
        const auto error = g_WorkerThread.InitializeKernel(WorkerThreadId, runtime.Processes.KernelProcess, &WorkerEntry, &runtime,
            runtime.Memory.Physical, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, WorkerStackPages);

        if (error != ThreadInitializationError::Success)
            Diagnostics::Fatal("Thread", Thread::Describe(error));

        const Memory::KernelStack* worker_stack = g_WorkerThread.Stack();
        if (!g_WorkerThread.IsInitialized() ||
            g_WorkerThread.Id() != WorkerThreadId ||
            g_WorkerThread.State() != ThreadState::Ready ||
            g_WorkerThread.OwningProcess() != &runtime.Processes.KernelProcess ||
            g_WorkerThread.Entry() != &WorkerEntry ||
            g_WorkerThread.EntryContext() != &runtime ||
            !g_WorkerThread.OwnsStack() || worker_stack == nullptr ||
            worker_stack == &runtime.Memory.PrimaryStack)
            Diagnostics::Fatal("Thread", "scheduler test worker state is invalid");

        if (!worker_stack->IsInitialized() ||
            worker_stack->UsableSpan().PageCount != WorkerStackPages ||
            runtime.Memory.KernelPageMap.IsMapped(worker_stack->LowerGuard()) ||
            runtime.Memory.KernelPageMap.IsMapped(worker_stack->UpperGuard()))
            Diagnostics::Fatal("Thread", "scheduler test worker stack validation failed");

        if (runtime.Memory.PrimaryStack.Contains(worker_stack->Bottom()) ||
            worker_stack->Contains(runtime.Memory.PrimaryStack.Bottom()))
            Diagnostics::Fatal("Thread", "kernel thread stacks overlap");

        Diagnostics::Write("[zOS/Thread] Kernel thread foundation established.\n");
        if (runtime.Processes.KernelProcess.ThreadCount() != 2 ||
            !runtime.Processes.KernelProcess.OwnsThread(runtime.Scheduling.BootstrapThread) ||
            !runtime.Processes.KernelProcess.OwnsThread(g_WorkerThread))
            Diagnostics::Fatal("Process", "kernel process thread membership is invalid");

        Diagnostics::Write("[zOS/Process] Kernel process thread membership verified.\n");
        Diagnostics::Write("[zOS/Process] Threads: ");
        Diagnostics::WriteDecimal(runtime.Processes.KernelProcess.ThreadCount());
        Diagnostics::Write("\n");
    }

    void VerifyCooperativeSwitch(KernelRuntime& runtime) noexcept {
        g_WorkerEntered = false;
        g_WorkerStackVerified = false;

        ProcessorLocal* processor = CurrentProcessor();
        if (processor != &runtime.Platform.BootstrapProcessor ||
            processor->CurrentThread != &runtime.Scheduling.BootstrapThread)
            Diagnostics::Fatal("Thread", "bootstrap thread is not current before context-switch test");

        Uint64 rsp_before{};
        __asm__ volatile("movq %%rsp, %0" : "=r"(rsp_before));

        if (!runtime.Memory.PrimaryStack.Contains(VirtualAddress(rsp_before)))
            Diagnostics::Fatal("Thread", "bootstrap thread is not executing on the primary stack");

        const auto switch_error = runtime.Scheduling.BootstrapThread.SwitchTo(g_WorkerThread);
        if (switch_error != ThreadSwitchError::Success)
            Diagnostics::Fatal("Thread", Thread::Describe(switch_error));

        if (!g_WorkerEntered || !g_WorkerStackVerified)
            Diagnostics::Fatal("Thread", "scheduler test worker did not execute successfully");

        processor = CurrentProcessor();
        if (processor != &runtime.Platform.BootstrapProcessor ||
            processor->CurrentThread != &runtime.Scheduling.BootstrapThread ||
            runtime.Scheduling.BootstrapThread.State() != ThreadState::Running ||
            g_WorkerThread.State() != ThreadState::Ready ||
            !runtime.Scheduling.BootstrapThread.HasContext() ||
            !g_WorkerThread.HasContext())
            Diagnostics::Fatal("Thread", "thread state was not restored after cooperative switch");

        Uint64 rsp_after{};
        __asm__ volatile("movq %%rsp, %0" : "=r"(rsp_after));

        if (!runtime.Memory.PrimaryStack.Contains(VirtualAddress(rsp_after)))
            Diagnostics::Fatal("Thread", "bootstrap thread resumed on the wrong stack");

        Diagnostics::Write("[zOS/Thread] Cooperative context switch verified.\n");
    }

    void RegisterWorker(KernelRuntime& runtime) noexcept {
        const auto error = runtime.Scheduling.BootstrapScheduler.RegisterThread(g_WorkerThread);
        if (error != SchedulerRegistrationError::Success)
            Diagnostics::Fatal("Scheduler", Scheduler::Describe(error));
    }

    void VerifyRoundRobin(KernelRuntime& runtime) noexcept {
        g_RoundRobinIterations = 0;

        ProcessorLocal* processor = CurrentProcessor();
        if (processor != &runtime.Platform.BootstrapProcessor ||
            processor->CurrentThread != &runtime.Scheduling.BootstrapThread ||
            processor->LocalScheduler != &runtime.Scheduling.BootstrapScheduler)
            Diagnostics::Fatal("Scheduler", "scheduler self-test began with invalid processor state");

        const Uint64 initial_switch_count = runtime.Scheduling.BootstrapScheduler.SwitchCount();
        for (Uint64 round = 0; round < RoundRobinRounds; ++round) {
            const auto yield_error = runtime.Scheduling.BootstrapScheduler.Yield();
            if (yield_error != SchedulerYieldError::Success)
                Diagnostics::Fatal("Scheduler", Scheduler::Describe(yield_error));

            const Uint64 expected_iterations = round + 1;
            const Uint64 expected_switches = initial_switch_count + expected_iterations * 2;

            processor = CurrentProcessor();

            if (g_RoundRobinIterations != expected_iterations ||
                processor != &runtime.Platform.BootstrapProcessor ||
                processor->CurrentThread != &runtime.Scheduling.BootstrapThread ||
                runtime.Scheduling.BootstrapThread.State() != ThreadState::Running ||
                g_WorkerThread.State() != ThreadState::Ready ||
                runtime.Scheduling.BootstrapScheduler.ReadyCount() != 1 ||
                runtime.Scheduling.BootstrapScheduler.SwitchCount() != expected_switches)
                Diagnostics::Fatal("Scheduler", "round-robin scheduler self-test state is invalid");
        }

        Diagnostics::Write("[zOS/Scheduler] Cooperative round-robin verified.\n");
        Diagnostics::Write("[zOS/Scheduler] Context switches: ");
        Diagnostics::WriteDecimal(runtime.Scheduling.BootstrapScheduler.SwitchCount());
        Diagnostics::Write("\n");
    }

    void VerifyPreemption(KernelRuntime& runtime) noexcept {
        g_PreemptionIterations = 0;
        g_PreemptionComplete = false;

        ProcessorLocal* processor = CurrentProcessor();

        if (processor != &runtime.Platform.BootstrapProcessor ||
            processor->CurrentThread != &runtime.Scheduling.BootstrapThread ||
            processor->LocalScheduler != &runtime.Scheduling.BootstrapScheduler)
            Diagnostics::Fatal("Scheduler", "preemption self-test began with invalid processor state");

        __asm__ volatile("cli" ::: "memory");

        if (!runtime.Scheduling.BootstrapScheduler.EnablePreemption())
            Diagnostics::Fatal("Scheduler", "failed to enable timer-driven preemption");

        __asm__ volatile("sti" ::: "memory");

        Diagnostics::Write("[zOS/Scheduler] Preemptive scheduling enabled.\n");
        Diagnostics::Write("[zOS/Scheduler] Quantum: 1 timer tick\n");

        const Uint64 start = runtime.Time.Clock.Nanoseconds();

        Uint64 bootstrap_iterations{};

        while (runtime.Scheduling.BootstrapScheduler.PreemptionCount() < MinimumPreemptions ||
               g_PreemptionIterations == 0) {
            ++bootstrap_iterations;

            if (runtime.Time.Clock.Nanoseconds() - start > PreemptionTimeoutNanoseconds)
                Diagnostics::Fatal("Scheduler", "timer-driven preemption self-test timed out");

            __asm__ volatile("pause");
        }

        if (bootstrap_iterations == 0 || g_PreemptionIterations == 0)
            Diagnostics::Fatal("Scheduler", "preemptive threads did not both make forward progress");

        processor = CurrentProcessor();
        if (processor != &runtime.Platform.BootstrapProcessor ||
            processor->CurrentThread != &runtime.Scheduling.BootstrapThread ||
            processor->LocalScheduler != &runtime.Scheduling.BootstrapScheduler ||
            processor->CurrentThread->OwningProcess() != &runtime.Processes.KernelProcess ||
            runtime.Scheduling.BootstrapScheduler.ReadyCount() != 1)
            Diagnostics::Fatal("Scheduler", "preemption final scheduler state is invalid");

        // Atomically make the bootstrap thread a waiter and let the last
        // ordinary runnable thread retire into idle. The hardware timer must
        // wake bootstrap without the regression worker or a busy fallback.
        {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            auto& scheduler = runtime.Scheduling.BootstrapScheduler;
            const Uint64 idle_before = scheduler.IdleDispatchCount();
            const Uint64 terminated_before = scheduler.TerminationCount();
            const Uint64 blocked_before = scheduler.BlockedCount();

            auto& wake = g_IdleWakeTimer;
            if (wake.Initialize() != Synchronization::SynchronizationError::Success)
                Diagnostics::Fatal("Scheduler", "idle wake test timer setup failed");

            g_PreemptionComplete = true;
            if (wake.Wait(scheduler) != Synchronization::SynchronizationError::Success ||
                g_WorkerThread.State() != ThreadState::Terminated || g_WorkerThread.HasContext() ||
                scheduler.TerminationCount() != terminated_before + 1 || scheduler.IdleDispatchCount() <= idle_before ||
                scheduler.BlockedCount() != blocked_before || scheduler.ReadyCount() != 0 ||
                scheduler.CurrentThread() != &runtime.Scheduling.BootstrapThread || !scheduler.Validate() ||
                !wake.IsSignaled() || wake.WaiterCount() != 0)
                Diagnostics::Fatal("Scheduler", "idle fallback/worker retirement verification failed");

            const auto direct_idle_before = scheduler.IdleDispatchCount();
            if (wake.Arm(runtime.Time.Clock, 30'000'000ULL) != Synchronization::SynchronizationError::Success ||
                wake.Wait(scheduler) != Synchronization::SynchronizationError::Success ||
                scheduler.IdleDispatchCount() <= direct_idle_before || scheduler.ReadyCount() != 0 ||
                scheduler.BlockedCount() != blocked_before || !scheduler.Validate())
                Diagnostics::Fatal("Scheduler", "last-runnable blocking did not return from idle");
        }
        Diagnostics::Write("[zOS/Scheduler] Final runnable exit, idle dispatch, and timer wake verified.\n");

        // Ownership links themselves retain an object independently of
        // handles, including when the only remaining reference is the link.
        auto& scheduler = runtime.Scheduling.BootstrapScheduler;
        using Synchronization::SynchronizationError;
        Synchronization::Mutex mutex{};
        if (mutex.Initialize() != SynchronizationError::Success ||
            mutex.Wait(scheduler) != SynchronizationError::Success ||
            !mutex.ReleaseOwner() || mutex.ReferenceCount() != 1 || !mutex.Validate() ||
            mutex.Release(scheduler) != SynchronizationError::Success ||
            mutex.LifecycleState() != Objects::ObjectState::Destroyed)
            Diagnostics::Fatal("Mutex", "owner link failed to retain closing mutex");

        Synchronization::Timer timer{};
        {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            if (timer.Initialize() != SynchronizationError::Success ||
                timer.Arm(runtime.Time.Clock, 30'000'000ULL) != SynchronizationError::Success ||
                timer.Arm(runtime.Time.Clock, 30'000'000ULL) != SynchronizationError::Success ||
                !timer.ReleaseOwner() || timer.ReferenceCount() != 1 || !timer.Validate())
                Diagnostics::Fatal("Timer", "armed list did not retain closing timer");
        }
        const auto lifecycle_start = runtime.Time.Clock.Nanoseconds();
        for (;;) {
            {
                Architecture::AMD64::ScopedInterruptDisable guard{};
                if (timer.LifecycleState() == Objects::ObjectState::Destroyed) break;
            }
            if (runtime.Time.Clock.Nanoseconds() - lifecycle_start > PreemptionTimeoutNanoseconds)
                Diagnostics::Fatal("Timer", "armed-list final reference did not drain");
            __asm__ volatile("pause" ::: "memory");
        }
        if (timer.ReferenceCount() != 0 || timer.IsInitialized())
            Diagnostics::Fatal("Timer", "final expiration did not destroy timer");

        Synchronization::Timer cancelled{};
        Objects::ObjectReference<Synchronization::Timer> held{};
        {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            if (cancelled.Initialize() != SynchronizationError::Success ||
                !Objects::ObjectReference<Synchronization::Timer>::Acquire(cancelled, held) ||
                cancelled.Arm(runtime.Time.Clock, 30'000'000ULL) != SynchronizationError::Success ||
                !cancelled.ReleaseOwner() || held->Cancel(scheduler) != SynchronizationError::Success ||
                cancelled.ReferenceCount() != 1)
                Diagnostics::Fatal("Timer", "timer cancel did not release armed-list reference");
        }
        held.Reset();
        if (cancelled.LifecycleState() != Objects::ObjectState::Destroyed)
            Diagnostics::Fatal("Timer", "cancelled timer final release failed");

        if (!g_IdleWakeTimer.ReleaseOwner() || g_IdleWakeTimer.LifecycleState() != Objects::ObjectState::Destroyed)
            Diagnostics::Fatal("Timer", "scheduler self-test timer did not retire");
        Diagnostics::Write("[zOS/Object] Mutex ownership and armed timer references drained.\n");


        Diagnostics::Write("[zOS/Scheduler] Both runnable threads made forward progress.\n");
        Diagnostics::Write("[zOS/Scheduler] Timer preemptions: ");
        Diagnostics::WriteDecimal(runtime.Scheduling.BootstrapScheduler.PreemptionCount());
        Diagnostics::Write("\n");
        if (!g_WorkerThread.ReclaimExecution()) Diagnostics::Fatal("Thread", "scheduler test worker reclamation failed");
        VerifyClosure(runtime);
        Diagnostics::Write("[zOS/Scheduler] Preemptive round-robin verified.\n");
    }
}
