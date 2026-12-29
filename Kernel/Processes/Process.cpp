#include <Kernel/Processes/Process.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Scheduling/Thread.hpp>
#include <Kernel/Security/CapabilityAccess.hpp>

namespace Zos::Kernel::Processes {
    ProcessInitializationError Process::InitializeKernel(ProcessId id, Architecture::AMD64::PageMap& kernel_page_map) noexcept {
        if (m_Initialized || m_PageMap != nullptr)
            return ProcessInitializationError::AlreadyInitialized;

        if (id != 0 || !kernel_page_map.IsInitialized() || !kernel_page_map.IsMetadataPromoted() || !kernel_page_map.IsActive())
            return ProcessInitializationError::InvalidDependency;

        if (!InitializeObject(ObjectKind))
            return ProcessInitializationError::ObjectInitializationFailed;

        m_SecurityToken = Security::Token::Kernel(Objects::Object::Id());
        if (!SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(m_SecurityToken.Identity(), ProcessQuery)))
            return ProcessInitializationError::ObjectInitializationFailed;

        if (m_Handles.Initialize() != Objects::HandleError::Success)
            return ProcessInitializationError::HandleTableInitializationFailed;

        m_Id = id;
        m_State = ProcessState::Active;

        m_PageMap = &kernel_page_map;
        m_OwnsPageMap = false;

        m_ThreadHead = nullptr;
        m_ThreadTail = nullptr;
        m_ThreadCount = 0;

        m_FaultRecord = {};
        m_ExitRecord = {};
        m_Initialized = true;

        Print();
        return ProcessInitializationError::Success;
    }

    ProcessInitializationError Process::InitializeIsolated(ProcessId id, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap,
        const Architecture::AMD64::PageMap& kernel_page_map, ABI::SecurityValue service_id, const Process* authority) noexcept {
        if (LifecycleState() != Objects::ObjectState::Uninitialized || m_Initialized || m_PageMap != nullptr || m_OwnedPageMap.IsInitialized())
            return ProcessInitializationError::AlreadyInitialized;

        if (id == 0 || (service_id != 0 && (authority == nullptr || !Security::CapabilityAccess::CanManageServices(*authority))) ||
            !physical_memory.IsInitialized() || !physical_memory.IsMetadataAccessPromoted() || !heap.IsInitialized() ||
            !kernel_page_map.IsInitialized() || !kernel_page_map.IsMetadataPromoted())
            return ProcessInitializationError::InvalidDependency;

        const auto initialization_error = m_OwnedPageMap.InitializeRuntime(physical_memory);
        if (initialization_error != Architecture::AMD64::PageMapInitializationError::Success)
            return ProcessInitializationError::AddressSpaceInitializationFailed;

        m_PageMap = &m_OwnedPageMap;
        m_OwnsPageMap = true;
        auto fail = [&](ProcessInitializationError error) noexcept {
            m_State = ProcessState::Terminated;
            if (!ReclaimAddressSpace()) Diagnostics::Fatal("Process", "initialization rollback failed");
            return error;
        };

        const auto install_error = m_OwnedPageMap.InstallKernelMappingsFrom(kernel_page_map);
        if (install_error != Architecture::AMD64::PageMapKernelMappingInstallError::Success)
            return fail(ProcessInitializationError::KernelMappingInstallFailed);

        if (!m_OwnedPageMap.Validate() || m_OwnedPageMap.RootTable() == kernel_page_map.RootTable())
            return fail(ProcessInitializationError::KernelMappingInstallFailed);

        if (!InitializeObject(ObjectKind))
            return fail(ProcessInitializationError::ObjectInitializationFailed);

        m_SecurityToken = service_id == 0 ? Security::Token::Application(Objects::Object::Id()) : Security::Token::Service(service_id, Objects::Object::Id());
        if (!m_SecurityToken.IsUserToken() || !SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(m_SecurityToken.Identity(), ProcessQuery)))
            return fail(ProcessInitializationError::ObjectInitializationFailed);

        if (m_Handles.Initialize() != Objects::HandleError::Success)
            return fail(ProcessInitializationError::HandleTableInitializationFailed);

        if (m_Mappings.Initialize(m_OwnedPageMap, heap) != Memory::UserMappingError::Success)
            return fail(ProcessInitializationError::UserMappingInitializationFailed);

        m_Id = id;
        m_State = ProcessState::Active;
        m_InitialCapabilitiesOpen = true;

        if (m_Modules.Initialize(*this, physical_memory, heap) != Modules::ModuleLoadError::Success)
            return fail(ProcessInitializationError::ModuleManagerInitializationFailed);

        m_ThreadHead = nullptr;
        m_ThreadTail = nullptr;
        m_ThreadCount = 0;

        m_FaultRecord = {};
        m_ExitRecord = {};
        m_Initialized = true;

        Print();
        return ProcessInitializationError::Success;
    }

    bool Process::SealInitialCapabilities() noexcept {
        if (!m_Initialized || !m_OwnsPageMap || m_State != ProcessState::Active || !m_SecurityToken.IsUserToken() ||
            !m_InitialCapabilitiesOpen || m_ThreadCount != 1)
            return false;

        m_InitialCapabilitiesOpen = false;
        return true;
    }

    void Process::NotifyThreadTerminated(Scheduling::Thread& thread) noexcept {
        if (!m_Initialized || thread.m_OwningProcess != this)
            Diagnostics::Fatal("Process", "terminated thread does not belong to its process");

        if (m_State != ProcessState::Terminating) return;
        for (Scheduling::Thread* current = m_ThreadHead; current != nullptr; current = current->m_ProcessNext) {
            if (current->m_State != Scheduling::ThreadState::Terminated) return;
        }

        m_State = ProcessState::Terminated;
    }

    void Process::AttachThread(Scheduling::Thread& thread) noexcept {
        thread.m_OwningProcess = this;
        thread.m_ProcessNext = nullptr;

        if (m_ThreadTail != nullptr) m_ThreadTail->m_ProcessNext = &thread;
        else m_ThreadHead = &thread;

        m_ThreadTail = &thread;
        ++m_ThreadCount;
    }

    void Process::DetachThread(Scheduling::Thread& thread) noexcept {
        Scheduling::Thread* previous{};
        auto* cursor = m_ThreadHead;
        while (cursor != nullptr && cursor != &thread) {
            previous = cursor;
            cursor = cursor->m_ProcessNext;
        }
        if (cursor == nullptr || thread.m_OwningProcess != this || m_ThreadCount == 0)
            Diagnostics::Fatal("Process", "thread detachment lost membership");
        if (previous != nullptr) previous->m_ProcessNext = thread.m_ProcessNext;
        else m_ThreadHead = thread.m_ProcessNext;
        if (m_ThreadTail == &thread) m_ThreadTail = previous;
        thread.m_ProcessNext = nullptr;
        thread.m_OwningProcess = nullptr;
        --m_ThreadCount;
    }

    bool Process::DiscardUnstarted() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || !m_OwnsPageMap || m_State != ProcessState::Active ||
            !m_InitialCapabilitiesOpen || m_ThreadCount != 0 || m_PageMap == nullptr || m_PageMap->IsActive())
            return false;
        CloseMappingsForTermination();
        CloseHandlesForTermination();
        m_InitialCapabilitiesOpen = false;
        m_State = ProcessState::Terminated;
        return true;
    }

    bool Process::ReclaimAddressSpace() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_OwnsPageMap || m_PageMap != &m_OwnedPageMap || m_PageMap->IsActive() ||
            m_State != ProcessState::Terminated || m_ThreadCount != 0 ||
            m_ThreadHead != nullptr || m_ThreadTail != nullptr ||
            (m_Handles.IsInitialized() && m_Handles.ActiveCount() != 0) ||
            (m_Mappings.IsInitialized() && m_Mappings.ViewCount() != 0)) return false;
        if (m_Modules.IsInitialized() && !m_Modules.Destroy())
            Diagnostics::Fatal("Process", "module teardown failed");
        if (m_Mappings.IsInitialized() && !m_Mappings.Destroy())
            Diagnostics::Fatal("Process", "view allocator teardown failed");
        if (!m_OwnedPageMap.DestroyRuntime())
            Diagnostics::Fatal("Process", "private address-space teardown failed");
        m_PageMap = nullptr;
        m_OwnsPageMap = false;
        m_InitialCapabilitiesOpen = false;
        if (HasOwner()) {
            if (!EnableOwnerRelease([](Objects::Object& base) noexcept {
                auto& process = static_cast<Process&>(base);
                if (process.m_PageMap != nullptr || process.m_ThreadCount != 0)
                    Diagnostics::Fatal("Process", "finalization with live execution resources");
                process.m_Initialized = false;
            }) || !ReleaseOwner()) Diagnostics::Fatal("Process", "process owner retirement failed");
        }
        return true;
    }

    void Process::CloseMappingsForTermination() noexcept {
        if (!m_Mappings.IsInitialized()) return;
        const Memory::UserMappingError error = m_Mappings.UnmapAll();
        if (error != Memory::UserMappingError::Success)
            Diagnostics::Fatal("Memory", Memory::UserMappings::Describe(error));
    }

    void Process::CloseHandlesForTermination() noexcept {
        const Objects::HandleError error = m_Handles.CloseAll();

        if (error != Objects::HandleError::Success)
            Diagnostics::Fatal("Handle", Objects::HandleTable::Describe(error));
    }

    bool Process::BeginUserFaultTermination(Uint64 thread_id, const UserFault& fault) noexcept {
        if (!m_Initialized || !m_OwnsPageMap || m_State != ProcessState::Active ||
            m_FaultRecord.Valid || m_ExitRecord.Valid) return false;

        m_FaultRecord = {
            .Valid = true,
            .ThreadId = thread_id,
            .Fault = fault,
        };

        m_State = ProcessState::Terminating;
        CloseMappingsForTermination();
        CloseHandlesForTermination();
        return true;
    }

    bool Process::BeginNormalExit(Uint64 thread_id, Uint32 status) noexcept {
        if (!m_Initialized || !m_OwnsPageMap || m_State != ProcessState::Active ||
            m_ThreadCount != 1 || m_ExitRecord.Valid || m_FaultRecord.Valid)
            return false;

        m_ExitRecord = {
            .Valid = true,
            .ThreadId = thread_id,
            .Status = status,
        };

        m_State = ProcessState::Terminating;
        CloseMappingsForTermination();
        CloseHandlesForTermination();
        return true;
    }

    bool Process::OwnsThread(const Scheduling::Thread& thread) const noexcept {
        if (!m_Initialized || thread.m_OwningProcess != this) return false;

        const Scheduling::Thread* current = m_ThreadHead;
        while (current != nullptr) {
            if (current == &thread) return true;
            current = current->m_ProcessNext;
        }

        return false;
    }

    void Process::Print() const noexcept {
        Diagnostics::Write(m_OwnsPageMap ? "[zOS/Process] Isolated process initialized.\n" : "[zOS/Process] Kernel process initialized.\n");

        Diagnostics::Write("[zOS/Process] Process ID: ");
        Diagnostics::WriteDecimal(m_Id);
        Diagnostics::Write("\n");

        Diagnostics::Write("[zOS/Process] Object ID: ");
        Diagnostics::WriteDecimal(Objects::Object::Id());
        Diagnostics::Write("\n");

        Diagnostics::Write("[zOS/Process] State: ");
        Diagnostics::Write(StateName(m_State));
        Diagnostics::Write("\n");

        if (m_PageMap != nullptr) {
            Diagnostics::Write("[zOS/Process] Address-space ownership: ");
            Diagnostics::Write(m_OwnsPageMap ? "owned\n" : "borrowed\n");

            Diagnostics::Write("[zOS/Process] CR3 root: ");
            Diagnostics::WriteHex(m_PageMap->RootTable().Value());
            Diagnostics::Write("\n");
        }
    }

    const char* Process::StateName(ProcessState state) noexcept {
        switch (state) {
        case ProcessState::Active: return "active";
        case ProcessState::Terminating: return "terminating";
        case ProcessState::Terminated: return "terminated";
        default: return "unknown";
        }
    }

    const char* Process::Describe(ProcessInitializationError error) noexcept {
        switch (error) {
        case ProcessInitializationError::Success: return "success";
        case ProcessInitializationError::AlreadyInitialized: return "process is already initialized";
        case ProcessInitializationError::InvalidDependency: return "process initialization dependency is invalid";
        case ProcessInitializationError::AddressSpaceInitializationFailed: return "failed to initialize the process address space";
        case ProcessInitializationError::KernelMappingInstallFailed: return "failed to install permanent kernel mappings into the process";
        case ProcessInitializationError::ObjectInitializationFailed: return "failed to initialize process object identity";
        case ProcessInitializationError::HandleTableInitializationFailed: return "failed to initialize process handle table";
        case ProcessInitializationError::UserMappingInitializationFailed: return "failed to initialize process user mapping state";
        case ProcessInitializationError::ModuleManagerInitializationFailed: return "failed to initialize process module state";
        default: return "unknown process initialization error";
        }
    }

    [[noreturn]] void ExitCurrentUserProcess(Uint64 status) noexcept {
        using Architecture::AMD64::CurrentProcessor;

        Architecture::AMD64::ProcessorLocal* processor = CurrentProcessor();
        if (processor == nullptr || processor->CurrentThread == nullptr || processor->LocalScheduler == nullptr)
            Diagnostics::Fatal("Process", "process exit arrived without scheduler ownership");

        Scheduling::Thread* thread = processor->CurrentThread;
        Process* process = thread->OwningProcess();

        if (process == nullptr || !process->IsInitialized() || !process->OwnsAddressSpace() ||
            !process->OwnsThread(*thread) || !thread->UserModeConfigured() || process->State() != ProcessState::Active)
            Diagnostics::Fatal("Process", "invalid user process exit context");

        if (!process->BeginNormalExit(thread->Id(), static_cast<Uint32>(status)))
            Diagnostics::Fatal("Process", "failed to begin normal process termination");

        Diagnostics::Write("[zOS/Process] Native process exited. PID: ");
        Diagnostics::WriteDecimal(process->Id());
        Diagnostics::Write(", status: ");
        Diagnostics::WriteDecimal(process->ExitRecord().Status);
        Diagnostics::Write("\n");

        processor->LocalScheduler->TerminateCurrent();
        __builtin_unreachable();
    }

    [[noreturn]] void HandleCurrentUserFault(const UserFault& fault) noexcept {
        using Architecture::AMD64::CurrentProcessor;

        Architecture::AMD64::ProcessorLocal* processor = CurrentProcessor();

        if (processor == nullptr || processor->CurrentThread == nullptr || processor->LocalScheduler == nullptr)
            Diagnostics::Fatal("User", "user fault arrived without scheduler ownership");

        Scheduling::Thread* thread = processor->CurrentThread;
        Process* process = thread->OwningProcess();

        if (process == nullptr || !process->OwnsAddressSpace() || process->State() != ProcessState::Active)
            Diagnostics::Fatal("User", "faulting user thread has invalid process ownership");

        if (!process->BeginUserFaultTermination(thread->Id(), fault))
            Diagnostics::Fatal("User", "failed to begin user-process fault termination");

        const char* fault_name = "unknown";

        switch (fault.Kind) {
        case UserFaultKind::InvalidOpcode: fault_name = "invalid opcode"; break;
        case UserFaultKind::GeneralProtection: fault_name = "general protection"; break;
        case UserFaultKind::PageFault: fault_name = "page fault"; break;
        case UserFaultKind::InvalidSystemCallState: fault_name = "invalid syscall return state"; break;
        case UserFaultKind::ProcessorException: fault_name = "processor exception"; break;
        }

        Diagnostics::Write("[zOS/User] Fatal user fault contained.\n");
        Diagnostics::Write("[zOS/User] Process ID: ");
        Diagnostics::WriteDecimal(process->Id());
        Diagnostics::Write(", thread ID: ");
        Diagnostics::WriteDecimal(thread->Id());
        Diagnostics::Write(", fault: ");
        Diagnostics::Write(fault_name);
        Diagnostics::Write("\n");

        processor->LocalScheduler->TerminateCurrent();
        __builtin_unreachable();
    }
}
