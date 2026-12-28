#include <Kernel/Runtime/DeferredWork.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>

namespace Zos::Kernel::Runtime {
    bool DeferredWorkQueue::Initialize(Scheduling::Scheduler& scheduler, Scheduling::Thread& worker) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Scheduler != nullptr || !scheduler.IsLocal() || !worker.IsInitialized() ||
            worker.State() != Scheduling::ThreadState::Ready || scheduler.IsIdle(worker)) return false;
        m_Scheduler = &scheduler;
        m_Worker = &worker;
        return true;
    }

    WorkSubmission DeferredWorkQueue::Submit(WorkItem item) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Scheduler == nullptr || !m_Scheduler->IsLocal()) return WorkSubmission::Invalid;
        const auto result = m_Ring.Push(item);
        if (result == WorkSubmission::Accepted) {
            Scheduling::Thread* woken{};
            if (m_Waiters.WakeOne(*m_Scheduler, woken) != Synchronization::SynchronizationError::Success ||
                (woken != nullptr && woken != m_Worker))
                Diagnostics::Fatal("Runtime", "deferred work publication failed to wake its consumer");
        }
        return result;
    }

    WorkItem DeferredWorkQueue::WaitForWork() noexcept {
        if (!Architecture::AMD64::InterruptsEnabled())
            Diagnostics::Fatal("Runtime", "deferred worker entered with interrupts masked");
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Scheduler == nullptr || !m_Scheduler->IsLocal() || m_Scheduler->CurrentThread() != m_Worker)
            Diagnostics::Fatal("Runtime", "deferred queue consumed by an invalid thread");

        WorkItem item{};
        while (!m_Ring.Pop(item)) {
            // Inspection and wait publication share a single interrupt-masked
            // interval; a submit cannot slip between observing empty and sleep.
            if (m_Waiters.BlockCurrent(*m_Scheduler) != Synchronization::SynchronizationError::Success)
                Diagnostics::Fatal("Runtime", "deferred worker could not block");
            ++m_WakeCount;
        }
        // RAII restores IF before the caller executes the work function.
        return item;
    }
}
