// Host context harness for the real Scheduler, WaitQueue, and deferred queue.
// ucontext supplies cooperative stacks; CR3, TSS, IRQ entry and real CPU
// context mechanics remain the responsibility of the QEMU acceptance suite.
#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Runtime/DeferredWork.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ucontext.h>

using namespace Zos::Kernel;
using namespace Scheduling;

namespace {
    Architecture::AMD64::ProcessorLocal g_Processor{};
    Processes::Process g_Process{};
    Memory::State g_Memory{};
    Scheduler g_Scheduler{};
    Thread g_Bootstrap{}, g_Idle{}, g_Worker{}, g_Deferred{};
    Synchronization::WaitQueue g_BootstrapWait{}, g_WorkerWait{};
    Runtime::DeferredWorkQueue g_Work{};
    enum class IdleAction { WakeBootstrap, PublishWork };
    IdleAction g_IdleAction{};
    int g_WorkerPhase{}, g_WorkRuns{};

    struct HostContext final {
        Thread* Owner{};
        ucontext_t Context{};
        alignas(16) unsigned char Stack[64 * 1024]{};
    };
    HostContext g_Contexts[4]{};

    HostContext& ContextFor(Thread& thread) noexcept {
        for (auto& context : g_Contexts) {
            if (context.Owner == &thread) return context;
            if (context.Owner == nullptr) {
                context.Owner = &thread;
                return context;
            }
        }
        std::abort();
    }

    void Fresh() {
        auto* thread = g_Processor.CurrentThread;
        assert(thread != nullptr && thread->Entry() != nullptr);
        Architecture::AMD64::HostInterruptsEnabled = g_Scheduler.PreemptionEnabled();
        thread->Entry()(thread->EntryContext());
        std::abort();
    }

    void Work(void*) noexcept {
        assert(g_Scheduler.CurrentThread() == &g_Deferred && Architecture::AMD64::InterruptsEnabled());
        ++g_WorkRuns;
        if (g_WorkRuns == 2) {
            Thread* woken{};
            assert(g_BootstrapWait.WakeOne(g_Scheduler, woken) == Synchronization::SynchronizationError::Success);
            assert(woken == &g_Bootstrap);
        }
    }

    void Idle(void*) noexcept {
        for (;;) {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            assert(g_Scheduler.CurrentThread() == &g_Idle && g_Scheduler.ReadyCount() == 0);
            assert(g_Scheduler.Validate());
            assert(g_Scheduler.RegisterThread(g_Idle) == SchedulerRegistrationError::CurrentThread);
            assert(g_WorkerWait.BlockCurrent(g_Scheduler) == Synchronization::SynchronizationError::InvalidState);
            if (g_IdleAction == IdleAction::WakeBootstrap) {
                Thread* woken{};
                assert(g_BootstrapWait.WakeOne(g_Scheduler, woken) == Synchronization::SynchronizationError::Success);
                assert(woken == &g_Bootstrap);
            } else {
                assert(g_Work.Submit({&Work, nullptr}) == Runtime::WorkSubmission::Accepted);
                assert(g_Work.Submit({&Work, nullptr}) == Runtime::WorkSubmission::Coalesced);
            }
            assert(g_Scheduler.Preempt() == SchedulerPreemptionError::Success);
        }
    }

    void Worker(void*) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        assert(g_Scheduler.CurrentThread() == &g_Worker && g_Scheduler.Validate());
        g_WorkerPhase = 1;
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success);
        g_WorkerPhase = 2;
        assert(g_WorkerWait.BlockCurrent(g_Scheduler) == Synchronization::SynchronizationError::Success);
        g_WorkerPhase = 3;
        g_Scheduler.TerminateCurrent();
    }

    void Deferred(void*) noexcept {
        for (;;) {
            const auto item = g_Work.WaitForWork();
            item.Function(item.Context);
        }
    }

    void BuildThread(Thread& thread, ThreadId id, ThreadEntry entry) {
        assert(thread.InitializeKernel(id, g_Process, entry, nullptr, g_Memory.Physical,
            g_Memory.KernelAddresses, g_Memory.KernelPageMap, 8) == ThreadInitializationError::Success);
    }
}

// Test-only architecture/thread seams. They use the real Thread state fields
// and emulate only the final transfer; no production scheduler logic is copied.
namespace Zos::Kernel::Architecture::AMD64 {
    ProcessorLocal* CurrentProcessor() noexcept { return &g_Processor; }
}
namespace Zos::Kernel::Diagnostics {
    [[noreturn]] void Fatal(const char* area, const char* message) noexcept {
        std::fprintf(stderr, "%s: %s\n", area, message);
        std::abort();
    }
}
namespace Zos::Kernel::Processes {
    bool Process::SealInitialCapabilities() noexcept { return false; }
}
namespace Zos::Kernel::Scheduling {
    ThreadInitializationError Thread::InitializeBootstrap(ThreadId id, Processes::Process& process, Memory::KernelStack& stack) noexcept {
        m_Id = id; m_Initialized = true; m_OwningProcess = &process; m_Stack = &stack; m_State = ThreadState::Running;
        (void)ContextFor(*this);
        return ThreadInitializationError::Success;
    }

    ThreadInitializationError Thread::InitializeKernel(ThreadId id, Processes::Process& process, ThreadEntry entry, void* context,
        Memory::PhysicalMemoryManager&, Memory::VirtualAddressAllocator&, Architecture::AMD64::PageMap&, Uint64) noexcept {
        m_Id = id; m_Initialized = true; m_OwningProcess = &process; m_Stack = &m_OwnedStack;
        m_State = ThreadState::Ready; m_ContextReady = true; m_OwnsStack = true;
        m_Entry = entry; m_EntryContext = context;
        auto& host = ContextFor(*this);
        assert(getcontext(&host.Context) == 0);
        host.Context.uc_stack.ss_sp = host.Stack;
        host.Context.uc_stack.ss_size = sizeof(host.Stack);
        host.Context.uc_link = nullptr;
        makecontext(&host.Context, &Fresh, 0);
        return ThreadInitializationError::Success;
    }

    ThreadSwitchError Thread::TransferTo(Thread& next, TransferDisposition disposition) noexcept {
        assert(!Architecture::AMD64::InterruptsEnabled() && g_Processor.CurrentThread == this);
        assert(m_State == ThreadState::Running && next.m_State == ThreadState::Ready &&
            m_Scheduler == next.m_Scheduler);
        m_State = disposition == TransferDisposition::Ready ? ThreadState::Ready :
            disposition == TransferDisposition::Blocked ? ThreadState::Blocked : ThreadState::Terminated;
        m_ContextReady = disposition != TransferDisposition::Terminated;
        next.m_State = ThreadState::Running;
        g_Processor.CurrentThread = &next;
        assert(swapcontext(&ContextFor(*this).Context, &ContextFor(next).Context) == 0);
        assert(disposition != TransferDisposition::Terminated && g_Processor.CurrentThread == this);
        return ThreadSwitchError::Success;
    }

    [[noreturn]] void Thread::TerminateAndSwitchTo(Thread& next) noexcept {
        (void)TransferTo(next, TransferDisposition::Terminated);
        std::abort();
    }

    const char* Thread::Describe(ThreadSwitchError) noexcept { return "host switch failed"; }
}

int main() {
    using namespace Architecture::AMD64;
    using Synchronization::SynchronizationError;

    // Independent FIFO capacity, duplicate and wraparound checks.
    Runtime::WorkRing ring{};
    int contexts[Runtime::WorkRing::Capacity + 1]{};
    Runtime::WorkItem item{&Work, &contexts[32]};
    assert(!ring.Pop(item) && item.Context == &contexts[32]);
    assert(ring.Push({nullptr, nullptr}) == Runtime::WorkSubmission::Invalid);
    for (unsigned i = 0; i < 32; ++i)
        assert(ring.Push({&Work, &contexts[i]}) == Runtime::WorkSubmission::Accepted);
    assert(ring.Push({&Work, &contexts[32]}) == Runtime::WorkSubmission::Full);
    assert(ring.Push({&Work, &contexts[0]}) == Runtime::WorkSubmission::Coalesced);
    assert(ring.Count() == 32);
    for (unsigned i = 0; i < 16; ++i)
        assert(ring.Pop(item) && item.Context == &contexts[i]);
    for (unsigned i = 0; i < 16; ++i)
        assert(ring.Push({&Work, &contexts[i]}) == Runtime::WorkSubmission::Accepted);
    for (unsigned i = 16; i < 48; ++i)
        assert(ring.Pop(item) && item.Function == &Work && item.Context == &contexts[i % 32]);
    assert(ring.Count() == 0 && !ring.Pop(item));

    g_Processor.Initialized = true;
    g_Processor.CurrentThread = &g_Bootstrap;
    assert(g_Bootstrap.InitializeBootstrap(0, g_Process, g_Memory.PrimaryStack) == ThreadInitializationError::Success);
    BuildThread(g_Idle, 1, &Idle);
    assert(g_Scheduler.Initialize(g_Processor, g_Idle) == SchedulerInitializationError::Success);
    assert(g_Scheduler.RegisterThread(g_Idle) == SchedulerRegistrationError::InvalidThread);
    assert(g_Scheduler.ReadyCount() == 0 && g_Scheduler.Validate());
    assert(g_Scheduler.Yield() == SchedulerYieldError::Success && g_Scheduler.SwitchCount() == 0);
    assert(g_Scheduler.EnablePreemption());

    BuildThread(g_Worker, 2, &Worker);
    assert(g_Scheduler.RegisterThread(g_Worker) == SchedulerRegistrationError::Success);
    assert(g_Scheduler.RegisterThread(g_Worker) == SchedulerRegistrationError::AlreadyQueued);
    assert(g_Scheduler.Yield() == SchedulerYieldError::Success);
    assert(g_WorkerPhase == 1 && g_Scheduler.ReadyCount() == 1);
    assert(g_Scheduler.Preempt() == SchedulerPreemptionError::Success);
    assert(g_WorkerPhase == 2 && g_Scheduler.BlockedCount() == 1 && g_Scheduler.ReadyCount() == 0);

    // Last ordinary thread blocks; only idle can dispatch the wake.
    assert(g_BootstrapWait.BlockCurrent(g_Scheduler) == SynchronizationError::Success);
    assert(g_Scheduler.IdleDispatchCount() == 1 && g_Scheduler.BlockedCount() == 1 && g_Scheduler.Validate());
    Thread* woken{};
    assert(g_WorkerWait.WakeOne(g_Scheduler, woken) == SynchronizationError::Success && woken == &g_Worker);
    // Last ordinary thread terminates while bootstrap is waiting.
    assert(g_BootstrapWait.BlockCurrent(g_Scheduler) == SynchronizationError::Success);
    assert(g_WorkerPhase == 3 && g_Worker.State() == ThreadState::Terminated && !g_Worker.HasContext());
    assert(g_Scheduler.IdleDispatchCount() == 2 && g_Scheduler.TerminationCount() == 1 &&
        g_Scheduler.BlockedCount() == 0 && g_Scheduler.Validate());

    BuildThread(g_Deferred, 3, &Deferred);
    assert(g_Work.Initialize(g_Scheduler, g_Deferred));
    assert(g_Scheduler.RegisterThread(g_Deferred) == SchedulerRegistrationError::Success);
    assert(g_Work.Submit({nullptr, nullptr}) == Runtime::WorkSubmission::Invalid);
    assert(g_Work.Submit({&Work, nullptr}) == Runtime::WorkSubmission::Accepted);
    assert(g_Work.Submit({&Work, nullptr}) == Runtime::WorkSubmission::Coalesced);
    assert(g_Scheduler.Yield() == SchedulerYieldError::Success);
    assert(g_WorkRuns == 1 && g_Deferred.State() == ThreadState::Blocked && g_Scheduler.ReadyCount() == 0);
    g_IdleAction = IdleAction::PublishWork;
    assert(g_BootstrapWait.BlockCurrent(g_Scheduler) == SynchronizationError::Success);
    assert(g_WorkRuns == 2 && g_Work.WakeCount() == 1 && g_Deferred.State() == ThreadState::Blocked);
    assert(g_Scheduler.IdleDispatchCount() == 3 && g_Scheduler.BlockedCount() == 1 && g_Scheduler.Validate());
    std::puts("Production scheduler/wait queue/deferred worker verified with host context transfers.");
}
