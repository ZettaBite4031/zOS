#pragma once

#include <Kernel/Objects/Object.hpp>
#include <Kernel/Synchronization/Rights.hpp>
#include <Kernel/Synchronization/WaitQueue.hpp>

namespace Zos::Kernel::Scheduling {
    class Scheduler;
}

namespace Zos::Kernel::Synchronization {
    class Semaphore final : public Objects::Object {
    public:
        inline static constexpr Objects::ObjectType ObjectKind{ Objects::ObjectType::Semaphore };

        constexpr Semaphore() noexcept = default;

        Semaphore(const Semaphore&) = delete;
        Semaphore& operator=(const Semaphore&) = delete;

        [[nodiscard]] SynchronizationError Initialize(Uint64 initial_count, Uint64 maximum_count) noexcept;

        [[nodiscard]] SynchronizationError Wait(Scheduling::Scheduler& scheduler) noexcept;

        [[nodiscard]] SynchronizationError Release(Scheduling::Scheduler& scheduler, Uint64 count = 1) noexcept;

        // Operational close is irreversible, independently of owner-reference release.
        [[nodiscard]] SynchronizationError Close(Scheduling::Scheduler& scheduler) noexcept;
        [[nodiscard]] bool IsClosed() const noexcept { return m_Closed; }

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 Count() const noexcept { return m_Count; }
        [[nodiscard]] Uint64 MaximumCount() const noexcept { return m_MaximumCount; }
        [[nodiscard]] Uint64 WaiterCount() const noexcept { return m_Waiters.Count(); }

        [[nodiscard]] bool Validate() const noexcept;

    private:
        WaitQueue m_Waiters{};
        Uint64 m_Count{};
        Uint64 m_MaximumCount{};
        bool m_Closed{};
        bool m_Initialized{};
    };
}
