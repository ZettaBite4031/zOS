// Host context harness for the real Scheduler, WaitQueue, and deferred queue.
// ucontext supplies cooperative stacks; CR3, TSS, IRQ entry and real CPU
// context mechanics remain the responsibility of the QEMU acceptance suite.
#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Runtime/DeferredWork.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Synchronization/Event.hpp>
#include <Kernel/Synchronization/Semaphore.hpp>
#include <Kernel/Synchronization/Mutex.hpp>
#include <Kernel/Synchronization/Timer.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Time/Clock.hpp>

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
    HostContext g_Contexts[16]{};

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

    void BuildThread(Thread& thread, ThreadId id, ThreadEntry entry, void* context = nullptr) {
        assert(thread.InitializeKernel(id, g_Process, entry, context, g_Memory.Physical,
            g_Memory.KernelAddresses, g_Memory.KernelPageMap, 8) == ThreadInitializationError::Success);
    }
    using Synchronization::SynchronizationError;
    struct Probe {
        Thread Worker{};
        Objects::Object* Object{};
        SynchronizationError Result{SynchronizationError::InvalidState};
        IPC::PortError PortResult{IPC::PortError::QueueCorrupted};
        Zos::ABI::IpcMessage Message{};
    };
    Probe g_Probes[9]{};
    unsigned g_ProbeCount{};

    void ProbeEntry(void* value) noexcept {
        auto& probe = *static_cast<Probe*>(value);
        switch (probe.Object->Type()) {
        case Objects::ObjectType::Event: probe.Result = static_cast<Synchronization::Event&>(*probe.Object).Wait(g_Scheduler); break;
        case Objects::ObjectType::Semaphore: probe.Result = static_cast<Synchronization::Semaphore&>(*probe.Object).Wait(g_Scheduler); break;
        case Objects::ObjectType::Mutex: probe.Result = static_cast<Synchronization::Mutex&>(*probe.Object).Wait(g_Scheduler); break;
        case Objects::ObjectType::Timer: probe.Result = static_cast<Synchronization::Timer&>(*probe.Object).Wait(g_Scheduler); break;
        case Objects::ObjectType::Port: probe.PortResult = static_cast<IPC::Port&>(*probe.Object).Receive(g_Scheduler, probe.Message); break;
        default: std::abort();
        }
        Architecture::AMD64::ScopedInterruptDisable guard{};
        g_Scheduler.TerminateCurrent();
    }

    Probe& Block(Objects::Object& object) {
        assert(g_ProbeCount < sizeof(g_Probes) / sizeof(g_Probes[0]));
        auto& probe = g_Probes[g_ProbeCount++];
        probe.Object = &object;
        probe.Message.Type = 0x1234;
        BuildThread(probe.Worker, 100 + g_ProbeCount, &ProbeEntry, &probe);
        assert(g_Scheduler.RegisterThread(probe.Worker) == SchedulerRegistrationError::Success);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success);
        assert(probe.Worker.State() == ThreadState::Blocked && g_Scheduler.Validate());
        return probe;
    }

    void VerifyClosure() {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        const auto blocked = g_Scheduler.BlockedCount();

        Synchronization::Event event{};
        assert(event.Initialize(Synchronization::EventResetMode::Automatic) == SynchronizationError::Success);
        auto& first = Block(event);
        auto& middle = Block(event);
        auto& last = Block(event);
        assert(event.WaiterCount() == 3 && event.ReferenceCount() == 4);
        assert(g_Scheduler.CancelWait(middle.Worker) == SynchronizationError::Success);
        assert(g_Scheduler.CancelWait(middle.Worker) == SynchronizationError::InvalidState);
        assert(event.Signal(g_Scheduler) == SynchronizationError::Success);
        assert(g_Scheduler.CancelWait(first.Worker) == SynchronizationError::InvalidState);
        assert(event.WaiterCount() == 1 && event.Close(g_Scheduler) == SynchronizationError::Success);
        assert(event.Close(g_Scheduler) == SynchronizationError::Success && event.Wait(g_Scheduler) == SynchronizationError::Closed);
        assert(event.Signal(g_Scheduler) == SynchronizationError::Closed && event.ReleaseOwner());
        assert(event.ReferenceCount() == 3 && event.LifecycleState() == Objects::ObjectState::Closing);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success);
        assert(first.Result == SynchronizationError::Success && middle.Result == SynchronizationError::Cancelled &&
            last.Result == SynchronizationError::Closed && event.LifecycleState() == Objects::ObjectState::Destroyed);

        Synchronization::Semaphore semaphore{};
        assert(semaphore.Initialize(0, 1) == SynchronizationError::Success);
        auto& sem = Block(semaphore);
        assert(g_Scheduler.CancelWait(sem.Worker) == SynchronizationError::Success && semaphore.WaiterCount() == 0);
        assert(semaphore.Release(g_Scheduler) == SynchronizationError::Success && semaphore.Count() == 1);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success && sem.Result == SynchronizationError::Cancelled);
        assert(semaphore.Close(g_Scheduler) == SynchronizationError::Success && semaphore.Count() == 0);
        assert(semaphore.Wait(g_Scheduler) == SynchronizationError::Closed && semaphore.Release(g_Scheduler) == SynchronizationError::Closed);
        assert(semaphore.ReleaseOwner() && semaphore.LifecycleState() == Objects::ObjectState::Destroyed);

        Synchronization::Mutex mutex{};
        assert(mutex.Initialize() == SynchronizationError::Success && mutex.Wait(g_Scheduler) == SynchronizationError::Success);
        auto& lock = Block(mutex);
        assert(mutex.Close(g_Scheduler) == SynchronizationError::Success && mutex.Owner() == &g_Bootstrap && mutex.WaiterCount() == 0);
        assert(mutex.ReleaseOwner() && mutex.ReferenceCount() == 2);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success && lock.Result == SynchronizationError::Closed);
        assert(mutex.Release(g_Scheduler) == SynchronizationError::Success && mutex.LifecycleState() == Objects::ObjectState::Destroyed);

        Synchronization::Timer timer{};
        assert(timer.Initialize() == SynchronizationError::Success);
        auto& timer_cancel = Block(timer);
        assert(timer.Cancel(g_Scheduler) == SynchronizationError::Success && !timer.IsSignaled() && timer.WaiterCount() == 0);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success && timer_cancel.Result == SynchronizationError::Cancelled);
        auto& timer_close = Block(timer);
        assert(timer.Close(g_Scheduler) == SynchronizationError::Success && timer.ReleaseOwner());
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success && timer_close.Result == SynchronizationError::Closed &&
            timer.LifecycleState() == Objects::ObjectState::Destroyed);

        IPC::Port port{};
        assert(port.Initialize() == IPC::PortError::Success);
        auto& receiver_cancel = Block(port);
        auto& receiver_close = Block(port);
        assert(g_Scheduler.CancelWait(receiver_cancel.Worker) == SynchronizationError::Success);
        assert(port.Close(g_Scheduler) == IPC::PortError::Success && port.ReceiverCount() == 0);
        assert(port.Send(g_Process, 1, 2, 3, 4, 5, g_Scheduler) == IPC::PortError::Closed);
        Zos::ABI::IpcMessage message{}; message.Type = 42;
        assert(port.TryReceive(message) == IPC::PortError::Closed && message.Type == 42);
        assert(port.ReleaseOwner() && port.ReferenceCount() == 2);
        assert(g_Scheduler.Yield() == SchedulerYieldError::Success &&
            receiver_cancel.PortResult == IPC::PortError::Cancelled && receiver_close.PortResult == IPC::PortError::Closed &&
            receiver_cancel.Message.Type == 0x1234 && receiver_close.Message.Type == 0x1234 &&
            port.LifecycleState() == Objects::ObjectState::Destroyed);

        IPC::Port queued{};
        assert(queued.Initialize() == IPC::PortError::Success);
        assert(queued.Send(g_Process, 1, 2, 3, 4, 5, g_Scheduler) == IPC::PortError::Success && queued.MessageCount() == 1);
        assert(queued.Close(g_Scheduler) == IPC::PortError::Success && queued.MessageCount() == 0 && queued.Validate());
        assert(queued.ReleaseOwner());
        assert(g_Scheduler.BlockedCount() == blocked && g_Scheduler.ReadyCount() == 0 && g_Scheduler.Validate());
        std::puts("Production cancellation, endpoint closure, and retained reference drain verified.");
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
    ProcessInitializationError Process::InitializeKernel(ProcessId id, Architecture::AMD64::PageMap&) noexcept {
        m_Id = id; m_Initialized = true; m_State = ProcessState::Active;
        m_SecurityToken = Security::Token::Kernel(1);
        return ProcessInitializationError::Success;
    }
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

    assert(g_Process.InitializeKernel(0, g_Memory.KernelPageMap) == Processes::ProcessInitializationError::Success);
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
    VerifyClosure();
    std::puts("Production scheduler/wait queue/deferred worker verified with host context transfers.");
}
