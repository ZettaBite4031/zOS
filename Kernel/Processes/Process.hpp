#pragma once

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/PhysicalMemory.hpp>
#include <Kernel/Memory/UserMappings.hpp>
#include <Kernel/Modules/ModuleManager.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/UserFault.hpp>
#include <Kernel/Security/Token.hpp>

namespace Zos::Kernel::Scheduling {
    class Thread;
    class Scheduler;
}

namespace Zos::Kernel::Processes {
    using ProcessId = Uint64;

    inline constexpr Objects::AccessMask ProcessQuery{ 1ULL << 0 };

    enum class ProcessState : Uint32 {
        Active,
        Terminating,
        Terminated,
    };

    enum class ProcessInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        AddressSpaceInitializationFailed,
        KernelMappingInstallFailed,
        ObjectInitializationFailed,
        HandleTableInitializationFailed,
        UserMappingInitializationFailed,
        ModuleManagerInitializationFailed,
    };

    struct ProcessFaultRecord final {
        bool Valid{};
        Uint64 ThreadId{};
        UserFault Fault{};
    };

    struct ProcessExitRecord final {
        bool Valid{};
        Uint64 ThreadId{};
        Uint32 Status{};
    };

    class Process final : public Objects::Object {
    public:
        inline static constexpr Objects::ObjectType ObjectKind{
            Objects::ObjectType::Process
        };

        constexpr Process() noexcept = default;

        Process(const Process&) = delete;
        Process& operator=(const Process&) = delete;

        /*
         * PID 0 borrows the already-active kernel page map.
         */
        [[nodiscard]] ProcessInitializationError InitializeKernel(ProcessId id, Architecture::AMD64::PageMap& kernel_page_map) noexcept;

        /*
         * Creates an independently rooted process address space.
         *
         * Permanent upper-half kernel branches are shared with the kernel
         * page map while required lower-half kernel mappings are reproduced
         * privately. User mappings therefore remain process-private.
         */
        [[nodiscard]] ProcessInitializationError InitializeIsolated(ProcessId id, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap,
            const Architecture::AMD64::PageMap& kernel_page_map, ABI::SecurityValue service_id = 0, const Process* authority = nullptr) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] ProcessId Id() const noexcept { return m_Id; }
        [[nodiscard]] ProcessState State() const noexcept { return m_State; }
        [[nodiscard]] Uint64 ThreadCount() const noexcept { return m_ThreadCount; }
        [[nodiscard]] const Security::Token& SecurityToken() const noexcept { return m_SecurityToken; }
        [[nodiscard]] bool InitialCapabilitiesOpen() const noexcept { return m_InitialCapabilitiesOpen; }

        [[nodiscard]] Architecture::AMD64::PageMap* AddressSpace() noexcept { return m_PageMap; }
        [[nodiscard]] const Architecture::AMD64::PageMap* AddressSpace() const noexcept { return m_PageMap; }

        [[nodiscard]] bool OwnsAddressSpace() const noexcept { return m_OwnsPageMap; }

        [[nodiscard]] Objects::HandleTable& Handles() noexcept { return m_Handles; }
        [[nodiscard]] const Objects::HandleTable& Handles() const noexcept { return m_Handles; }

        [[nodiscard]] Memory::UserMappings& Mappings() noexcept { return m_Mappings; }
        [[nodiscard]] const Memory::UserMappings& Mappings() const noexcept { return m_Mappings; }

        [[nodiscard]] const ProcessFaultRecord& FaultRecord() const noexcept { return m_FaultRecord; }
        [[nodiscard]] const ProcessExitRecord& ExitRecord() const noexcept { return m_ExitRecord; }

        [[nodiscard]] Modules::ModuleManager& Modules() noexcept { return m_Modules; }
        [[nodiscard]] const Modules::ModuleManager& Modules() const noexcept { return m_Modules; }

        [[nodiscard]] bool BeginUserFaultTermination(Uint64 thread_id, const UserFault& fault) noexcept;
        [[nodiscard]] bool BeginNormalExit(Uint64 thread_id, Uint32 status) noexcept;

        // The instance owner discards unpublished processes or reaps stopped
        // ones only after the executable owner has withdrawn its mappings.
        [[nodiscard]] bool DiscardUnstarted() noexcept;
        [[nodiscard]] bool ReclaimAddressSpace() noexcept;

        [[nodiscard]] bool OwnsThread(const Scheduling::Thread& thread) const noexcept;

        [[nodiscard]] static const char* StateName(ProcessState state) noexcept;
        [[nodiscard]] static const char* Describe(ProcessInitializationError error) noexcept;

    private:
        friend class ::Zos::Kernel::Scheduling::Thread;
        friend class ::Zos::Kernel::Scheduling::Scheduler;

        [[nodiscard]] bool SealInitialCapabilities() noexcept;

        void NotifyThreadTerminated(Scheduling::Thread& thread) noexcept;
        void AttachThread(Scheduling::Thread& thread) noexcept;
        void DetachThread(Scheduling::Thread& thread) noexcept;
        void CloseMappingsForTermination() noexcept;
        void CloseHandlesForTermination() noexcept;
        void Print() const noexcept;

        ProcessId m_Id{};
        Security::Token m_SecurityToken{};
        bool m_InitialCapabilitiesOpen{};
        ProcessState m_State{ ProcessState::Terminated };

        Architecture::AMD64::PageMap m_OwnedPageMap{};
        Architecture::AMD64::PageMap* m_PageMap{};

        Objects::HandleTable m_Handles{};
        Memory::UserMappings m_Mappings{};

        Modules::ModuleManager m_Modules{};

        Scheduling::Thread* m_ThreadHead{};
        Scheduling::Thread* m_ThreadTail{};
        Uint64 m_ThreadCount{};
        ProcessFaultRecord m_FaultRecord{};
        ProcessExitRecord m_ExitRecord{};

        bool m_OwnsPageMap{};
        bool m_Initialized{};
    };

    [[noreturn]] void HandleCurrentUserFault(const UserFault& fault) noexcept;
    [[noreturn]] void ExitCurrentUserProcess(Uint64 status) noexcept;
}
