#include <Kernel/Synchronization/Event.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>

namespace Zos::Kernel::Synchronization {
    SynchronizationError Event::Initialize(EventResetMode mode, bool initially_signaled) noexcept {
        if (m_Initialized) return SynchronizationError::AlreadyInitialized;
        if (!InitializeObject(ObjectKind, [](Objects::Object& base) noexcept {
            auto& object = static_cast<Event&>(base);
            if (!object.m_Waiters.IsEmpty() || !object.m_Waiters.Validate())
                Diagnostics::Fatal("Event", "final destruction with live subsystem links");
            object.m_Signaled = false;
            object.m_Initialized = false;
        })) return SynchronizationError::InvalidState;

        m_Mode = mode;
        m_Signaled = initially_signaled;
        m_Initialized = true;
        return SynchronizationError::Success;
    }

    SynchronizationError Event::Wait(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;
        Objects::ObjectReference<Objects::Object> operation{};
        if (!Pin(operation)) return SynchronizationError::InvalidState;

        if (m_Signaled) {
            if (m_Mode == EventResetMode::Automatic) m_Signaled = false;
            return SynchronizationError::Success;
        }

        return m_Waiters.BlockCurrent(scheduler);
    }

    SynchronizationError Event::Signal(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;

        if (m_Mode == EventResetMode::Manual) {
            m_Signaled = true;

            Uint64 woken{};
            return m_Waiters.WakeAll(scheduler, woken);
        }

        Scheduling::Thread* woken{};
        const SynchronizationError wake_error = m_Waiters.WakeOne(scheduler, woken);
        if (wake_error != SynchronizationError::Success) return wake_error;

        m_Signaled = woken == nullptr;
        return SynchronizationError::Success;
    }

    SynchronizationError Event::Reset() noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;
        m_Signaled = false;
        return SynchronizationError::Success;
    }

    SynchronizationError Event::Close(Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (m_Closed) return SynchronizationError::Success;
        Uint64 woken{};
        if (m_Waiters.WakeAll(scheduler, woken, SynchronizationError::Closed) != SynchronizationError::Success)
            Diagnostics::Fatal("Event", "could not close wait queue");
        m_Closed = true;
        m_Signaled = false;
        return SynchronizationError::Success;
    }

    bool Event::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || !IsObjectInitialized() || Type() != ObjectKind) return false;
        if (!m_Waiters.Validate() || (m_Closed && (m_Signaled || !m_Waiters.IsEmpty()))) return false;
        return true;
    }
}
