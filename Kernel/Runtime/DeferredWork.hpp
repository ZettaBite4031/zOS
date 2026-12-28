#pragma once

#include <Kernel/Support/Types.hpp>
#include <Kernel/Synchronization/WaitQueue.hpp>

namespace Zos::Kernel::Scheduling {
    class Scheduler;
    class Thread;
}

namespace Zos::Kernel::Runtime {
    using WorkFunction = void(*)(void*) noexcept;

    struct WorkItem final {
        WorkFunction Function{};
        void* Context{};
    };

    enum class WorkSubmission : Uint8 {
        Accepted,
        Coalesced,
        Full,
        Invalid,
    };

    // Pure fixed-capacity FIFO; callers serialize operations. Identical
    // pending function/context pairs coalesce, but an in-flight item is
    // not pending. A new request during execution can run on the next pass.
    class WorkRing final {
    public:
        inline static constexpr Uint64 Capacity{ 32 };

        [[nodiscard]] constexpr WorkSubmission Push(WorkItem item) noexcept {
            if (item.Function == nullptr) return WorkSubmission::Invalid;
            for (Uint64 offset = 0; offset < m_Count; ++offset) {
                const auto& pending = m_Items[(m_Head + offset) % Capacity];
                if (pending.Function == item.Function && pending.Context == item.Context)
                    return WorkSubmission::Coalesced;
            }
            if (m_Count == Capacity) return WorkSubmission::Full;
            m_Items[(m_Head + m_Count) % Capacity] = item;
            ++m_Count;
            return WorkSubmission::Accepted;
        }

        [[nodiscard]] constexpr bool Pop(WorkItem& item) noexcept {
            if (m_Count == 0) return false;
            item = m_Items[m_Head];
            m_Items[m_Head] = {};
            m_Head = (m_Head + 1) % Capacity;
            --m_Count;
            return true;
        }

        [[nodiscard]] constexpr Uint64 Count() const noexcept { return m_Count; }

    private:
        WorkItem m_Items[Capacity]{};
        Uint64 m_Head{};
        Uint64 m_Count{};
    };

    // One permanent BSP worker; submissions may come from thread or maskable
    // interrupt context. Callers must retain each context until execution.
    // No allocation, blocking, or callback execution takes place in Submit.
    class DeferredWorkQueue final {
    public:
        [[nodiscard]] bool Initialize(Scheduling::Scheduler& scheduler, Scheduling::Thread& worker) noexcept;
        [[nodiscard]] WorkSubmission Submit(WorkItem item) noexcept;
        [[nodiscard]] WorkItem WaitForWork() noexcept;
        [[nodiscard]] Uint64 WakeCount() const noexcept { return m_WakeCount; }

    private:
        WorkRing m_Ring{};
        Synchronization::WaitQueue m_Waiters{};
        Scheduling::Scheduler* m_Scheduler{};
        Scheduling::Thread* m_Worker{};
        Uint64 m_WakeCount{};
    };
}
