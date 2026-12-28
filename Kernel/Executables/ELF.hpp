#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Executables::ELF {
    using ::Zos::Kernel::Uint8;
    using ::Zos::Kernel::Uint16;
    using ::Zos::Kernel::Uint32;
    using ::Zos::Kernel::Uint64;

    inline constexpr Uint8 Magic0{ 0x7F };
    inline constexpr Uint8 Magic1{ 'E' };
    inline constexpr Uint8 Magic2{ 'L' };
    inline constexpr Uint8 Magic3{ 'F' };

    inline constexpr Uint8 Class64{ 2 };
    inline constexpr Uint8 LittleEndian{ 1 };
    inline constexpr Uint8 CurrentVersion{ 1 };

    enum class FileType : Uint16 {
        Executable = 2,
        Dynamic = 3,
    };

    enum class Machine : Uint16 {
        AMD64 = 62,
    };

    enum class ProgramType : Uint32 {
        Null = 0,
        Load = 1,
        Dynamic = 2,
        Interpreter = 3,
        Note = 4,
        ProgramHeader = 6,
        Tls = 7,
        GnuEhFrame = 0x6474E550,
        GnuStack = 0x6474E551,
        GnuRelro = 0x6474E552,
    };

    enum ProgramFlag : Uint32 {
        Execute = 1u << 0,
        Write = 1u << 1,
        Read = 1u << 2,
    };

    struct Header final {
        Uint8 Identification[16]{};
        FileType Type{};
        Machine MachineValue{};
        Uint32 Version{};
        Uint64 Entry{};
        Uint64 ProgramHeaderOffset{};
        Uint64 SectionHeaderOffset{};
        Uint32 Flags{};
        Uint16 HeaderSize{};
        Uint16 ProgramHeaderEntrySize{};
        Uint16 ProgramHeaderCount{};
        Uint16 SectionHeaderEntrySize{};
        Uint16 SectionHeaderCount{};
        Uint16 SectionNameIndex{};
    } __attribute__((packed));

    static_assert(sizeof(Header) == 64);

    struct ProgramHeader final {
        ProgramType Type{};
        Uint32 Flags{};
        Uint64 Offset{};
        Uint64 VirtualAddress{};
        Uint64 PhysicalAddress{};
        Uint64 FileSize{};
        Uint64 MemorySize{};
        Uint64 Alignment{};
    } __attribute__((packed));

    static_assert(sizeof(ProgramHeader) == 56);

    enum class DynamicTag : Uint64 {
        Null = 0,
        Needed = 1,
        Hash = 4,
        StringTable = 5,
        SymbolTable = 6,
        Rela = 7,
        RelaSize = 8,
        RelaEntrySize = 9,
        StringTableSize = 10,
        SymbolEntrySize = 11,
        Init = 12,
        Fini = 13,
        Soname = 14,
        Symbolic = 16,
        Rel = 17,
        RelSize = 18,
        RelEntrySize = 19,
        TextRel = 22,
        PltRelocationSize = 2,
        PltGot = 3,
        PltRelocationType = 20,
        JumpRelocations = 23,
        BindNow = 24,
        InitArray = 25,
        FiniArray = 26,
        InitArraySize = 27,
        FiniArraySize = 28,
        Flags = 30,
        GnuHash = 0x6FFFFEF5,
        RelaCount = 0x6FFFFFF9,
        Flags1 = 0x6FFFFFFB,
    };

    struct DynamicEntry final {
        DynamicTag Tag{};
        Uint64 Value{};
    } __attribute__((packed));

    static_assert(sizeof(DynamicEntry) == 16);

    struct Symbol final {
        Uint32 Name{};
        Uint8 Information{};
        Uint8 Other{};
        Uint16 SectionIndex{};
        Uint64 Value{};
        Uint64 Size{};
    } __attribute__((packed));

    static_assert(sizeof(Symbol) == 24);

    struct Rela final {
        Uint64 Offset{};
        Uint64 Information{};
        long long Addend{};
    } __attribute__((packed));

    static_assert(sizeof(Rela) == 24);

    enum class SymbolBinding : Uint8 {
        Local = 0,
        Global = 1,
        Weak = 2,
    };

    enum class SymbolType : Uint8 {
        None = 0,
        Object = 1,
        Function = 2,
    };

    enum class Amd64Relocation : Uint32 {
        None = 0,
        Absolute64 = 1,
        GlobDat = 6,
        JumpSlot = 7,
        Relative = 8,
    };

    inline constexpr Uint16 UndefinedSection{ 0 };
    inline constexpr Uint64 DynamicFlagTextRel{ 1ULL << 2 };

    [[nodiscard]] constexpr SymbolBinding Binding(Uint8 information) noexcept {
        return static_cast<SymbolBinding>(information >> 4);
    }

    [[nodiscard]] constexpr SymbolType Type(Uint8 information) noexcept {
        return static_cast<SymbolType>(information & 0x0F);
    }

    [[nodiscard]] constexpr Uint32 RelocationType(Uint64 information) noexcept {
        return static_cast<Uint32>(information);
    }

    [[nodiscard]] constexpr Uint32 RelocationSymbol(Uint64 information) noexcept {
        return static_cast<Uint32>(information >> 32);
    }
}
