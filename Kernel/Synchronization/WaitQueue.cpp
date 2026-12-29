#include <Kernel/Synchronization/WaitQueue.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Scheduling/Thread.hpp>

namespace Zos::Kernel::Synchronization {
    bool WaitQueue::Enqueue(Scheduling::Thread& thread) noexcept {
        if (!thread.IsInitialized() || thread.m_State != Scheduling::ThreadState::Running || thread.m_ReadyQueued ||
            thread.m_ReadyNext != nullptr || thread.m_WaitQueue != nullptr || thread.m_WaitNext != nullptr ||
            thread.m_WaitResult != SynchronizationError::InvalidState) return false;

        thread.m_WaitQueue = this;
        thread.m_WaitNext = nullptr;

        if (m_Tail != nullptr) m_Tail->m_WaitNext = &thread;
        else m_Head = &thread;

        m_Tail = &thread;
        m_Count++;
        return true;
    }

    SynchronizationError WaitQueue::CompleteLocked(Scheduling::Scheduler& scheduler,
        Scheduling::Thread& thread, SynchronizationError completion) noexcept {
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (thread.m_WaitQueue != this || thread.State() != Scheduling::ThreadState::Blocked)
            return SynchronizationError::InvalidState;
        if (completion != SynchronizationError::Success && completion != SynchronizationError::Cancelled &&
            completion != SynchronizationError::Closed && completion != SynchronizationError::Abandoned)
            return SynchronizationError::InvalidState;
        if (!Validate()) return SynchronizationError::QueueCorrupted;
        Scheduling::Thread* previous{};
        auto* cursor = m_Head;
        while (cursor != nullptr && cursor != &thread) {
            previous = cursor;
            cursor = cursor->m_WaitNext;
        }
        if (cursor != &thread) return SynchronizationError::QueueCorrupted;
        auto* next = thread.m_WaitNext;
        if (previous != nullptr) previous->m_WaitNext = next;
        else m_Head = next;
        if (m_Tail == &thread) m_Tail = previous;
        thread.m_WaitNext = nullptr;
        thread.m_WaitQueue = nullptr;
        --m_Count;

        if (scheduler.Wake(thread) != Scheduling::SchedulerWakeError::Success) {
            // A rejected publication must restore the exact FIFO position.
            thread.m_WaitQueue = this;
            thread.m_WaitNext = next;
            if (previous != nullptr) previous->m_WaitNext = &thread;
            else m_Head = &thread;
            if (next == nullptr) m_Tail = &thread;
            ++m_Count;
            return SynchronizationError::SchedulerFailure;
        }
        // IF is still clear: completing the result and publishing Ready form
        // one transaction, and no resumed waiter can observe a partial wake.
        thread.m_WaitResult = completion;
        return SynchronizationError::Success;
    }

    SynchronizationError WaitQueue::Cancel(Scheduling::Scheduler& scheduler, Scheduling::Thread& thread) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        return CompleteLocked(scheduler, thread, SynchronizationError::Cancelled);
    }

    SynchronizationError WaitQueue::BlockCurrent(Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        Scheduling::Thread* current = scheduler.CurrentThread();
        if (!scheduler.IsLocal() || current == nullptr || scheduler.IsIdle(*current) || !Enqueue(*current))
            return SynchronizationError::InvalidState;

        const Scheduling::SchedulerBlockError block_error = scheduler.BlockCurrent();
        if (block_error != Scheduling::SchedulerBlockError::Success) {
            /*
             * A failed block never transferred execution, so the current
             * thread must still be at the tail of this queue. Remove it
             * without disturbing earlier waiters.
             */
            Scheduling::Thread* previous{};
            Scheduling::Thread* cursor = m_Head;
            while (cursor != nullptr && cursor != current) {
                previous = cursor;
                cursor = cursor->m_WaitNext;
            }

            if (cursor != current)
                return SynchronizationError::QueueCorrupted;

            if (previous != nullptr) previous->m_WaitNext = current->m_WaitNext;
            else m_Head = current->m_WaitNext;

            if (m_Tail == current) m_Tail = previous;

            current->m_WaitNext = nullptr;
            current->m_WaitQueue = nullptr;

            if (m_Count == 0)
                return SynchronizationError::QueueCorrupted;

            m_Count--;
            return SynchronizationError::SchedulerFailure;
        }

        /*
         * Reaching here means this thread was woken and later scheduled again.
         * The wake path must have detached it from this queue first.
         */
        if (current->m_WaitQueue != nullptr || current->m_WaitNext != nullptr ||
            current->State() != Scheduling::ThreadState::Running)
            return SynchronizationError::QueueCorrupted;

        const auto completion = current->m_WaitResult;
        current->m_WaitResult = SynchronizationError::InvalidState;
        return completion == SynchronizationError::InvalidState ? SynchronizationError::QueueCorrupted : completion;
    }

    SynchronizationError WaitQueue::WakeOneLocked(Scheduling::Scheduler& scheduler, Scheduling::Thread*& woken,
        SynchronizationError completion) noexcept {
        woken = nullptr;
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (m_Count == 0)
            return m_Head == nullptr && m_Tail == nullptr ? SynchronizationError::Success : SynchronizationError::QueueCorrupted;
        if (m_Head == nullptr) return SynchronizationError::QueueCorrupted;
        auto* thread = m_Head;
        const auto error = CompleteLocked(scheduler, *thread, completion);
        if (error == SynchronizationError::Success) woken = thread;
        return error;
    }

    SynchronizationError WaitQueue::WakeOne(Scheduling::Scheduler& scheduler, Scheduling::Thread*& woken) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        return WakeOneLocked(scheduler, woken, SynchronizationError::Success);
    }

    SynchronizationError WaitQueue::WakeAll(Scheduling::Scheduler& scheduler, Uint64& woken_count, SynchronizationError completion) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        woken_count = 0;
        if (completion != SynchronizationError::Success && completion != SynchronizationError::Cancelled &&
            completion != SynchronizationError::Closed && completion != SynchronizationError::Abandoned)
            return SynchronizationError::InvalidState;
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (!Validate()) return SynchronizationError::QueueCorrupted;
        while (m_Count != 0) {
            Scheduling::Thread* thread{};
            const SynchronizationError error = WakeOneLocked(scheduler, thread, completion);
            if (error != SynchronizationError::Success) return error;
            if (thread == nullptr) return SynchronizationError::QueueCorrupted;
            woken_count++;
        }

        return SynchronizationError::Success;
    }

    bool WaitQueue::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if ((m_Head == nullptr) != (m_Tail == nullptr)) return false;
        if ((m_Head == nullptr) != (m_Count == 0)) return false;

        Uint64 count{};
        const Scheduling::Thread* current = m_Head;
        while (current != nullptr) {
            ++count;

            if (!current->IsInitialized() || current->State() != Scheduling::ThreadState::Blocked ||
                current->m_WaitQueue != this || current->m_WaitResult != SynchronizationError::InvalidState || current->m_ReadyQueued || current->m_ReadyNext != nullptr)
                return false;

            if (count > m_Count) return false;
            if (current->m_WaitNext == nullptr && current != m_Tail)
                return false;

            current = current->m_WaitNext;
        }

        return count == m_Count;
    }
}
