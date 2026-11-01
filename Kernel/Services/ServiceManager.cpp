#include <Kernel/Services/ServiceManager.hpp>

#include <Kernel/Memory/UserCopy.hpp>

namespace Zos::Kernel::Services {
    namespace {
        inline constexpr Memory::VirtualAddress ServiceStackBase{ 0x0000000070001000ULL };

        inline constexpr Memory::Uint64 ServiceStackPages{ 4 };
        inline constexpr Memory::Uint64 KernelStackPages{ 8 };
    }

    bool ServiceManager::DefinitionValid(const ServiceDefinition& definition) noexcept {
        return definition.Id != ABI::InvalidServiceId && definition.Name != nullptr && definition.Name[0] != '\0' &&
            definition.Executable.IsValid() && definition.ProcessId != 0 && definition.ThreadId != 0;
    }

    ServiceManagerError ServiceManager::Initialize() noexcept {
        if (m_Initialized) return ServiceManagerError::AlreadyInitialized;
        if (m_SupervisorPort.Initialize() != IPC::PortError::Success)
            return ServiceManagerError::PortInitializationFailed;

        m_RegisteredCount = 0;
        m_Initialized = true;

        return ServiceManagerError::Success;
    }

    ServiceRecord* ServiceManager::EmptyRecord() noexcept {
        for (Memory::Uint64 i = 0; i < Capacity; i++) 
            if (m_Records[i].m_State == ServiceState::Empty)
                return &m_Records[i];
        return nullptr;
    }

    ServiceManagerError ServiceManager::Register(const ServiceDefinition& definition) noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        if (!DefinitionValid(definition)) return ServiceManagerError::InvalidDefinition;
        for (Memory::Uint64 i = 0; i < Capacity; i++) {
            const ServiceRecord& existing = m_Records[i];
            if (existing.m_State == ServiceState::Empty) continue;
            if (existing.m_Definition.Id == definition.Id ||
                existing.m_Definition.ProcessId == definition.ProcessId ||
                existing.m_Definition.ThreadId == definition.ThreadId)
                return ServiceManagerError::DuplicateService;
        }

        if (m_RegisteredCount >= Capacity)
            return ServiceManagerError::CapacityExceeded;

        ServiceRecord* record = EmptyRecord();
        if (record == nullptr)
            return ServiceManagerError::CapacityExceeded;

        record->m_Definition = definition;
        if (record->m_RequestPort.Initialize() != IPC::PortError::Success ||
            record->m_ReplyPort.Initialize() != IPC::PortError::Success) {
            record->m_State = ServiceState::Failed;

            record->m_Failure = {
                .Valid = true,
                .Kind = ServiceFailureKind::Startup,
            };

            ++m_RegisteredCount;
            return ServiceManagerError::PortInitializationFailed;
        }

        record->m_Failure = {};
        record->m_ReadyObserved = false;
        record->m_State = ServiceState::Registered;

        m_RegisteredCount++;
        return ServiceManagerError::Success;
    }

    ServiceRecord* ServiceManager::Find(ABI::ServiceId id) noexcept {
        if (id == ABI::InvalidServiceId) return nullptr;
        for (Memory::Uint64 i = 0; i < Capacity; ++i) 
            if (m_Records[i].m_State != ServiceState::Empty && m_Records[i].m_Definition.Id == id)
                return &m_Records[i];
        return nullptr;
    }

    const ServiceRecord* ServiceManager::Find(ABI::ServiceId id) const noexcept {
        if (id == ABI::InvalidServiceId) return nullptr;
        for (Memory::Uint64 i = 0; i < Capacity; ++i) 
            if (m_Records[i].m_State != ServiceState::Empty && m_Records[i].m_Definition.Id == id)
                return &m_Records[i];
        return nullptr;
    }

    void ServiceManager::RecordStartupFailure(ServiceRecord& record) noexcept {
        record.m_Failure = {
            .Valid = true,
            .Kind = ServiceFailureKind::Startup,
        };
        record.m_State = ServiceState::Failed;
    }

    ServiceManagerError ServiceManager::Start(ABI::ServiceId id, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
        Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;

        ServiceRecord* record = Find(id);
        if (record == nullptr) 
            return ServiceManagerError::ServiceNotFound;

        if (record->m_State != ServiceState::Registered)
            return ServiceManagerError::InvalidState;

        record->m_State = ServiceState::Starting;

        const Executables::UserExecutableLoadOptions options{
            .StackBase = ServiceStackBase,
            .StackPageCount = ServiceStackPages,
        };

        const Processes::UserProcessLaunchError prepare_error = record->m_Instance.Prepare(record->m_Definition.ProcessId, record->m_Definition.ThreadId, record->m_Definition.Executable, 
            options, KernelStackPages, physical_memory, heap, kernel_addresses, kernel_page_map);
        
        if (prepare_error != Processes::UserProcessLaunchError::Success) {
            RecordStartupFailure(*record);
            return ServiceManagerError::ProcessLaunchFailed;
        }

        Processes::Process& process = record->m_Instance.ProcessObject();
        
        Objects::Handle supervisor_handle{};
        Objects::Handle request_handle{};
        Objects::Handle reply_handle{};

        if (process.Handles().Open(m_SupervisorPort, IPC::PortSend, supervisor_handle) != Objects::HandleError::Success ||
            process.Handles().Open(record->m_RequestPort, IPC::PortReceive, request_handle) != Objects::HandleError::Success ||
            process.Handles().Open(record->m_ReplyPort, IPC::PortSend, reply_handle) != Objects::HandleError::Success) {
            (void)process.Handles().CloseAll();
            RecordStartupFailure(*record);
            return ServiceManagerError::HandleGrantFailed;
        }

        const ABI::ServiceBootstrap bootstrap{
            .Service = record->m_Definition.Id,
            .SupervisorPort = supervisor_handle.Value(),
            .RequestPort = request_handle.Value(),
            .ReplyPort = reply_handle.Value(),
            .Flags = record->m_Definition.BootstrapFlags,
        };

        const Memory::UserCopyError copy_error = Memory::CopyToUser(process, Memory::VirtualAddress(ABI::ServiceBootstrapAddress), &bootstrap, sizeof(bootstrap));
        if (copy_error != Memory::UserCopyError::Success) {
            (void)process.Handles().CloseAll();
            RecordStartupFailure(*record);
            return ServiceManagerError::BootstrapWriteFailed;
        }

        const Processes::UserProcessLaunchError start_error = record->m_Instance.Start(scheduler);
        if (start_error != Processes::UserProcessLaunchError::Success) {
            (void)process.Handles().CloseAll();
            RecordStartupFailure(*record);
            return ServiceManagerError::ProcessLaunchFailed;
        }

        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::StartAutomatic(Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
        Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;

        for (Memory::Uint64 i = 0; i < Capacity; i++) {
            ServiceRecord& record = m_Records[i];
            if (record.m_State != ServiceState::Registered ||
                record.m_Definition.Startup != ServiceStartupPolicy::Automatic) continue;

            const ServiceManagerError error = Start(record.m_Definition.Id, physical_memory, heap, kernel_addresses, kernel_page_map, scheduler);
            if (error != ServiceManagerError::Success) return error;
        }
        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::ProcessSupervisorMessage(const ABI::IpcMessage& message) noexcept {
        if (message.Type != ABI::ServiceReadyMessage)
            return ServiceManagerError::InvalidSupervisorMessage;

        const ABI::ServiceId id = static_cast<ABI::ServiceId>(message.Data[0]);
        ServiceRecord* record = Find(id);
        if (record == nullptr || record->m_State != ServiceState::Starting ||
            !record->m_Instance.ProcessObject().IsInitialized() ||
            message.SenderProcessId != record->m_Instance.ProcessObject().Id())
            return ServiceManagerError::InvalidSupervisorMessage;

        record->m_ReadyObserved = true;
        record->m_State = ServiceState::Running;

        return ServiceManagerError::Success;
    }

    void ServiceManager::RecordProcessFailure(ServiceRecord& record) noexcept {
        const Processes::Process& process = record.m_Instance.ProcessObject();
        if (process.FaultRecord().Valid) {
            const UserFault& fault = process.FaultRecord().Fault;
            record.m_Failure = {
                .Valid = true,
                .Kind = ServiceFailureKind::Faulted,
                .ExitStatus = 0,
                .FaultKind = fault.Kind,
                .FaultAddress = fault.Address,
                .FaultAddressValid = fault.AddressValid,
            };
        } else if (process.ExitRecord().Valid) {
            record.m_Failure = {
                .Valid = true,
                .Kind = ServiceFailureKind::Exited,
                .ExitStatus = process.ExitRecord().Status,
            };
        } else {
            record.m_Failure = {
                .Valid = true,
                .Kind = ServiceFailureKind::Startup,
            };
        }

        record.m_State = ServiceState::Failed;
    }

    ServiceManagerError ServiceManager::Poll() noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        for (;;) {
            ABI::IpcMessage message{};
            const IPC::PortError receive_error = m_SupervisorPort.TryReceive(message);
            if (receive_error == IPC::PortError::QueueEmpty) break;
            if (receive_error != IPC::PortError::Success) 
                return ServiceManagerError::SupervisorQueueFailure;

            const ServiceManagerError message_error = ProcessSupervisorMessage(message);

            /*
             * A malformed control message is a service protocol failure, not
             * permission to crash the kernel. Ignore it here; a service that
             * never sends a valid READY message remains Starting and will be
             * caught by startup timeout or later process-failure supervision.
             */
            if (message_error == ServiceManagerError::InvalidSupervisorMessage) continue;
            if (message_error != ServiceManagerError::Success) return message_error;
        }

        for (Memory::Uint64 i = 0; i < Capacity; i++) {
            ServiceRecord& record = m_Records[i];
            if (record.m_State != ServiceState::Starting && record.m_State != ServiceState::Running) continue;
            if (record.m_Instance.ProcessObject().State() == Processes::ProcessState::Terminated)
                RecordProcessFailure(record);
        }

        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::GrantClientAccess(ABI::ServiceId id, Processes::Process& client, Objects::Handle& request, Objects::Handle& reply) noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        if (request.IsValid() || reply.IsValid())
            return ServiceManagerError::OutputBusy;

        ServiceRecord* record = Find(id);
        if (record == nullptr) 
            return ServiceManagerError::ServiceNotFound;

        if (record->m_State != ServiceState::Running || !client.IsInitialized() ||
            client.State() != Processes::ProcessState::Active)
            return ServiceManagerError::InvalidState;

        if (client.Handles().Open(record->m_RequestPort, IPC::PortSend, request) != Objects::HandleError::Success)
            return ServiceManagerError::HandleGrantFailed;

        if (client.Handles().Open(record->m_ReplyPort, IPC::PortReceive, reply) != Objects::HandleError::Success) {
            (void)client.Handles().Close(request);
            request = {};
            return ServiceManagerError::HandleGrantFailed;
        }

        return ServiceManagerError::Success;
    }

    bool ServiceManager::Validate() const noexcept {
        if (!m_Initialized || !m_SupervisorPort.Validate() || m_RegisteredCount > Capacity)
            return false;

        Memory::Uint64 count{};
        for (Memory::Uint64 i = 0; i < Capacity; ++i) {
            const ServiceRecord& record = m_Records[i];
            if (record.m_State == ServiceState::Empty)
                continue;

            ++count;
            if (!DefinitionValid(record.m_Definition) ||
                !record.m_RequestPort.Validate() ||
                !record.m_ReplyPort.Validate())
                return false;

            if (record.m_State == ServiceState::Running &&
                (!record.m_ReadyObserved || !record.m_Instance.IsLaunched() ||
                 record.m_Instance.ProcessObject().State() != Processes::ProcessState::Active))
                return false;

            if (record.m_State == ServiceState::Failed && !record.m_Failure.Valid)
                return false;
        }

        return count == m_RegisteredCount;
    }

    const char* ServiceManager::Describe(ServiceManagerError error) noexcept {
        switch (error) {
        case ServiceManagerError::Success: return "success";
        case ServiceManagerError::AlreadyInitialized: return "service manager is already initialized";
        case ServiceManagerError::NotInitialized: return "service manager is not initialized";
        case ServiceManagerError::InvalidDefinition: return "service definition is invalid";
        case ServiceManagerError::DuplicateService: return "service, process, or thread identity is already registered";
        case ServiceManagerError::CapacityExceeded: return "service manager capacity was exceeded";
        case ServiceManagerError::PortInitializationFailed: return "failed to initialize service IPC ports";
        case ServiceManagerError::ServiceNotFound: return "service ID is not registered";
        case ServiceManagerError::InvalidState: return "service is in an invalid lifecycle state";
        case ServiceManagerError::ProcessLaunchFailed: return "failed to prepare or start service process";
        case ServiceManagerError::HandleGrantFailed: return "failed to grant service capabilities";
        case ServiceManagerError::BootstrapWriteFailed: return "failed to write service bootstrap data";
        case ServiceManagerError::SupervisorQueueFailure: return "service supervisor port is corrupt";
        case ServiceManagerError::InvalidSupervisorMessage: return "service supervisor received an invalid message";
        case ServiceManagerError::OutputBusy: return "service client handle output is already occupied";
        default: return "unknown service manager error";
        }
    }
}
