#pragma once

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::Architecture::AMD64 {
    inline constexpr Uint16 KernelCodeSelector{ 0x08 };
    inline constexpr Uint16 KernelDataSelector{ 0x10 };
    inline constexpr Uint16 TaskStateSelector{ 0x18 };
    inline constexpr Uint16 UserDataSelector{ 0x2B };
    inline constexpr Uint16 UserCodeSelector{ 0x33 };

    inline constexpr Uint64 InterruptDescriptorCount{ 256 };

    enum class DescriptorTableInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidTrampoline,
        LoadFailed,
    };

    class DescriptorTables final {
    public:
        constexpr DescriptorTables() noexcept = default;

        DescriptorTables(const DescriptorTables&) = delete;
        DescriptorTables& operator=(const DescriptorTables&) = delete;

        [[nodiscard]] DescriptorTableInitializationError Initialize(
            Memory::VirtualAddress interrupt_trampoline_base,
            Uint64 interrupt_stub_size
        ) noexcept;

        [[nodiscard]] bool SetKernelPrivilegeStack(Memory::VirtualAddress stack_top) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Memory::VirtualAddress KernelPrivilegeStack() const noexcept {
            return Memory::VirtualAddress(m_Tss.Rsp0);
        }

        [[nodiscard]] static const char* Describe(DescriptorTableInitializationError error) noexcept;

    private:
        struct IdtEntry final {
            Uint16 OffsetLow{};
            Uint16 Selector{};
            Uint8 Ist{};
            Uint8 Attributes{};
            Uint16 OffsetMiddle{};
            Uint32 OffsetHigh{};
            Uint32 Reserved{};
        } __attribute__((packed));

        static_assert(sizeof(IdtEntry) == 16);

        struct DescriptorTablePointer final {
            Uint16 Limit{};
            Uint64 Base{};
        } __attribute__((packed));

        static_assert(sizeof(DescriptorTablePointer) == 10);

        struct TaskStateSegment final {
            Uint32 Reserved0{};

            Uint64 Rsp0{};
            Uint64 Rsp1{};
            Uint64 Rsp2{};

            Uint64 Reserved1{};

            Uint64 Ist1{};
            Uint64 Ist2{};
            Uint64 Ist3{};
            Uint64 Ist4{};
            Uint64 Ist5{};
            Uint64 Ist6{};
            Uint64 Ist7{};

            Uint64 Reserved2{};
            Uint16 Reserved3{};
            Uint16 IoMapBase{};
        } __attribute__((packed));

        static_assert(sizeof(TaskStateSegment) == 104);

        struct TssDescriptor final {
            Uint16 LimitLow{};
            Uint16 BaseLow{};
            Uint8 BaseMiddle{};
            Uint8 Access{};
            Uint8 LimitHighFlags{};
            Uint8 BaseHigh{};
            Uint32 BaseUpper{};
            Uint32 Reserved{};
        } __attribute__((packed));

        static_assert(sizeof(TssDescriptor) == 16);

        struct GlobalDescriptorTable final {
            Uint64 Null{};
            Uint64 KernelCode{};
            Uint64 KernelData{};
            TssDescriptor Tss{};
            Uint64 UserData{};
            Uint64 UserCode{};
        } __attribute__((packed));

        static_assert(__builtin_offsetof(GlobalDescriptorTable, Tss) == TaskStateSelector);
        static_assert(__builtin_offsetof(GlobalDescriptorTable, UserData) == (UserDataSelector & ~Uint16{ 3 }));
        static_assert(__builtin_offsetof(GlobalDescriptorTable, UserCode) == (UserCodeSelector & ~Uint16{ 3 }));

        void InitializeGdt() noexcept;
        void InitializeIdt(Memory::VirtualAddress trampoline_base, Uint64 stub_size) noexcept;
        void SetIdtGate(Uint8 vector, Memory::VirtualAddress handler, Uint8 ist) noexcept;

        [[nodiscard]] bool Validate() const noexcept;

        alignas(16)
        IdtEntry m_Idt[InterruptDescriptorCount]{};

        alignas(16)
        GlobalDescriptorTable m_Gdt{};

        alignas(16)
        TaskStateSegment m_Tss{};

        /*
         * Temporary early-kernel #DF stack.
         *
         * This should later become a VMM-owned stack with guard pages.
         */
        alignas(16)
        Uint8 m_DoubleFaultStack[16 * 1024]{};

        bool m_Initialized{};
    };

    [[nodiscard]] bool SetCurrentKernelPrivilegeStack(Memory::VirtualAddress stack_top) noexcept;
    [[nodiscard]] Memory::VirtualAddress CurrentKernelPrivilegeStack() noexcept;
}
