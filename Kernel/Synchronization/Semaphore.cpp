#include <Kernel/Synchronization/Semaphore.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>

namespace Zos::Kernel::Synchronization {
    SynchronizationError Semaphore::Initialize(Uint64 initial_count, Uint64 maximum_count) noexcept {
        if (m_Initialized) return SynchronizationError::AlreadyInitialized;
        if (maximum_count == 0 || initial_count > maximum_count)
            return SynchronizationError::InvalidState;

        if (!InitializeObject(ObjectKind, [](Objects::Object& base) noexcept {
            auto& object = static_cast<Semaphore&>(base);
            if (!object.m_Waiters.IsEmpty() || !object.m_Waiters.Validate())
                Diagnostics::Fatal("Semaphore", "final destruction with live subsystem links");
            object.m_Count = 0;
            object.m_MaximumCount = 0;
            object.m_Initialized = false;
        }))
            return SynchronizationError::InvalidState;

        m_Count = initial_count;
        m_MaximumCount = maximum_count;
        m_Initialized = true;
        return SynchronizationError::Success;
    }

    SynchronizationError Semaphore::Wait(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;
        Objects::ObjectReference<Objects::Object> operation{};
        if (!Pin(operation)) return SynchronizationError::InvalidState;

        if (m_Count != 0) {
            --m_Count;
            return SynchronizationError::Success;
        }

        return m_Waiters.BlockCurrent(scheduler);
    }

    SynchronizationError Semaphore::Release(Scheduling::Scheduler& scheduler, Uint64 count) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        if (count == 0) return SynchronizationError::InvalidState;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;

        const Uint64 waiter_count = m_Waiters.Count();
        const Uint64 available_count = m_MaximumCount - m_Count;
        if (count > waiter_count && count - waiter_count > available_count)
            return SynchronizationError::LimitExceeded;

        Uint64 remaining = count;
        while (remaining != 0 && !m_Waiters.IsEmpty()) {
            Scheduling::Thread* woken{};

            const SynchronizationError error = m_Waiters.WakeOne(scheduler, woken);
            if (error != SynchronizationError::Success) return error;
            if (woken == nullptr) return SynchronizationError::QueueCorrupted;

            --remaining;
        }

        m_Count += remaining;
        return SynchronizationError::Success;
    }

    SynchronizationError Semaphore::Close(Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (m_Closed) return SynchronizationError::Success;
        Uint64 woken{};
        if (m_Waiters.WakeAll(scheduler, woken, SynchronizationError::Closed) != SynchronizationError::Success)
            Diagnostics::Fatal("Semaphore", "could not close wait queue");
        m_Closed = true;
        m_Count = 0;
        return SynchronizationError::Success;
    }

    bool Semaphore::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || !IsObjectInitialized() || Type() != ObjectKind ||
            m_MaximumCount == 0 || m_Count > m_MaximumCount) return false;
        if (!m_Waiters.Validate() || (m_Closed && (m_Count != 0 || !m_Waiters.IsEmpty()))) return false;
        return true;
    }
}
