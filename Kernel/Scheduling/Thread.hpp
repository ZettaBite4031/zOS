#pragma once

#include <Kernel/Architecture/AMD64/ContextSwitching.hpp>
#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/KernelStack.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/Synchronization/WaitQueue.hpp>

namespace Zos::Kernel::Processes {
    class Process;
}

namespace Zos::Kernel::Synchronization {
    class WaitQueue;
    class Mutex;
}

namespace Zos::Kernel::Scheduling {
    class Scheduler;

    using ThreadId = Uint64;
    using ThreadEntry = void(*)(void* context) noexcept;

    inline constexpr Objects::AccessMask ThreadQuery{ 1ULL << 0 };

    enum class ThreadState : Uint32 {
        Ready,
        Running,
        Blocked,
        Terminated,
    };

    enum class ThreadInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        InvalidEntry,
        StackInitializationFailed,
        ContextInitializationFailed,
        ObjectInitializationFailed,
    };

    enum class ThreadSwitchError : Uint32 {
        Success,
        InvalidThread,
        InterruptsEnabled,
        NotCurrentThread,
        CurrentStateInvalid,
        TargetNotReady,
        WaitStateInvalid,
        ResumeStateMismatch,
        AddressSpaceSwitchFailed,
        ResumeAddressSpaceMismatch,
        KernelPrivilegeStackUpdateFailed,
        ResumeKernelPrivilegeStackMismatch,
    };

    enum class ThreadUserModeError : Uint32 {
        Success,
        NotInitialized,
        AlreadyConfigured,
        InvalidState,
        InvalidProcess,
        InvalidEntryMapping,
        InvalidStackMapping,
    };

    class Thread final : public Objects::Object {
    public:
        inline static constexpr Objects::ObjectType ObjectKind{ Objects::ObjectType::Thread };

        constexpr Thread() noexcept = default;

        Thread(const Thread&) = delete;
        Thread& operator=(const Thread&) = delete;

        [[nodiscard]] ThreadInitializationError InitializeBootstrap(ThreadId id, Processes::Process& owning_process, Memory::KernelStack& current_stack) noexcept;

        [[nodiscard]] ThreadInitializationError InitializeKernel(ThreadId id, Processes::Process& owning_process, ThreadEntry entry, void* entry_context, Memory::PhysicalMemoryManager& physical_memory,
            Memory::VirtualAddressAllocator& virtual_addresses, Architecture::AMD64::PageMap& page_map, Uint64 stack_page_count) noexcept;

        // Only a different running context may reclaim a terminated thread,
        // or discard a prepared thread that has never entered a scheduler.
        [[nodiscard]] bool ReclaimExecution() noexcept;

        [[nodiscard]] ThreadSwitchError SwitchTo(Thread& next) noexcept;

        [[nodiscard]] ThreadUserModeError ConfigureUserMode(Memory::VirtualAddress entry, Memory::VirtualAddress stack_top, Memory::VirtualAddress startup_data = {}) noexcept;

        [[noreturn]] void EnterUserMode() noexcept;

        [[nodiscard]] bool UserModeConfigured() const noexcept { return m_UserModeConfigured; }

        [[nodiscard]] Memory::VirtualAddress UserEntry() const noexcept { return m_UserEntry; }
        [[nodiscard]] Memory::VirtualAddress UserStackTop() const noexcept { return m_UserStackTop; }
        [[nodiscard]] Memory::VirtualAddress UserStartupData() const noexcept { return m_UserStartupData; }

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] ThreadId Id() const noexcept { return m_Id; }
        [[nodiscard]] ThreadState State() const noexcept { return m_State; }

        [[nodiscard]] ThreadEntry Entry() const noexcept { return m_Entry; }
        [[nodiscard]] void* EntryContext() const noexcept { return m_EntryContext; }

        [[nodiscard]] Processes::Process* OwningProcess() noexcept { return m_OwningProcess; }
        [[nodiscard]] const Processes::Process* OwningProcess() const noexcept { return m_OwningProcess; }

        [[nodiscard]] Memory::KernelStack* Stack() noexcept { return m_Stack; }
        [[nodiscard]] const Memory::KernelStack* Stack() const noexcept { return m_Stack; }

        [[nodiscard]] bool OwnsStack() const noexcept { return m_OwnsStack; }
        [[nodiscard]] bool HasContext() const noexcept { return m_ContextReady; }

        [[nodiscard]] static const char* StateName(ThreadState state) noexcept;
        [[nodiscard]] static const char* Describe(ThreadInitializationError error) noexcept;
        [[nodiscard]] static const char* Describe(ThreadSwitchError error) noexcept;
        [[nodiscard]] static const char* Describe(ThreadUserModeError error) noexcept;

    private:
        friend class Scheduler;
        friend class ::Zos::Kernel::Processes::Process;
        friend class ::Zos::Kernel::Synchronization::WaitQueue;
        friend class ::Zos::Kernel::Synchronization::Mutex;

        enum class TransferDisposition : Uint8 {
            Ready,
            Blocked,
            Terminated,
        };

        [[nodiscard]] ThreadSwitchError TransferTo(Thread& next, TransferDisposition disposition) noexcept;

        [[noreturn]] void TerminateAndSwitchTo(Thread& next) noexcept;
        void MarkTerminated() noexcept;
        static void StartContext(void* argument) noexcept;
        void Print() const noexcept;

        ThreadId m_Id{};
        ThreadState m_State{ ThreadState::Ready };

        Processes::Process* m_OwningProcess{};
        Thread* m_ProcessNext{};

        ThreadEntry m_Entry{};
        void* m_EntryContext{};

        Memory::KernelStack m_OwnedStack{};
        Memory::KernelStack* m_Stack{};

        Architecture::AMD64::ThreadContext m_Context{};

        Scheduler* m_Scheduler{};
        Thread* m_ReadyNext{};
        Thread* m_WaitNext{};
        Synchronization::WaitQueue* m_WaitQueue{};
        Synchronization::SynchronizationError m_WaitResult{ Synchronization::SynchronizationError::InvalidState };
        Synchronization::Mutex* m_OwnedMutexHead{};

        Memory::VirtualAddress m_UserEntry{};
        Memory::VirtualAddress m_UserStackTop{};
        Memory::VirtualAddress m_UserStartupData{};

        bool m_OwnsStack{};
        bool m_ContextReady{};
        bool m_ReadyQueued{};
        bool m_Initialized{};
        bool m_UserModeConfigured{};
    };
}
