#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Processes/Process.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Scheduling {
    bool Scheduler::IsLocal() const noexcept {
        return m_Initialized && m_Processor != nullptr &&
            Architecture::AMD64::CurrentProcessor() == m_Processor &&
            m_Processor->LocalScheduler == this;
    }

    SchedulerInitializationError Scheduler::Initialize(Architecture::AMD64::ProcessorLocal& processor, Thread& idle) noexcept {
        if (m_Initialized) return SchedulerInitializationError::AlreadyInitialized;
        if (!processor.IsInitialized() || Architecture::AMD64::CurrentProcessor() != &processor ||
            Architecture::AMD64::InterruptsEnabled())
            return SchedulerInitializationError::InvalidDependency;
        if (processor.LocalScheduler != nullptr) return SchedulerInitializationError::ProcessorAlreadyBound;

        Thread* current = processor.CurrentThread;
        if (current == nullptr || !current->IsInitialized() || current->State() != ThreadState::Running ||
            current->m_Scheduler != nullptr || current->m_ReadyQueued || current->m_ReadyNext != nullptr ||
            current->m_WaitQueue != nullptr || current->m_WaitNext != nullptr)
            return SchedulerInitializationError::CurrentThreadInvalid;

        if (&idle == current || !idle.IsInitialized() || idle.State() != ThreadState::Ready ||
            !idle.HasContext() || !idle.OwnsStack() || idle.Stack() == nullptr || idle.UserModeConfigured() ||
            idle.OwningProcess() == nullptr || idle.OwningProcess() != current->OwningProcess() ||
            idle.OwningProcess()->OwnsAddressSpace() || idle.m_Scheduler != nullptr ||
            idle.m_ReadyQueued || idle.m_ReadyNext != nullptr || idle.m_WaitQueue != nullptr || idle.m_WaitNext != nullptr)
            return SchedulerInitializationError::InvalidIdleThread;

        m_Processor = &processor;
        m_Idle = &idle;
        current->m_Scheduler = this;
        idle.m_Scheduler = this;
        processor.LocalScheduler = this;
        m_Initialized = true;
        return SchedulerInitializationError::Success;
    }

    bool Scheduler::ReadyCandidate(const Thread& thread) const noexcept {
        return thread.IsInitialized() && thread.m_Scheduler == this &&
            thread.State() == ThreadState::Ready && thread.HasContext() && thread.Stack() != nullptr &&
            thread.m_WaitQueue == nullptr && thread.m_WaitNext == nullptr;
    }

    bool Scheduler::RunningCandidate(const Thread& thread, bool waiting) const noexcept {
        return thread.IsInitialized() && thread.m_Scheduler == this && thread.State() == ThreadState::Running &&
            thread.Stack() != nullptr && !thread.m_ReadyQueued && thread.m_ReadyNext == nullptr &&
            (thread.m_WaitQueue != nullptr) == waiting && thread.m_WaitNext == nullptr;
    }

    bool Scheduler::ReadyQueueEndpointsValid() const noexcept {
        if ((m_ReadyHead == nullptr) != (m_ReadyTail == nullptr) ||
            (m_ReadyHead == nullptr) != (m_ReadyCount == 0)) return false;
        if (m_ReadyHead == nullptr) return true;
        return m_ReadyHead != m_Idle && m_ReadyTail != m_Idle &&
            ReadyCandidate(*m_ReadyHead) && ReadyCandidate(*m_ReadyTail) &&
            m_ReadyHead->m_ReadyQueued && m_ReadyTail->m_ReadyQueued &&
            m_ReadyTail->m_ReadyNext == nullptr &&
            (m_ReadyHead == m_ReadyTail) == (m_ReadyCount == 1) &&
            (m_ReadyHead->m_ReadyNext == nullptr) == (m_ReadyCount == 1);
    }

    bool Scheduler::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsLocal() || m_Idle == nullptr || !ReadyQueueEndpointsValid()) return false;
        const Thread* current = m_Processor->CurrentThread;
        if (current == nullptr || !RunningCandidate(*current)) return false;
        if (m_Idle->m_ReadyQueued || m_Idle->m_ReadyNext != nullptr ||
            m_Idle->m_WaitQueue != nullptr || m_Idle->m_WaitNext != nullptr ||
            (current != m_Idle && !ReadyCandidate(*m_Idle))) return false;
        Uint64 count{};
        const Thread* last{};
        for (const Thread* thread = m_ReadyHead; thread != nullptr; thread = thread->m_ReadyNext) {
            if (count == m_ReadyCount || thread == current || thread == m_Idle ||
                !ReadyCandidate(*thread) || !thread->m_ReadyQueued) return false;
            ++count;
            last = thread;
        }
        return count == m_ReadyCount && last == m_ReadyTail;
    }

    SchedulerRegistrationError Scheduler::RegisterThread(Thread& thread) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsLocal()) return SchedulerRegistrationError::NotInitialized;
        if (&thread == m_Processor->CurrentThread) return SchedulerRegistrationError::CurrentThread;
        if (&thread == m_Idle) return SchedulerRegistrationError::InvalidThread;
        if (thread.m_ReadyQueued || thread.m_ReadyNext != nullptr) return SchedulerRegistrationError::AlreadyQueued;
        if (!thread.IsInitialized() || thread.State() != ThreadState::Ready || !thread.HasContext() ||
            thread.Stack() == nullptr || thread.m_Scheduler != nullptr ||
            thread.m_WaitQueue != nullptr || thread.m_WaitNext != nullptr)
            return SchedulerRegistrationError::InvalidThread;
        if (!ReadyQueueEndpointsValid()) Diagnostics::Fatal("Scheduler", "registration found corrupt ready queue");

        auto* process = thread.OwningProcess();
        if (process == nullptr || (process->OwnsAddressSpace() && !process->SealInitialCapabilities()))
            return SchedulerRegistrationError::InvalidThread;

        thread.m_Scheduler = this;
        if (!EnqueueReady(thread)) Diagnostics::Fatal("Scheduler", "ready publication failed after admission");
        return SchedulerRegistrationError::Success;
    }

    bool Scheduler::EnqueueReady(Thread& thread) noexcept {
        if (&thread == m_Idle || thread.m_Scheduler != this ||
            thread.m_ReadyQueued || thread.m_ReadyNext != nullptr ||
            thread.m_WaitQueue != nullptr || thread.m_WaitNext != nullptr) return false;
        thread.m_ReadyQueued = true;
        if (m_ReadyTail != nullptr) m_ReadyTail->m_ReadyNext = &thread;
        else m_ReadyHead = &thread;
        m_ReadyTail = &thread;
        ++m_ReadyCount;
        return true;
    }

    Thread* Scheduler::DequeueReady() noexcept {
        if (m_ReadyHead == nullptr) return nullptr;
        Thread* thread = m_ReadyHead;
        m_ReadyHead = thread->m_ReadyNext;
        if (m_ReadyHead == nullptr) m_ReadyTail = nullptr;
        thread->m_ReadyNext = nullptr;
        thread->m_ReadyQueued = false;
        --m_ReadyCount;
        return thread;
    }

    Thread* Scheduler::SelectNext() noexcept {
        if (!ReadyQueueEndpointsValid()) return nullptr;
        if (m_ReadyHead != nullptr) return DequeueReady();
        if (m_Idle == nullptr || m_Idle == m_Processor->CurrentThread || !ReadyCandidate(*m_Idle) ||
            m_Idle->m_ReadyQueued || m_Idle->m_ReadyNext != nullptr) return nullptr;
        ++m_IdleDispatchCount;
        return m_Idle;
    }

    void Scheduler::VerifyResume(const Thread& thread, ThreadSwitchError error) const noexcept {
        // Queues and counters were already committed. A switch failure is not
        // recoverable by returning to a caller with partially published state.
        if (error != ThreadSwitchError::Success) Diagnostics::Fatal("Thread", Thread::Describe(error));
        if (!IsLocal() || m_Processor->CurrentThread != &thread || !RunningCandidate(thread) ||
            !ReadyQueueEndpointsValid())
            Diagnostics::Fatal("Scheduler", "invalid resumed scheduler state");
    }

    SchedulerYieldError Scheduler::Rotate(bool preempt) noexcept {
        if (!IsLocal()) return SchedulerYieldError::NotInitialized;
        if (Architecture::AMD64::InterruptsEnabled()) return SchedulerYieldError::InterruptsEnabled;
        Thread* current = m_Processor->CurrentThread;
        if (current == nullptr || !RunningCandidate(*current)) return SchedulerYieldError::InvalidCurrentThread;
        if (!ReadyQueueEndpointsValid()) return SchedulerYieldError::ReadyQueueCorrupted;
        // Do not rotate to idle while an ordinary thread remains runnable.
        if (m_ReadyHead == nullptr) return SchedulerYieldError::Success;

        Thread* next = DequeueReady();
        // The idle context is never queued, including when preempted.
        if (current != m_Idle && !EnqueueReady(*current))
            Diagnostics::Fatal("Scheduler", "outgoing thread could not be published");
        ++m_SwitchCount;
        if (preempt) ++m_PreemptionCount;
        const auto error = current->TransferTo(*next, Thread::TransferDisposition::Ready);
        VerifyResume(*current, error);
        return SchedulerYieldError::Success;
    }

    SchedulerYieldError Scheduler::Yield() noexcept {
        return Rotate(false);
    }

    bool Scheduler::EnablePreemption() noexcept {
        if (!IsLocal() || m_PreemptionEnabled || Architecture::AMD64::InterruptsEnabled() || !Validate()) return false;
        m_PreemptionEnabled = true;
        return true;
    }

    SchedulerPreemptionError Scheduler::Preempt() noexcept {
        if (!IsLocal()) return SchedulerPreemptionError::NotInitialized;
        if (!m_PreemptionEnabled) return SchedulerPreemptionError::Disabled;
        switch (Rotate(true)) {
        case SchedulerYieldError::Success: return SchedulerPreemptionError::Success;
        case SchedulerYieldError::NotInitialized: return SchedulerPreemptionError::NotInitialized;
        case SchedulerYieldError::InterruptsEnabled: return SchedulerPreemptionError::InterruptsEnabled;
        case SchedulerYieldError::InvalidCurrentThread: return SchedulerPreemptionError::InvalidCurrentThread;
        case SchedulerYieldError::ReadyQueueCorrupted: return SchedulerPreemptionError::ReadyQueueCorrupted;
        case SchedulerYieldError::ContextSwitchFailed: return SchedulerPreemptionError::ContextSwitchFailed;
        }
        return SchedulerPreemptionError::ReadyQueueCorrupted;
    }

    SchedulerBlockError Scheduler::BlockCurrent() noexcept {
        if (!IsLocal()) return SchedulerBlockError::NotInitialized;
        if (Architecture::AMD64::InterruptsEnabled()) return SchedulerBlockError::InterruptsEnabled;
        Thread* current = m_Processor->CurrentThread;
        if (current == nullptr || current == m_Idle) return SchedulerBlockError::InvalidCurrentThread;
        if (!RunningCandidate(*current, true)) return SchedulerBlockError::InvalidWaitState;
        if (!ReadyQueueEndpointsValid()) return SchedulerBlockError::ReadyQueueCorrupted;
        Thread* next = SelectNext();
        if (next == nullptr) return SchedulerBlockError::NoRunnableThread;
        ++m_BlockedCount;
        ++m_SwitchCount;
        const auto error = current->TransferTo(*next, Thread::TransferDisposition::Blocked);
        VerifyResume(*current, error);
        return SchedulerBlockError::Success;
    }

    SchedulerWakeError Scheduler::Wake(Thread& thread) noexcept {
        if (!IsLocal()) return SchedulerWakeError::NotInitialized;
        if (Architecture::AMD64::InterruptsEnabled()) return SchedulerWakeError::InterruptsEnabled;
        if (&thread == m_Idle || thread.m_Scheduler != this ||
            !thread.IsInitialized() || thread.State() != ThreadState::Blocked || !thread.HasContext() ||
            thread.m_ReadyQueued || thread.m_ReadyNext != nullptr)
            return SchedulerWakeError::InvalidThread;
        if (thread.m_WaitQueue != nullptr || thread.m_WaitNext != nullptr)
            return SchedulerWakeError::InvalidWaitState;
        if (m_BlockedCount == 0 || !ReadyQueueEndpointsValid()) return SchedulerWakeError::ReadyQueueCorrupted;

        thread.m_State = ThreadState::Ready;
        if (!EnqueueReady(thread)) Diagnostics::Fatal("Scheduler", "wake publication failed");
        --m_BlockedCount;
        return SchedulerWakeError::Success;
    }

    Synchronization::SynchronizationError Scheduler::CancelWait(Thread& thread) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsLocal() || thread.m_Scheduler != this || thread.m_WaitQueue == nullptr)
            return Synchronization::SynchronizationError::InvalidState;
        return thread.m_WaitQueue->Cancel(*this, thread);
    }

    [[noreturn]] void Scheduler::TerminateCurrent() noexcept {
        if (!IsLocal() || Architecture::AMD64::InterruptsEnabled())
            Diagnostics::Fatal("Scheduler", "termination requires local scheduler and interrupts disabled");
        Thread* current = m_Processor->CurrentThread;
        if (current == nullptr || current == m_Idle || !RunningCandidate(*current))
            Diagnostics::Fatal("Scheduler", "current thread is invalid for termination");
        Thread* next = SelectNext();
        if (next == nullptr) Diagnostics::Fatal("Scheduler", "no valid termination target");
        ++m_SwitchCount;
        ++m_TerminationCount;
        current->TerminateAndSwitchTo(*next);
    }

    const char* Scheduler::Describe(SchedulerInitializationError error) noexcept {
        switch (error) {
        case SchedulerInitializationError::Success: return "success";
        case SchedulerInitializationError::AlreadyInitialized: return "scheduler is already initialized";
        case SchedulerInitializationError::InvalidDependency: return "scheduler processor dependency is invalid";
        case SchedulerInitializationError::ProcessorAlreadyBound: return "processor already has a scheduler";
        case SchedulerInitializationError::CurrentThreadInvalid: return "processor does not have a valid running current thread";
        case SchedulerInitializationError::InvalidIdleThread: return "idle thread is not an independent ready kernel context";
        default: return "unknown scheduler initialization error";
        }
    }

    const char* Scheduler::Describe(SchedulerRegistrationError error) noexcept {
        switch (error) {
        case SchedulerRegistrationError::Success: return "success";
        case SchedulerRegistrationError::NotInitialized: return "scheduler is not initialized";
        case SchedulerRegistrationError::InvalidThread: return "thread is not a valid ready scheduling candidate";
        case SchedulerRegistrationError::CurrentThread: return "current running thread cannot be registered as ready";
        case SchedulerRegistrationError::AlreadyQueued: return "thread is already present in a scheduler ready queue";
        default: return "unknown scheduler registration error";
        }
    }

    const char* Scheduler::Describe(SchedulerYieldError error) noexcept {
        switch (error) {
        case SchedulerYieldError::Success: return "success";
        case SchedulerYieldError::NotInitialized: return "scheduler is not initialized";
        case SchedulerYieldError::InterruptsEnabled: return "cooperative scheduling requires maskable interrupts to be disabled";
        case SchedulerYieldError::InvalidCurrentThread: return "scheduler current thread state is invalid";
        case SchedulerYieldError::ReadyQueueCorrupted: return "scheduler ready queue invariants were violated";
        case SchedulerYieldError::ContextSwitchFailed: return "scheduler context switch failed";
        default: return "unknown scheduler yield error";
        }
    }

    const char* Scheduler::Describe(SchedulerPreemptionError error) noexcept {
        switch (error) {
        case SchedulerPreemptionError::Success: return "success";
        case SchedulerPreemptionError::NotInitialized: return "scheduler is not initialized";
        case SchedulerPreemptionError::Disabled: return "scheduler preemption is disabled";
        case SchedulerPreemptionError::InterruptsEnabled: return "preemption path entered with maskable interrupts enabled";
        case SchedulerPreemptionError::InvalidCurrentThread: return "preemption current thread state is invalid";
        case SchedulerPreemptionError::ReadyQueueCorrupted: return "scheduler ready queue invariants were violated during preemption";
        case SchedulerPreemptionError::ContextSwitchFailed: return "preemptive context switch failed";
        default: return "unknown scheduler preemption error";
        }
    }

    const char* Scheduler::Describe(SchedulerBlockError error) noexcept {
        switch (error) {
        case SchedulerBlockError::Success: return "success";
        case SchedulerBlockError::NotInitialized: return "scheduler is not initialized";
        case SchedulerBlockError::InterruptsEnabled: return "blocking requires maskable interrupts to be disabled";
        case SchedulerBlockError::InvalidCurrentThread: return "current thread is invalid for blocking";
        case SchedulerBlockError::InvalidWaitState: return "current thread is not attached to exactly one wait queue";
        case SchedulerBlockError::NoRunnableThread: return "no valid ordinary or idle dispatch target";
        case SchedulerBlockError::ReadyQueueCorrupted: return "scheduler ready/blocked accounting is inconsistent";
        case SchedulerBlockError::ContextSwitchFailed: return "blocking context switch failed";
        default: return "unknown scheduler block error";
        }
    }

    const char* Scheduler::Describe(SchedulerWakeError error) noexcept {
        switch (error) {
        case SchedulerWakeError::Success: return "success";
        case SchedulerWakeError::NotInitialized: return "scheduler is not initialized";
        case SchedulerWakeError::InterruptsEnabled: return "waking requires maskable interrupts to be disabled";
        case SchedulerWakeError::InvalidThread: return "thread is not a valid blocked scheduling candidate";
        case SchedulerWakeError::InvalidWaitState: return "thread is still attached to a wait queue";
        case SchedulerWakeError::ReadyQueueCorrupted: return "scheduler ready/blocked accounting is inconsistent";
        default: return "unknown scheduler wake error";
        }
    }
}
