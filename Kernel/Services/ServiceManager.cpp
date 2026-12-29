#include <Kernel/Services/ServiceManager.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Security/CapabilityAccess.hpp>
#include <Kernel/Memory/UserCopy.hpp>

namespace Zos::Kernel::Services {
    namespace {
        inline constexpr Memory::VirtualAddress ServiceStackBase{ 0x0000000070001000ULL };

        inline constexpr Uint64 ServiceStackPages{ 4 };
        inline constexpr Uint64 KernelStackPages{ 8 };
    }

    bool ServiceManager::DefinitionValid(const ServiceDefinition& definition) noexcept {
        return definition.Id != ABI::InvalidServiceId && definition.Name != nullptr && definition.Name[0] != '\0' &&
            definition.Executable.IsValid() && definition.ProcessId != 0 && definition.ThreadId != 0 &&
            (definition.Startup == ServiceStartupPolicy::Manual || definition.Startup == ServiceStartupPolicy::Automatic) &&
            definition.ClientPolicy.Validate(ServiceConnect);
    }

    ServiceManagerError ServiceManager::Initialize() noexcept {
        if (m_Initialized) return ServiceManagerError::AlreadyInitialized;

        m_RegisteredCount = 0;
        m_Initialized = true;

        return ServiceManagerError::Success;
    }

    ServiceRecord* ServiceManager::EmptyRecord() noexcept {
        for (Uint64 i = 0; i < Capacity; i++)
            if (m_Records[i].m_State == ServiceState::Empty)
                return &m_Records[i];
        return nullptr;
    }

    ServiceManagerError ServiceManager::Register(const Processes::Process& authority, const ServiceDefinition& definition) noexcept {
        if (!Security::CapabilityAccess::CanManageServices(authority)) return ServiceManagerError::AccessDenied;
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        if (!DefinitionValid(definition)) return ServiceManagerError::InvalidDefinition;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        for (Uint64 i = 0; i < Capacity; i++) {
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
        if (record->m_SupervisorPort.Initialize() != IPC::PortError::Success ||
            record->m_RequestPort.Initialize() != IPC::PortError::Success ||
            record->m_ReplyPort.Initialize() != IPC::PortError::Success) {
            // No ports are published yet; unwind every initialized owner.
            IPC::Port* ports[]{ &record->m_SupervisorPort, &record->m_RequestPort, &record->m_ReplyPort };
            for (auto* port : ports) {
                if (port->HasOwner() && !port->ReleaseOwner())
                    Diagnostics::Fatal("Service", "could not unwind unpublished endpoint");
            }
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
        for (Uint64 i = 0; i < Capacity; ++i)
            if (m_Records[i].m_State != ServiceState::Empty && m_Records[i].m_Definition.Id == id)
                return &m_Records[i];
        return nullptr;
    }

    const ServiceRecord* ServiceManager::Find(ABI::ServiceId id) const noexcept {
        if (id == ABI::InvalidServiceId) return nullptr;
        for (Uint64 i = 0; i < Capacity; ++i)
            if (m_Records[i].m_State != ServiceState::Empty && m_Records[i].m_Definition.Id == id)
                return &m_Records[i];
        return nullptr;
    }

    void ServiceManager::CloseEndpoints(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        IPC::Port* ports[]{ &record.m_SupervisorPort, &record.m_RequestPort, &record.m_ReplyPort };
        for (auto* port : ports) {
            if (!port->IsInitialized()) continue;
            if (port->Close(scheduler) != IPC::PortError::Success)
                Diagnostics::Fatal("Service", "endpoint closure failed");
            if (port->HasOwner() && !port->ReleaseOwner())
                Diagnostics::Fatal("Service", "endpoint owner release failed");
        }
    }

    void ServiceManager::RecordStartupFailure(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        record.m_Failure = {
            .Valid = true,
            .Kind = ServiceFailureKind::Startup,
        };
        record.m_State = ServiceState::Failed;
        CloseEndpoints(record, scheduler);
    }

    ServiceManagerError ServiceManager::Start(const Processes::Process& authority, ABI::ServiceId id, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
        Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept {
        if (!Security::CapabilityAccess::CanManageServices(authority)) return ServiceManagerError::AccessDenied;
        if (!m_Initialized) return ServiceManagerError::NotInitialized;

        ServiceRecord* record = Find(id);
        if (record == nullptr)
            return ServiceManagerError::ServiceNotFound;

        {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            if (!scheduler.IsLocal() || record->m_State != ServiceState::Registered)
                return ServiceManagerError::InvalidState;
            // Until Start publishes a runnable thread, Poll must not interpret
            // the uninitialized process's Terminated default as a real exit.
            record->m_State = ServiceState::Preparing;
        }

        const Executables::UserExecutableLoadOptions options{
            .StackBase = ServiceStackBase,
            .StackPageCount = ServiceStackPages,
        };

        const Processes::UserProcessLaunchError prepare_error = record->m_Instance.Prepare(record->m_Definition.ProcessId, record->m_Definition.ThreadId, record->m_Definition.Executable,
            options, KernelStackPages, physical_memory, heap, kernel_addresses, kernel_page_map, record->Id(), &authority);

        if (prepare_error != Processes::UserProcessLaunchError::Success) {
            RecordStartupFailure(*record, scheduler);
            return ServiceManagerError::ProcessLaunchFailed;
        }

        Processes::Process& process = record->m_Instance.ProcessObject();

        Objects::Handle supervisor_handle{};
        Objects::Handle request_handle{};
        Objects::Handle reply_handle{};

        if (Security::CapabilityAccess::ProvisionInitial(authority, process, record->m_SupervisorPort, IPC::PortSend, supervisor_handle) != Objects::HandleError::Success ||
            Security::CapabilityAccess::ProvisionInitial(authority, process, record->m_RequestPort, IPC::PortReceive, request_handle) != Objects::HandleError::Success ||
            Security::CapabilityAccess::ProvisionInitial(authority, process, record->m_ReplyPort, IPC::PortSend, reply_handle) != Objects::HandleError::Success) {
            if (record->m_Instance.IsPrepared() && !record->m_Instance.Reclaim())
                Diagnostics::Fatal("Service", "startup rollback failed");
            RecordStartupFailure(*record, scheduler);
            return ServiceManagerError::HandleGrantFailed;
        }

        const ABI::ServiceBootstrap bootstrap{
            .Service = record->m_Definition.Id,
            .SupervisorPort = supervisor_handle.Value(),
            .RequestPort = request_handle.Value(),
            .ReplyPort = reply_handle.Value(),
            .StartupData = record->m_Definition.StartupData,
        };

        const Memory::UserCopyError copy_error = Memory::CopyToUser(process, Memory::VirtualAddress(ABI::ServiceBootstrapAddress), &bootstrap, sizeof(bootstrap));
        if (copy_error != Memory::UserCopyError::Success) {
            if (record->m_Instance.IsPrepared() && !record->m_Instance.Reclaim())
                Diagnostics::Fatal("Service", "startup rollback failed");
            RecordStartupFailure(*record, scheduler);
            return ServiceManagerError::BootstrapWriteFailed;
        }

        const Processes::UserProcessLaunchError start_error = record->m_Instance.Start(scheduler);
        if (start_error != Processes::UserProcessLaunchError::Success) {
            if (record->m_Instance.IsPrepared() && !record->m_Instance.Reclaim())
                Diagnostics::Fatal("Service", "startup rollback failed");
            RecordStartupFailure(*record, scheduler);
            return ServiceManagerError::ProcessLaunchFailed;
        }

        {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            record->m_State = ServiceState::Starting;
        }
        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::StartAutomatic(const Processes::Process& authority, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
        Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept {
        if (!Security::CapabilityAccess::CanManageServices(authority)) return ServiceManagerError::AccessDenied;
        if (!m_Initialized) return ServiceManagerError::NotInitialized;

        for (Uint64 i = 0; i < Capacity; i++) {
            ServiceRecord& record = m_Records[i];
            if (record.m_State != ServiceState::Registered ||
                record.m_Definition.Startup != ServiceStartupPolicy::Automatic) continue;

            const ServiceManagerError error = Start(authority, record.m_Definition.Id, physical_memory, heap, kernel_addresses, kernel_page_map, scheduler);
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
            message.SenderProcessId != record->m_Instance.ProcessObject().Id() ||
            message.SenderInstanceId != record->m_Instance.ProcessObject().SecurityToken().InstanceId() ||
            message.SenderPrincipalKind != Security::PrincipalKind::Service || message.SenderPrincipalId != record->Id())
            return ServiceManagerError::InvalidSupervisorMessage;

        record->m_ReadyObserved = true;
        record->m_State = ServiceState::Running;

        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::RequestShutdown(const Processes::Process& authority,
        ABI::ServiceId id, Scheduling::Scheduler& scheduler) noexcept {
        if (!Security::CapabilityAccess::CanManageServices(authority)) return ServiceManagerError::AccessDenied;
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        auto* record = Find(id);
        if (record == nullptr) return ServiceManagerError::ServiceNotFound;
        if (!scheduler.IsLocal()) return ServiceManagerError::InvalidState;
        if (record->m_State == ServiceState::Stopping || record->m_State == ServiceState::Stopped)
            return ServiceManagerError::Success;
        if (record->m_State == ServiceState::Registered) {
            record->m_State = ServiceState::Stopped;
        } else if (record->m_State == ServiceState::Running &&
            record->m_Instance.ProcessObject().State() == Processes::ProcessState::Active) {
            record->m_State = ServiceState::Stopping;
        } else return ServiceManagerError::InvalidState;
        CloseEndpoints(*record, scheduler);
        return ServiceManagerError::Success;
    }

    void ServiceManager::RecordProcessFailure(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept {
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
        CloseEndpoints(record, scheduler);
    }

    void ServiceManager::ReclaimTerminated() noexcept {
        for (auto& record : m_Records) {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            if ((record.m_State == ServiceState::Failed || record.m_State == ServiceState::Stopped) && record.m_Instance.IsLaunched() &&
                record.m_Instance.ProcessObject().State() == Processes::ProcessState::Terminated &&
                !record.m_Instance.Reclaim())
                Diagnostics::Fatal("Service", "failed service reclamation failed");
        }
    }

    ServiceManagerError ServiceManager::Poll(Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        if (!scheduler.IsLocal()) return ServiceManagerError::InvalidState;
        // Each service has its own bounded control queue. Drain its messages
        // and observe termination together, without BSP preemption between them.
        for (Uint64 slot = 0; slot < Capacity; ++slot) {
            Architecture::AMD64::ScopedInterruptDisable guard{};
            ServiceRecord& source = m_Records[slot];
            if (source.m_State == ServiceState::Stopping) {
                const auto& process = source.m_Instance.ProcessObject();
                if (process.State() == Processes::ProcessState::Terminated) {
                    if (process.ExitRecord().Valid && process.ExitRecord().Status == 0 && !process.FaultRecord().Valid)
                        source.m_State = ServiceState::Stopped;
                    else RecordProcessFailure(source, scheduler);
                }
                continue;
            }
            if (source.m_State != ServiceState::Starting && source.m_State != ServiceState::Running) continue;
            for (Uint64 work = 0; work < IPC::Port::Capacity; ++work) {
                ABI::IpcMessage message{};
                const IPC::PortError receive_error = source.m_SupervisorPort.TryReceive(message);
                if (receive_error == IPC::PortError::QueueEmpty) break;
                if (receive_error != IPC::PortError::Success) return ServiceManagerError::SupervisorQueueFailure;
                // Port provenance and stamped identity must agree, even if a
                // compromised service names a peer in its payload.
                if (message.Data[0] != source.Id()) continue;
                const auto error = ProcessSupervisorMessage(message);
                if (error != ServiceManagerError::Success && error != ServiceManagerError::InvalidSupervisorMessage) return error;
            }

            if ((source.m_State == ServiceState::Starting || source.m_State == ServiceState::Running) &&
                source.m_Instance.ProcessObject().State() == Processes::ProcessState::Terminated)
                RecordProcessFailure(source, scheduler);
        }

        return ServiceManagerError::Success;
    }

    ServiceManagerError ServiceManager::GrantClientAccess(const Processes::Process& authority, ABI::ServiceId id, Processes::Process& client, Objects::Handle& request, Objects::Handle& reply) noexcept {
        if (!Security::CapabilityAccess::CanManageServices(authority)) return ServiceManagerError::AccessDenied;
        if (!m_Initialized) return ServiceManagerError::NotInitialized;
        if (request.IsValid() || reply.IsValid())
            return ServiceManagerError::OutputBusy;

        ServiceRecord* record = Find(id);
        if (record == nullptr)
            return ServiceManagerError::ServiceNotFound;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (record->m_State != ServiceState::Running || !client.IsInitialized() ||
            client.State() != Processes::ProcessState::Active ||
            record->m_Instance.ProcessObject().State() != Processes::ProcessState::Active)
            return ServiceManagerError::InvalidState;
        if (Security::AccessCheck(client.SecurityToken(), record->m_Definition.ClientPolicy, ServiceConnect, ServiceConnect) != Security::AccessDecision::Granted ||
            !client.InitialCapabilitiesOpen()) return ServiceManagerError::AccessDenied;
        if (record->m_ClientInstanceId != 0) return ServiceManagerError::ClientAlreadyBound;

        if (Security::CapabilityAccess::ProvisionInitial(authority, client, record->m_RequestPort, IPC::PortSend, request) != Objects::HandleError::Success)
            return ServiceManagerError::HandleGrantFailed;

        if (Security::CapabilityAccess::ProvisionInitial(authority, client, record->m_ReplyPort, IPC::PortReceive, reply) != Objects::HandleError::Success) {
            (void)client.Handles().Close(request);
            request = {};
            return ServiceManagerError::HandleGrantFailed;
        }

        // Permanent binding: exit/close does not reassign queued replies.
        record->m_ClientInstanceId = client.SecurityToken().InstanceId();
        return ServiceManagerError::Success;
    }

    Uint64 ServiceManager::PendingSupervisorMessages() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Uint64 count{};
        for (const auto& record : m_Records)
            if (record.m_State != ServiceState::Empty) count += record.m_SupervisorPort.MessageCount();
        return count;
    }

    bool ServiceManager::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || m_RegisteredCount > Capacity)
            return false;

        Uint64 count{};
        for (Uint64 i = 0; i < Capacity; ++i) {
            const ServiceRecord& record = m_Records[i];
            if (record.m_State == ServiceState::Empty)
                continue;

            ++count;
            if (!DefinitionValid(record.m_Definition)) return false;
            const bool endpoints_retired = record.m_State == ServiceState::Failed ||
                record.m_State == ServiceState::Stopping || record.m_State == ServiceState::Stopped;
            const IPC::Port* ports[]{ &record.m_SupervisorPort, &record.m_RequestPort, &record.m_ReplyPort };
            for (const auto* port : ports) {
                if (!endpoints_retired) {
                    if (!port->Validate() || port->IsClosed() || !port->HasOwner()) return false;
                } else if (port->IsInitialized()) {
                    if (!port->Validate() || !port->IsClosed() || port->HasOwner()) return false;
                } else if (port->LifecycleState() != Objects::ObjectState::Destroyed &&
                    !(record.m_State == ServiceState::Failed && record.m_Failure.Kind == ServiceFailureKind::Startup &&
                      port->LifecycleState() == Objects::ObjectState::Uninitialized)) return false;
            }

            if (record.m_State == ServiceState::Running &&
                (!record.m_ReadyObserved || !record.m_Instance.IsLaunched() ||
                 record.m_Instance.ProcessObject().State() != Processes::ProcessState::Active))
                return false;

            if ((record.m_State == ServiceState::Failed) != record.m_Failure.Valid)
                return false;
            if (record.m_State == ServiceState::Stopping && !record.m_Instance.IsLaunched())
                return false;
            if (record.m_State == ServiceState::Stopped && record.m_Instance.IsLaunched() &&
                record.m_Instance.ProcessObject().State() != Processes::ProcessState::Terminated)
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
        case ServiceManagerError::AccessDenied: return "service operation is not authorized";
        case ServiceManagerError::ClientAlreadyBound: return "service instance already has its exclusive client";
        default: return "unknown service manager error";
        }
    }
}
