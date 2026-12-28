#pragma once

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/VirtualAddressAllocator.hpp>
#include <Kernel/UserFault.hpp>

namespace Zos::Kernel::Architecture::AMD64 {
    class LocalApic;
    class DescriptorTables;

    inline constexpr Uint64 InterruptVectorCount{ 256 };

    inline constexpr Uint8 ExceptionVectorFirst{ 0x00 };
    inline constexpr Uint8 ExceptionVectorLast{ 0x1F };

    inline constexpr Uint8 DeviceVectorFirst{ 0x20 };
    inline constexpr Uint8 DeviceVectorLast{ 0xDF };

    inline constexpr Uint8 LocalApicVectorFirst{ 0xE0 };
    inline constexpr Uint8 LocalApicVectorLast{ 0xEF };

    inline constexpr Uint8 LocalApicTimerVector{ LocalApicVectorFirst };

    inline constexpr Uint8 IpiVectorFirst{ 0xF0 };
    inline constexpr Uint8 IpiVectorLast{ 0xFE };

    inline constexpr Uint8 SpuriousInterruptVector{ 0xFF };

    struct InterruptContext final {
        /* Order MUST exactly match InterruptCommonEntry. */
        Uint64 R15;
        Uint64 R14;
        Uint64 R13;
        Uint64 R12;
        Uint64 R11;
        Uint64 R10;
        Uint64 R9;
        Uint64 R8;

        Uint64 Rsi;
        Uint64 Rdi;
        Uint64 Rbp;
        Uint64 Rdx;
        Uint64 Rcx;
        Uint64 Rbx;
        Uint64 Rax;

        /*
         * Normalized by the runtime trampoline.
         * ErrorCode is real for exceptions that supply one and zero otherwise.
         */
        Uint64 Vector;
        Uint64 ErrorCode;

        /* Hardware interrupt frame. */
        Uint64 Rip;
        Uint64 Cs;
        Uint64 Rflags;

        [[nodiscard]] bool FromUserMode() const noexcept { return (Cs & 0x3ULL) == 0x3ULL; }
    };

    static_assert(__builtin_offsetof(InterruptContext, Vector) == 15 * sizeof(Uint64));
    static_assert(__builtin_offsetof(InterruptContext, ErrorCode) == 16 * sizeof(Uint64));
    static_assert(__builtin_offsetof(InterruptContext, Rip) == 17 * sizeof(Uint64));
    static_assert(sizeof(InterruptContext) == 20 * sizeof(Uint64));

    using InterruptHandler = void(*)(InterruptContext& context) noexcept;

    enum class InterruptVectorClass : Uint8 {
        Exception,
        Device,
        LocalApic,
        Ipi,
        Spurious,
    };

    enum class InterruptAcknowledgement : Uint8 {
        None,
        LocalApicEoi,
        LocalApicEoiBeforeHandler,
    };

    enum class InterruptInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        InterruptsEnabled,
        PhysicalAllocationFailed,
        VirtualAllocationFailed,
        MappingFailed,
        TrampolineGenerationFailed,
        ProtectionFailed,
        DescriptorLoadFailed,
    };

    class InterruptManager final {
    public:
        constexpr InterruptManager() noexcept = default;

        InterruptManager(const InterruptManager&) = delete;
        InterruptManager& operator=(const InterruptManager&) = delete;

        [[nodiscard]] InterruptInitializationError Initialize(
            Memory::PhysicalMemoryManager& physical_memory,
            Memory::VirtualAddressAllocator& virtual_addresses,
            PageMap& page_map,
            DescriptorTables& descriptor_tables
        ) noexcept;

        [[nodiscard]] bool BindLocalApic(LocalApic& local_apic) noexcept;
        [[nodiscard]] bool BindUserFaultHandler(UserFaultHandler handler) noexcept;

        [[nodiscard]] bool RegisterFixedHandler(
            Uint8 vector,
            InterruptHandler handler,
            const char* name = nullptr,
            InterruptAcknowledgement acknowledgement = InterruptAcknowledgement::None
        ) noexcept;

        [[nodiscard]] bool AllocateDeviceVector(
            Uint8& vector,
            InterruptHandler handler,
            const char* name = nullptr
        ) noexcept;

        [[nodiscard]] bool ReleaseDeviceVector(Uint8 vector) noexcept;

        void Dispatch(InterruptContext& context) noexcept;

        /*
         * Temporarily installs a handler for #BP, executes INT3, confirms that
         * control returns through IRETQ, and restores the previous handler.
         */
        [[nodiscard]] bool RunBreakpointSelfTest() noexcept;
        [[nodiscard]] bool RunVectorPolicySelfTest() noexcept;

        [[nodiscard]] static InterruptVectorClass VectorClass(Uint8 vector) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Memory::VirtualAddress TrampolineBase() const noexcept { return m_TrampolineVirtual.Base(); }

        [[nodiscard]] const char* HandlerName(Uint8 vector) const noexcept;
        [[nodiscard]] static const char* Describe(InterruptInitializationError error) noexcept;

    private:
        struct HandlerSlot final {
            InterruptHandler Handler{};
            const char* Name{};
            InterruptAcknowledgement Acknowledgement{ InterruptAcknowledgement::None };
            bool Claimed{};
        };

        void InitializeHandlers() noexcept;
        void RegisterBuiltinHandlers() noexcept;

        [[nodiscard]] InterruptInitializationError InitializeTrampolines() noexcept;
        [[nodiscard]] bool BuildRuntimeTrampolines() noexcept;
        [[nodiscard]] bool SealRuntimeTrampolines() noexcept;

        HandlerSlot m_Handlers[InterruptVectorCount]{};

        Memory::PhysicalAllocation m_TrampolineBacking{};
        Memory::VirtualReservation m_TrampolineVirtual{};

        Memory::PhysicalMemoryManager* m_PhysicalMemory{};
        Memory::VirtualAddressAllocator* m_VirtualAddresses{};
        PageMap* m_PageMap{};
        LocalApic* m_LocalApic{};
        UserFaultHandler m_UserFaultHandler{};

        bool m_Initialized{};
    };

    [[noreturn]] void GenericInterruptHandler(InterruptContext& context) noexcept;
}
