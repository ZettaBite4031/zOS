#pragma once

#include <Kernel/Architecture/AMD64/ProcessorLocal.hpp>
#include <Kernel/Scheduling/Thread.hpp>

namespace Zos::Kernel::Scheduling {
    enum class SchedulerInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        ProcessorAlreadyBound,
        CurrentThreadInvalid,
        InvalidIdleThread,
    };

    enum class SchedulerRegistrationError : Uint32 {
        Success,
        NotInitialized,
        InvalidThread,
        CurrentThread,
        AlreadyQueued,
    };

    enum class SchedulerYieldError : Uint32 {
        Success,
        NotInitialized,
        InterruptsEnabled,
        InvalidCurrentThread,
        ReadyQueueCorrupted,
        ContextSwitchFailed,
    };

    enum class SchedulerPreemptionError : Uint32 {
        Success,
        NotInitialized,
        Disabled,
        InterruptsEnabled,
        InvalidCurrentThread,
        ReadyQueueCorrupted,
        ContextSwitchFailed,
    };

    enum class SchedulerBlockError : Uint32 {
        Success,
        NotInitialized,
        InterruptsEnabled,
        InvalidCurrentThread,
        InvalidWaitState,
        NoRunnableThread,
        ReadyQueueCorrupted,
        ContextSwitchFailed,
    };

    enum class SchedulerWakeError : Uint32 {
        Success,
        NotInitialized,
        InterruptsEnabled,
        InvalidThread,
        InvalidWaitState,
        ReadyQueueCorrupted,
    };

    class Scheduler final {
    public:
        constexpr Scheduler() noexcept = default;

        Scheduler(const Scheduler&) = delete;
        Scheduler& operator=(const Scheduler&) = delete;

        [[nodiscard]] SchedulerInitializationError Initialize(Architecture::AMD64::ProcessorLocal& processor, Thread& idle) noexcept;

        [[nodiscard]] SchedulerRegistrationError RegisterThread(Thread& thread) noexcept;

        /*
         * Cooperative scheduling path. IF must already be clear.
         */
        [[nodiscard]] SchedulerYieldError Yield() noexcept;

        /*
         * Enables timer-driven scheduling on this processor.
         *
         * The transition itself must occur with IF clear so the timer cannot
         * observe partially published scheduler state.
         */
        [[nodiscard]] bool EnablePreemption() noexcept;

        /*
         * Timer-interrupt scheduling path. The interrupt gate has already
         * cleared IF and the interrupt manager has already acknowledged the
         * Local APIC timer before this can switch stacks.
         */
        [[nodiscard]] SchedulerPreemptionError Preempt() noexcept;

        /*
         * Removes the current Running thread from the runnable set until a
         * WaitQueue wakes it. IF must be clear. The idle thread is the fallback
         * when no ordinary thread is ready.
         */
        [[nodiscard]] SchedulerBlockError BlockCurrent() noexcept;

        // Cancellation only applies while a wait remains queued.
        [[nodiscard]] Synchronization::SynchronizationError CancelWait(Thread& thread) noexcept;


        /*
         * Permanently removes the current Running thread and transfers execution
         * to the next Ready thread. This is the non-returning path used for fatal
         * user exceptions and later for ordinary thread exit.
         */
        [[noreturn]] void TerminateCurrent() noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] bool PreemptionEnabled() const noexcept { return m_PreemptionEnabled; }
        [[nodiscard]] bool IsLocal() const noexcept;
        [[nodiscard]] bool IsIdle(const Thread& thread) const noexcept { return &thread == m_Idle; }
        [[nodiscard]] Uint64 IdleDispatchCount() const noexcept { return m_IdleDispatchCount; }
        // Consistency check at stable boundaries, not during a staged transfer.
        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] Thread* CurrentThread() noexcept {
            return m_Processor != nullptr ? m_Processor->CurrentThread : nullptr;
        }

        [[nodiscard]] const Thread* CurrentThread() const noexcept {
            return m_Processor != nullptr ? m_Processor->CurrentThread : nullptr;
        }

        [[nodiscard]] Uint64 ReadyCount() const noexcept { return m_ReadyCount; }
        [[nodiscard]] Uint64 BlockedCount() const noexcept { return m_BlockedCount; }
        [[nodiscard]] Uint64 SwitchCount() const noexcept { return m_SwitchCount; }
        [[nodiscard]] Uint64 PreemptionCount() const noexcept { return m_PreemptionCount; }
        [[nodiscard]] Uint64 TerminationCount() const noexcept { return m_TerminationCount; }

        [[nodiscard]] static const char* Describe(SchedulerInitializationError error) noexcept;
        [[nodiscard]] static const char* Describe(SchedulerRegistrationError error) noexcept;
        [[nodiscard]] static const char* Describe(SchedulerYieldError error) noexcept;
        [[nodiscard]] static const char* Describe(SchedulerPreemptionError error) noexcept;
        [[nodiscard]] static const char* Describe(SchedulerBlockError error) noexcept;
        [[nodiscard]] static const char* Describe(SchedulerWakeError error) noexcept;

    private:
        friend class Synchronization::WaitQueue;
        [[nodiscard]] SchedulerWakeError Wake(Thread& thread) noexcept;
        [[nodiscard]] bool EnqueueReady(Thread& thread) noexcept;
        [[nodiscard]] Thread* DequeueReady() noexcept;
        [[nodiscard]] bool ReadyQueueEndpointsValid() const noexcept;
        [[nodiscard]] bool ReadyCandidate(const Thread& thread) const noexcept;
        [[nodiscard]] bool RunningCandidate(const Thread& thread, bool waiting = false) const noexcept;
        [[nodiscard]] Thread* SelectNext() noexcept;
        [[nodiscard]] SchedulerYieldError Rotate(bool preempt) noexcept;
        void VerifyResume(const Thread& thread, ThreadSwitchError error) const noexcept;

        Architecture::AMD64::ProcessorLocal* m_Processor{};
        Thread* m_Idle{};

        Thread* m_ReadyHead{};
        Thread* m_ReadyTail{};

        Uint64 m_ReadyCount{};
        Uint64 m_BlockedCount{};
        Uint64 m_SwitchCount{};
        Uint64 m_PreemptionCount{};
        Uint64 m_TerminationCount{};
        Uint64 m_IdleDispatchCount{};

        bool m_PreemptionEnabled{};
        bool m_Initialized{};
    };
}
