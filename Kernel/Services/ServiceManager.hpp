#pragma once

#include <ABI/Services.hpp>
#include <Kernel/Security/Policy.hpp>

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Executables/ExecutableImageView.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Memory/KernelHeap.hpp>
#include <Kernel/Memory/PhysicalMemory.hpp>
#include <Kernel/Memory/VirtualAddressAllocator.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/UserFault.hpp>

namespace Zos::Kernel::Services {
    inline constexpr ABI::ServiceId SystemServiceId{ 1 };
    inline constexpr Objects::AccessMask ServiceConnect{ 1ULL << 0 };

    enum class ServiceStartupPolicy : Uint32 {
        Manual,
        Automatic,
    };

    enum class ServiceState : Uint32 {
        Empty,
        Registered,
        Starting,
        Running,
        Failed,
        Stopping,
        Stopped,
        Preparing,
    };

    enum class ServiceFailureKind : Uint32 {
        None,
        Startup,
        Exited,
        Faulted,
    };

    struct ServiceFailureRecord final {
        bool Valid{};
        ServiceFailureKind Kind{ ServiceFailureKind::None };

        Uint32 ExitStatus{};

        UserFaultKind FaultKind{};
        Memory::VirtualAddress FaultAddress{};
        bool FaultAddressValid{};
    };

    struct ServiceDefinition final {
        ABI::ServiceId Id{};
        const char* Name{};

        Executables::ExecutableImageView Executable{};

        Processes::ProcessId ProcessId{};
        Scheduling::ThreadId ThreadId{};

        ServiceStartupPolicy Startup{ ServiceStartupPolicy::Manual };

        Uint64 StartupData{};
        Security::SecurityDescriptor ClientPolicy{};
    };

    enum class ServiceManagerError : Uint32 {
        Success,
        AlreadyInitialized,
        NotInitialized,
        InvalidDefinition,
        DuplicateService,
        CapacityExceeded,
        PortInitializationFailed,
        ServiceNotFound,
        InvalidState,
        ProcessLaunchFailed,
        HandleGrantFailed,
        BootstrapWriteFailed,
        SupervisorQueueFailure,
        InvalidSupervisorMessage,
        OutputBusy,
        AccessDenied,
        ClientAlreadyBound,
    };

    class ServiceManager;

    class ServiceRecord final {
    public:
        constexpr ServiceRecord() noexcept = default;

        ServiceRecord(const ServiceRecord&) = delete;
        ServiceRecord& operator=(const ServiceRecord&) = delete;

        [[nodiscard]] ABI::ServiceId Id() const noexcept { return m_Definition.Id; }
        [[nodiscard]] const char* Name() const noexcept { return m_Definition.Name; }
        [[nodiscard]] ServiceState State() const noexcept { return m_State; }
        [[nodiscard]] ServiceStartupPolicy StartupPolicy() const noexcept { return m_Definition.Startup; }
        [[nodiscard]] Uint64 ClientInstanceId() const noexcept { return m_ClientInstanceId; }
        [[nodiscard]] bool ReadyObserved() const noexcept { return m_ReadyObserved; }
        [[nodiscard]] const ServiceFailureRecord& Failure() const noexcept { return m_Failure; }
        [[nodiscard]] const Processes::Process& ProcessObject() const noexcept { return m_Instance.ProcessObject(); }
        [[nodiscard]] Processes::Process& ProcessObject() noexcept { return m_Instance.ProcessObject(); }
        [[nodiscard]] const Scheduling::Thread& MainThread() const noexcept { return m_Instance.MainThread(); }
        [[nodiscard]] const IPC::Port& ControlPort() const noexcept { return m_SupervisorPort; }
        [[nodiscard]] const IPC::Port& RequestPort() const noexcept { return m_RequestPort; }
        [[nodiscard]] const IPC::Port& ReplyPort() const noexcept { return m_ReplyPort; }

    private:
        friend class ServiceManager;

        ServiceDefinition m_Definition{};
        ServiceState m_State{ ServiceState::Empty };

        Processes::UserProcessInstance m_Instance{};

        IPC::Port m_SupervisorPort{};
        IPC::Port m_RequestPort{};
        IPC::Port m_ReplyPort{};

        Uint64 m_ClientInstanceId{};
        ServiceFailureRecord m_Failure{};
        bool m_ReadyObserved{};
    };

    class ServiceManager final {
    public:
        inline static constexpr Uint64 Capacity{ 8 };

        constexpr ServiceManager() noexcept = default;

        ServiceManager(const ServiceManager&) = delete;
        ServiceManager& operator=(const ServiceManager&) = delete;

        [[nodiscard]] ServiceManagerError Initialize() noexcept;

        [[nodiscard]] ServiceManagerError Register(const Processes::Process& authority, const ServiceDefinition& definition) noexcept;

        [[nodiscard]] ServiceManagerError Start(const Processes::Process& authority, ABI::ServiceId id, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
            Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept;

        [[nodiscard]] ServiceManagerError StartAutomatic(const Processes::Process& authority, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap, Memory::VirtualAddressAllocator& kernel_addresses,
            Architecture::AMD64::PageMap& kernel_page_map, Scheduling::Scheduler& scheduler) noexcept;

        // Cooperative stop: revoke operational endpoints, never kill a suspended stack.
        [[nodiscard]] ServiceManagerError RequestShutdown(const Processes::Process& authority,
            ABI::ServiceId id, Scheduling::Scheduler& scheduler) noexcept;
        [[nodiscard]] ServiceManagerError Poll(Scheduling::Scheduler& scheduler) noexcept;
        // Call once observers have finished inspecting terminal service memory.
        void ReclaimTerminated() noexcept;

        [[nodiscard]] ServiceManagerError GrantClientAccess(const Processes::Process& authority, ABI::ServiceId id, Processes::Process& client, Objects::Handle& request, Objects::Handle& reply) noexcept;

        [[nodiscard]] ServiceRecord* Find(ABI::ServiceId id) noexcept;
        [[nodiscard]] const ServiceRecord* Find(ABI::ServiceId id) const noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 RegisteredCount() const noexcept { return m_RegisteredCount; }
        [[nodiscard]] Uint64 PendingSupervisorMessages() const noexcept;

        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] static const char* Describe(ServiceManagerError error) noexcept;

    private:
        [[nodiscard]] static bool DefinitionValid(const ServiceDefinition& definition) noexcept;

        [[nodiscard]] ServiceRecord* EmptyRecord() noexcept;

        [[nodiscard]] ServiceManagerError ProcessSupervisorMessage(const ABI::IpcMessage& message) noexcept;

        static void CloseEndpoints(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept;
        void RecordStartupFailure(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept;
        void RecordProcessFailure(ServiceRecord& record, Scheduling::Scheduler& scheduler) noexcept;

        ServiceRecord m_Records[Capacity]{};

        Uint64 m_RegisteredCount{};
        bool m_Initialized{};
    };
}
