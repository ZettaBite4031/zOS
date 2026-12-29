#include <Kernel/Scheduling/Thread.hpp>
#include <Kernel/Synchronization/Mutex.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Architecture/AMD64/ProcessorLocal.hpp>
#include <Kernel/Architecture/AMD64/UserMode.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>

namespace Zos::Kernel::Scheduling {
    ThreadInitializationError Thread::InitializeBootstrap(ThreadId id, Processes::Process& owning_process, Memory::KernelStack& current_stack) noexcept {
        if (LifecycleState() != Objects::ObjectState::Uninitialized || m_Initialized || m_OwningProcess != nullptr || m_ProcessNext != nullptr || m_Stack != nullptr || m_OwnedStack.IsInitialized())
            return ThreadInitializationError::AlreadyInitialized;

        if (!owning_process.IsInitialized() || owning_process.OwnsAddressSpace() ||
            owning_process.State() != Processes::ProcessState::Active || !current_stack.IsInitialized())
            return ThreadInitializationError::InvalidDependency;

        if (!InitializeObject(ObjectKind) ||
            !SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(owning_process.SecurityToken().Identity(), ThreadQuery)))
            return ThreadInitializationError::ObjectInitializationFailed;

        m_Id = id;
        m_State = ThreadState::Running;
        m_Entry = nullptr;
        m_EntryContext = nullptr;

        m_Stack = &current_stack;
        m_OwnsStack = false;

        /*
         * There is no saved bootstrap context yet because this thread is
         * already executing. Its first SwitchTo() captures that context.
         */
        m_Context = {};
        m_ContextReady = false;
        m_Initialized = true;

        owning_process.AttachThread(*this);

        Print();
        return ThreadInitializationError::Success;
    }

    ThreadInitializationError Thread::InitializeKernel(ThreadId id, Processes::Process& owning_process, ThreadEntry entry, void* entry_context, Memory::PhysicalMemoryManager& physical_memory,
        Memory::VirtualAddressAllocator& virtual_addresses, Architecture::AMD64::PageMap& page_map, Uint64 stack_page_count) noexcept {
        if (LifecycleState() != Objects::ObjectState::Uninitialized || m_Initialized || m_OwningProcess != nullptr || m_ProcessNext != nullptr || m_Stack != nullptr || m_OwnedStack.IsInitialized())
            return ThreadInitializationError::AlreadyInitialized;

        if (!owning_process.IsInitialized() || owning_process.State() != Processes::ProcessState::Active ||
            (owning_process.OwnsAddressSpace() && (owning_process.ThreadCount() != 0 || !owning_process.InitialCapabilitiesOpen())) ||
            !physical_memory.IsInitialized() || !virtual_addresses.IsInitialized() ||
            !page_map.IsInitialized() || !page_map.IsActive())
            return ThreadInitializationError::InvalidDependency;

        if (entry == nullptr)
            return ThreadInitializationError::InvalidEntry;

        const auto stack_error = m_OwnedStack.Initialize(physical_memory, virtual_addresses, page_map, stack_page_count);
        if (stack_error != Memory::KernelStackInitializationError::Success) {
            if (stack_error == Memory::KernelStackInitializationError::RollbackFailed)
                Diagnostics::Fatal("Thread", "stack initialization rollback failed");
            return ThreadInitializationError::StackInitializationFailed;
        }

        if (!Architecture::AMD64::PrepareThreadContext(m_Context, m_OwnedStack, &StartContext, this)) {
            if (!m_OwnedStack.Release()) Diagnostics::Fatal("Thread", "stack rollback failed");
            return ThreadInitializationError::ContextInitializationFailed;
        }

        if (!InitializeObject(ObjectKind)) {
            if (!m_OwnedStack.Release()) Diagnostics::Fatal("Thread", "stack rollback failed");
            return ThreadInitializationError::ObjectInitializationFailed;
        }
        if (!SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(owning_process.SecurityToken().Identity(), ThreadQuery)))
            Diagnostics::Fatal("Thread", "initial thread security policy invalid");

        m_Id = id;
        m_State = ThreadState::Ready;
        m_Entry = entry;
        m_EntryContext = entry_context;

        m_Stack = &m_OwnedStack;
        m_OwnsStack = true;
        m_ContextReady = true;
        m_Initialized = true;

        owning_process.AttachThread(*this);

        Print();
        return ThreadInitializationError::Success;
    }

    bool Thread::ReclaimExecution() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        auto* processor = Architecture::AMD64::CurrentProcessor();
        const auto entry_stack = Architecture::AMD64::CurrentKernelEntryStack();
        if (!m_Initialized || processor == nullptr || entry_stack.IsNull() || processor->CurrentThread == this ||
            m_OwningProcess == nullptr || m_Stack == nullptr || m_ReadyQueued ||
            m_ReadyNext != nullptr || m_WaitQueue != nullptr || m_WaitNext != nullptr ||
            m_WaitResult != Synchronization::SynchronizationError::InvalidState || m_OwnedMutexHead != nullptr ||
            (m_State != ThreadState::Terminated && !(m_State == ThreadState::Ready && m_Scheduler == nullptr)) ||
            entry_stack == m_Stack->Top()) return false;

        // The current processor has switched away: no suspended context
        // may ever run again. Only the stack owner releases its backing.
        if (m_OwnsStack && !m_OwnedStack.Release()) return false;
        m_State = ThreadState::Terminated;
        m_ContextReady = false;
        m_Context = {};
        m_Scheduler = nullptr;
        m_Stack = nullptr;
        m_OwnsStack = false;
        m_Entry = nullptr;
        m_EntryContext = nullptr;
        m_UserModeConfigured = false;
        m_UserEntry = m_UserStackTop = m_UserStartupData = {};
        m_OwningProcess->DetachThread(*this);

        if (!EnableOwnerRelease([](Objects::Object& base) noexcept {
            auto& thread = static_cast<Thread&>(base);
            if (thread.m_Stack != nullptr || thread.m_OwningProcess != nullptr || thread.m_ContextReady)
                Diagnostics::Fatal("Thread", "finalization with live execution resources");
            thread.m_Initialized = false;
        }) || !ReleaseOwner()) Diagnostics::Fatal("Thread", "thread owner retirement failed");
        return true;
    }

    ThreadSwitchError Thread::SwitchTo(Thread& next) noexcept {
        // Direct context switches are a bootstrap-only primitive. Once the
        // scheduler owns the contexts, all transfers must update its queues.
        if (m_Scheduler != nullptr || next.m_Scheduler != nullptr)
            return ThreadSwitchError::CurrentStateInvalid;
        return TransferTo(next, TransferDisposition::Ready);
    }

    ThreadSwitchError Thread::TransferTo(Thread& next, TransferDisposition disposition) noexcept {
        if (!m_Initialized || !next.m_Initialized || &next == this)
            return ThreadSwitchError::InvalidThread;

        if (Architecture::AMD64::InterruptsEnabled())
            return ThreadSwitchError::InterruptsEnabled;

        Architecture::AMD64::ProcessorLocal* processor = Architecture::AMD64::CurrentProcessor();
        if (processor == nullptr || processor->CurrentThread != this)
            return ThreadSwitchError::NotCurrentThread;

        if (m_State != ThreadState::Running || m_Scheduler != next.m_Scheduler ||
            (m_Scheduler != nullptr && processor->LocalScheduler != m_Scheduler))
            return ThreadSwitchError::CurrentStateInvalid;

        if (disposition == TransferDisposition::Blocked) {
            if (m_WaitQueue == nullptr || m_WaitNext != nullptr)
                return ThreadSwitchError::WaitStateInvalid;
        } else if (m_WaitQueue != nullptr || m_WaitNext != nullptr) {
            return ThreadSwitchError::WaitStateInvalid;
        }

        if (next.m_State != ThreadState::Ready || !next.m_ContextReady ||
            next.m_WaitQueue != nullptr || next.m_WaitNext != nullptr)
            return ThreadSwitchError::TargetNotReady;

        if (m_Stack == nullptr || next.m_Stack == nullptr ||
            !Architecture::AMD64::SetCurrentKernelEntryStack(next.m_Stack ->Top()))
            return ThreadSwitchError::KernelPrivilegeStackUpdateFailed;

        Architecture::AMD64::PageMap* current_space = m_OwningProcess != nullptr ? m_OwningProcess->AddressSpace() : nullptr;
        Architecture::AMD64::PageMap* next_space = next.m_OwningProcess != nullptr ? next.m_OwningProcess->AddressSpace() : nullptr;
        if (current_space == nullptr || next_space == nullptr || !current_space->IsActive()) {
            (void)Architecture::AMD64::SetCurrentKernelEntryStack(m_Stack->Top());
            return ThreadSwitchError::AddressSpaceSwitchFailed;
        }

        if (current_space != next_space) {
            const auto address_space_error = next_space->SwitchTo();
            if (address_space_error != Architecture::AMD64::PageMapSwitchError::Success) {
                (void)Architecture::AMD64::SetCurrentKernelEntryStack(m_Stack->Top());
                return ThreadSwitchError::AddressSpaceSwitchFailed;
            }
        }

        switch (disposition) {
        case TransferDisposition::Ready:
            m_State = ThreadState::Ready;
            m_ContextReady = true;
            break;

        case TransferDisposition::Blocked:
            m_State = ThreadState::Blocked;
            m_ContextReady = true;
            break;

        case TransferDisposition::Terminated:
            MarkTerminated();
            break;
        }

        next.m_State = ThreadState::Running;
        processor->CurrentThread = &next;

        Architecture::AMD64::SwitchThreadContext(&m_Context, &next.m_Context);

        if (disposition == TransferDisposition::Terminated)
            Diagnostics::Fatal("Thread", "terminated thread unexpectedly resumed");

        if (m_Stack == nullptr || Architecture::AMD64::CurrentKernelEntryStack() != m_Stack->Top())
            return ThreadSwitchError::ResumeKernelPrivilegeStackMismatch;

        processor = Architecture::AMD64::CurrentProcessor();
        if (processor == nullptr || processor->CurrentThread != this || m_State != ThreadState::Running)
            return ThreadSwitchError::ResumeStateMismatch;

        if (m_OwningProcess == nullptr || m_OwningProcess->AddressSpace() == nullptr || !m_OwningProcess->AddressSpace()->IsActive())
            return ThreadSwitchError::ResumeAddressSpaceMismatch;

        return ThreadSwitchError::Success;
    }

    [[noreturn]] void Thread::TerminateAndSwitchTo(Thread& next) noexcept {
        const ThreadSwitchError error = TransferTo(next, TransferDisposition::Terminated);
        Diagnostics::Fatal("Thread", Describe(error));
    }

    void Thread::MarkTerminated() noexcept {
        if (!m_Initialized || m_State != ThreadState::Running || m_OwningProcess == nullptr)
            Diagnostics::Fatal("Thread", "invalid thread termination transition");

        if (m_OwnedMutexHead != nullptr) {
            auto* processor = Architecture::AMD64::CurrentProcessor();
            if (processor == nullptr || processor->LocalScheduler == nullptr)
                Diagnostics::Fatal("Mutex", "owner termination has no scheduler");
            Synchronization::Mutex::AbandonOwned(*this, *processor->LocalScheduler);
        }

        m_State = ThreadState::Terminated;

        /*
         * The low-level switch will still write the abandoned CPU context into
         * m_Context, but ContextReady stays false so the scheduler can never
         * legally dispatch this thread again.
         */
        m_ContextReady = false;
        m_ReadyNext = nullptr;
        m_ReadyQueued = false;

        m_OwningProcess->NotifyThreadTerminated(*this);
    }

    void Thread::StartContext(void* argument) noexcept {
        Thread* thread = static_cast<Thread*>(argument);

        if (thread == nullptr || !thread->m_Initialized || thread->m_OwningProcess == nullptr ||
            thread->m_State != ThreadState::Running || thread->m_Entry == nullptr)
            Diagnostics::Fatal("Thread", "fresh kernel thread entered with invalid state");

        Architecture::AMD64::ProcessorLocal* processor = Architecture::AMD64::CurrentProcessor();
        if (processor == nullptr || processor->CurrentThread != thread)
            Diagnostics::Fatal("Thread", "fresh kernel thread does not own the current processor");

        if (processor->LocalScheduler != nullptr && processor->LocalScheduler->PreemptionEnabled())
            __asm__ volatile("sti" ::: "memory");

        thread->m_Entry(thread->m_EntryContext);

        thread->m_State = ThreadState::Terminated;

        Diagnostics::Fatal("Thread", "kernel thread entry returned instead of terminating through the scheduler");
    }

    ThreadUserModeError Thread::ConfigureUserMode(Memory::VirtualAddress entry, Memory::VirtualAddress stack_top, Memory::VirtualAddress startup_data) noexcept {
        if (!m_Initialized) return ThreadUserModeError::NotInitialized;
        if (m_UserModeConfigured) return ThreadUserModeError::AlreadyConfigured;
        if (m_State != ThreadState::Ready) return ThreadUserModeError::InvalidState;
        if (m_OwningProcess == nullptr || m_OwningProcess->AddressSpace() == nullptr ||
            !m_OwningProcess->SecurityToken().IsUserToken())
            return ThreadUserModeError::InvalidProcess;

        if (entry.IsNull() || stack_top.IsNull() ||
            !Architecture::AMD64::PageMap::IsCanonical(entry) ||
            !Architecture::AMD64::PageMap::IsCanonical(stack_top) ||
            (!startup_data.IsNull() && (!Architecture::AMD64::PageMap::IsCanonical(startup_data) ||
                startup_data.Value() >= 0x0000800000000000ULL)) ||
            entry.Value() >= 0x0000800000000000ULL ||
            stack_top.Value() >= 0x0000800000000000ULL ||
            (stack_top.Value() & 0xFULL) != 0 ||
            stack_top.Value() < sizeof(Uint64))
            return ThreadUserModeError::InvalidState;

        const Architecture::AMD64::PageMap* address_space = m_OwningProcess->AddressSpace();
        const auto code = address_space->Translate(entry);

        if (!code.Mapped ||
            !Memory::HasAccess(code.Options.Access, Memory::PageAccess::Read) ||
            !Memory::HasAccess(code.Options.Access, Memory::PageAccess::Execute) ||
            !Memory::HasAccess(code.Options.Access, Memory::PageAccess::User) ||
            Memory::HasAccess(code.Options.Access, Memory::PageAccess::Write) ||
            Memory::HasAccess(code.Options.Access, Memory::PageAccess::Global))
            return ThreadUserModeError::InvalidEntryMapping;

        const auto stack = address_space->Translate(stack_top - sizeof(Uint64));

        if (!stack.Mapped ||
            !Memory::HasAccess(stack.Options.Access, Memory::PageAccess::Read) ||
            !Memory::HasAccess(stack.Options.Access, Memory::PageAccess::Write) ||
            !Memory::HasAccess(stack.Options.Access, Memory::PageAccess::User) ||
            Memory::HasAccess(stack.Options.Access, Memory::PageAccess::Execute) ||
            Memory::HasAccess(stack.Options.Access, Memory::PageAccess::Global))
            return ThreadUserModeError::InvalidStackMapping;

        if (!startup_data.IsNull()) {
            const auto startup = address_space->Translate(startup_data);
            if (!startup.Mapped ||
                !Memory::HasAccess(startup.Options.Access, Memory::PageAccess::Read) ||
                !Memory::HasAccess(startup.Options.Access, Memory::PageAccess::User) ||
                Memory::HasAccess(startup.Options.Access, Memory::PageAccess::Write) ||
                Memory::HasAccess(startup.Options.Access, Memory::PageAccess::Execute) ||
                Memory::HasAccess(startup.Options.Access, Memory::PageAccess::Global))
                return ThreadUserModeError::InvalidState;
        }

        m_UserEntry = entry;
        m_UserStackTop = stack_top;
        m_UserStartupData = startup_data;
        m_UserModeConfigured = true;

        return ThreadUserModeError::Success;
    }

    [[noreturn]] void Thread::EnterUserMode() noexcept {
        if (!m_Initialized || !m_UserModeConfigured || m_State != ThreadState::Running ||
            m_OwningProcess == nullptr || m_OwningProcess->AddressSpace() == nullptr ||
            !m_OwningProcess->SecurityToken().IsUserToken() || m_OwningProcess->InitialCapabilitiesOpen() ||
            !m_OwningProcess->AddressSpace()->IsActive() || m_Stack == nullptr)
            Diagnostics::Fatal("Thread", "user-mode transition requested from invalid thread state");


        Architecture::AMD64::ProcessorLocal* processor = Architecture::AMD64::CurrentProcessor();
        if (processor == nullptr || processor->CurrentThread != this)
            Diagnostics::Fatal("Thread", "user-mode transition thread does not own the processor");

        if (Architecture::AMD64::CurrentKernelEntryStack() != m_Stack->Top())
            Diagnostics::Fatal("Thread", "kernel entry stack does not match the user thread kernel stack");

        Architecture::AMD64::EnterUserMode(m_UserEntry, m_UserStackTop, m_UserStartupData);
    }

    void Thread::Print() const noexcept {
        Diagnostics::Write(m_OwnsStack ? "[zOS/Thread] Kernel thread created.\n" : "[zOS/Thread] Bootstrap thread initialized.\n");

        Diagnostics::Write("[zOS/Thread] Thread ID: ");
        Diagnostics::WriteDecimal(m_Id);
        Diagnostics::Write("\n");

        Diagnostics::Write("[zOS/Thread] Object ID: ");
        Diagnostics::WriteDecimal(Objects::Object::Id());
        Diagnostics::Write("\n");

        if (m_OwningProcess != nullptr) {
            Diagnostics::Write("[zOS/Thread] Process ID: ");
            Diagnostics::WriteDecimal(m_OwningProcess->Id());
            Diagnostics::Write("\n");
        }

        Diagnostics::Write("[zOS/Thread] State: ");
        Diagnostics::Write(StateName(m_State));
        Diagnostics::Write("\n");

        Diagnostics::Write("[zOS/Thread] Stack ownership: ");
        Diagnostics::Write(m_OwnsStack ? "owned\n" : "borrowed\n");

        if (m_Stack != nullptr) {
            Diagnostics::Write("[zOS/Thread] Stack bottom: ");
            Diagnostics::WriteHex(m_Stack->Bottom().Value());
            Diagnostics::Write("\n");

            Diagnostics::Write("[zOS/Thread] Stack top: ");
            Diagnostics::WriteHex(m_Stack->Top().Value());
            Diagnostics::Write("\n");
        }
    }

    const char* Thread::StateName(ThreadState state) noexcept {
        switch (state) {
        case ThreadState::Ready: return "ready";
        case ThreadState::Running: return "running";
        case ThreadState::Blocked: return "blocked";
        case ThreadState::Terminated: return "terminated";
        default: return "unknown";
        }
    }

    const char* Thread::Describe(ThreadInitializationError error) noexcept {
        switch (error) {
        case ThreadInitializationError::Success: return "success";
        case ThreadInitializationError::AlreadyInitialized: return "thread is already initialized";
        case ThreadInitializationError::InvalidDependency: return "thread initialization dependency is invalid";
        case ThreadInitializationError::InvalidEntry: return "kernel thread entry point is invalid";
        case ThreadInitializationError::StackInitializationFailed: return "failed to initialize the kernel thread stack";
        case ThreadInitializationError::ContextInitializationFailed: return "failed to prepare the initial kernel thread context";
        case ThreadInitializationError::ObjectInitializationFailed: return "failed to initialize thread object identity";
        default: return "unknown thread initialization error";
        }
    }

    const char* Thread::Describe(ThreadSwitchError error) noexcept {
        switch (error) {
        case ThreadSwitchError::Success: return "success";
        case ThreadSwitchError::InvalidThread: return "cooperative switch thread is invalid";
        case ThreadSwitchError::InterruptsEnabled: return "cooperative context switching requires maskable interrupts to be disabled";
        case ThreadSwitchError::NotCurrentThread: return "outgoing thread is not the current processor thread";
        case ThreadSwitchError::CurrentStateInvalid: return "outgoing thread is not running";
        case ThreadSwitchError::WaitStateInvalid: return "thread wait-queue state is invalid for the requested transfer";
        case ThreadSwitchError::TargetNotReady: return "target thread is not ready or has no resumable context";
        case ThreadSwitchError::ResumeStateMismatch: return "resumed thread state does not match processor ownership";
        case ThreadSwitchError::AddressSpaceSwitchFailed: return "failed to activate the target thread process address space";
        case ThreadSwitchError::ResumeAddressSpaceMismatch: return "resumed thread address space does not match process ownership";
        case ThreadSwitchError::KernelPrivilegeStackUpdateFailed: return "failed to update the target thread kernel-entry stack";
        case ThreadSwitchError::ResumeKernelPrivilegeStackMismatch: return "resumed thread does not own the active kernel-entry stack";
        default: return "unknown cooperative thread switch error";
        }
    }

    const char* Thread::Describe(ThreadUserModeError error) noexcept {
        switch (error) {
        case ThreadUserModeError::Success: return "success";
        case ThreadUserModeError::NotInitialized: return "thread is not initialized";
        case ThreadUserModeError::AlreadyConfigured: return "thread already has user-mode execution state";
        case ThreadUserModeError::InvalidState: return "thread state is invalid for user-mode configuration";
        case ThreadUserModeError::InvalidProcess: return "thread does not have a valid owning process address space";
        case ThreadUserModeError::InvalidEntryMapping: return "user entry point is not mapped executable user memory";
        case ThreadUserModeError::InvalidStackMapping: return "user stack is not mapped writable user memory";
        default: return "unknown thread user-mode configuration error";
        }
    }
}
