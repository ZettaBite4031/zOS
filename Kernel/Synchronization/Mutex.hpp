#pragma once

#include <Kernel/Objects/Object.hpp>
#include <Kernel/Synchronization/Rights.hpp>
#include <Kernel/Synchronization/WaitQueue.hpp>

namespace Zos::Kernel::Scheduling {
    class Scheduler;
    class Thread;
}

namespace Zos::Kernel::Synchronization {
    class Mutex final : public Objects::Object {
    public:
        inline static constexpr Objects::ObjectType ObjectKind{ Objects::ObjectType::Mutex };

        constexpr Mutex() noexcept = default;

        Mutex(const Mutex&) = delete;
        Mutex& operator=(const Mutex&) = delete;

        [[nodiscard]] SynchronizationError Initialize() noexcept;

        [[nodiscard]] SynchronizationError Wait(Scheduling::Scheduler& scheduler) noexcept;

        [[nodiscard]] SynchronizationError Release(Scheduling::Scheduler& scheduler) noexcept;

        // Operational close is irreversible, independently of owner-reference release.
        [[nodiscard]] SynchronizationError Close(Scheduling::Scheduler& scheduler) noexcept;
        [[nodiscard]] bool IsClosed() const noexcept { return m_Closed; }

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] const Scheduling::Thread* Owner() const noexcept { return m_Owner; }
        [[nodiscard]] Uint64 WaiterCount() const noexcept { return m_Waiters.Count(); }
        [[nodiscard]] bool IsAbandoned() const noexcept { return m_Abandoned; }

        [[nodiscard]] bool Validate() const noexcept;

    private:
        friend class ::Zos::Kernel::Scheduling::Thread;

        void AttachOwner(Scheduling::Thread& owner) noexcept;
        void DetachOwner() noexcept;
        static void AbandonOwned(Scheduling::Thread& owner, Scheduling::Scheduler& scheduler) noexcept;

        WaitQueue m_Waiters{};
        Scheduling::Thread* m_Owner{};
        Mutex* m_OwnerPrevious{};
        Mutex* m_OwnerNext{};
        bool m_Abandoned{};
        bool m_Closed{};
        bool m_Initialized{};
    };
}
