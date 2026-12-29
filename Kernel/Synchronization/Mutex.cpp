#include <Kernel/Synchronization/Mutex.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Scheduling/Thread.hpp>

namespace Zos::Kernel::Synchronization {
    SynchronizationError Mutex::Initialize() noexcept {
        if (m_Initialized) return SynchronizationError::AlreadyInitialized;
        if (!InitializeObject(ObjectKind, [](Objects::Object& base) noexcept {
            auto& object = static_cast<Mutex&>(base);
            if (!object.m_Waiters.IsEmpty() || !object.m_Waiters.Validate() || object.m_Owner != nullptr || object.m_OwnerPrevious != nullptr || object.m_OwnerNext != nullptr)
                Diagnostics::Fatal("Mutex", "final destruction with live subsystem links");
            object.m_Abandoned = false;
            object.m_Initialized = false;
        })) return SynchronizationError::InvalidState;
        m_Initialized = true;
        return SynchronizationError::Success;
    }

    void Mutex::AttachOwner(Scheduling::Thread& owner) noexcept {
        if (m_Owner != nullptr || m_OwnerPrevious != nullptr || m_OwnerNext != nullptr || m_Abandoned)
            Diagnostics::Fatal("Mutex", "invalid mutex ownership attachment");
        if (!RetainReference()) Diagnostics::Fatal("Mutex", "could not retain ownership link");
        m_Owner = &owner;
        m_OwnerNext = owner.m_OwnedMutexHead;
        if (m_OwnerNext != nullptr) m_OwnerNext->m_OwnerPrevious = this;
        owner.m_OwnedMutexHead = this;
    }

    void Mutex::DetachOwner() noexcept {
        if (m_Owner == nullptr || (m_OwnerPrevious == nullptr && m_Owner->m_OwnedMutexHead != this) ||
            (m_OwnerPrevious != nullptr && m_OwnerPrevious->m_OwnerNext != this) ||
            (m_OwnerNext != nullptr && m_OwnerNext->m_OwnerPrevious != this))
            Diagnostics::Fatal("Mutex", "mutex ownership list is corrupt");
        if (m_OwnerPrevious != nullptr) m_OwnerPrevious->m_OwnerNext = m_OwnerNext;
        else m_Owner->m_OwnedMutexHead = m_OwnerNext;
        if (m_OwnerNext != nullptr) m_OwnerNext->m_OwnerPrevious = m_OwnerPrevious;
        m_Owner = nullptr;
        m_OwnerPrevious = nullptr;
        m_OwnerNext = nullptr;
    }

    SynchronizationError Mutex::Wait(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return SynchronizationError::Closed;
        Objects::ObjectReference<Objects::Object> operation{};
        if (!Pin(operation)) return SynchronizationError::InvalidState;

        auto* current = scheduler.CurrentThread();
        if (!scheduler.IsLocal() || current == nullptr || scheduler.IsIdle(*current) || current->State() != Scheduling::ThreadState::Running)
            return SynchronizationError::InvalidState;
        if (m_Abandoned) return SynchronizationError::Abandoned;
        if (m_Owner == nullptr) {
            AttachOwner(*current);
            return SynchronizationError::Success;
        }
        if (m_Owner == current) return SynchronizationError::AlreadyOwned;
        const auto error = m_Waiters.BlockCurrent(scheduler);
        if (error != SynchronizationError::Success) return error;
        if (m_Abandoned) return SynchronizationError::Abandoned;
        return m_Owner == current ? SynchronizationError::Success : SynchronizationError::QueueCorrupted;
    }

    SynchronizationError Mutex::Release(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        auto* current = scheduler.CurrentThread();
        if (current == nullptr || m_Owner != current) return SynchronizationError::NotOwner;
        Scheduling::Thread* woken{};
        const auto error = m_Waiters.WakeOne(scheduler, woken);
        if (error != SynchronizationError::Success) return error;
        DetachOwner();
        if (woken != nullptr) AttachOwner(*woken);
        // The old link remains pinned until handoff has fully committed.
        DropReference();
        return SynchronizationError::Success;
    }

    void Mutex::AbandonOwned(Scheduling::Thread& owner, Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        while (owner.m_OwnedMutexHead != nullptr) {
            Mutex& mutex = *owner.m_OwnedMutexHead;
            if (mutex.m_Owner != &owner || !mutex.m_Initialized || mutex.m_Abandoned)
                Diagnostics::Fatal("Mutex", "invalid mutex during owner termination");
            mutex.DetachOwner();
            mutex.m_Abandoned = true;
            Uint64 woken{};
            if (mutex.m_Waiters.WakeAll(scheduler, woken, SynchronizationError::Abandoned) != SynchronizationError::Success)
                Diagnostics::Fatal("Mutex", "failed to wake abandoned mutex waiters");
            mutex.DropReference();
        }
    }

    SynchronizationError Mutex::Close(Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized) return SynchronizationError::NotInitialized;
        if (!scheduler.IsLocal()) return SynchronizationError::InvalidDependency;
        if (m_Closed) return SynchronizationError::Success;
        Uint64 woken{};
        if (m_Waiters.WakeAll(scheduler, woken, SynchronizationError::Closed) != SynchronizationError::Success)
            Diagnostics::Fatal("Mutex", "could not close wait queue");
        m_Closed = true;
        return SynchronizationError::Success;
    }

    bool Mutex::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || !IsObjectInitialized() || Type() != ObjectKind || !m_Waiters.Validate()) return false;
        if (m_Owner == nullptr)
            return m_OwnerPrevious == nullptr && m_OwnerNext == nullptr && m_Waiters.IsEmpty();
        if ((m_Closed && !m_Waiters.IsEmpty()) || m_Abandoned || !m_Owner->IsInitialized() || m_Owner->State() == Scheduling::ThreadState::Terminated) return false;
        if (m_OwnerPrevious == nullptr && m_Owner->m_OwnedMutexHead != this) return false;
        if (m_OwnerPrevious != nullptr && (m_OwnerPrevious->m_Owner != m_Owner || m_OwnerPrevious->m_OwnerNext != this)) return false;
        return m_OwnerNext == nullptr || (m_OwnerNext->m_Owner == m_Owner && m_OwnerNext->m_OwnerPrevious == this);
    }
}
