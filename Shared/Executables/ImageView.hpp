#pragma once

#include <Shared/Executables/ELF.hpp>

namespace Zos::ExecutableFormat {
    enum class ImageError {
        Success, TooSmall, Magic, Class, Endianness, Version, Type, Machine,
        Header, ProgramTable, ProgramLimit,
    };

    [[nodiscard]] constexpr bool ContainsRange(Uint64 offset, Uint64 size, Uint64 total) noexcept {
        return offset <= total && size <= total - offset;
    }

    // Only structural admission belongs here. Address spaces, permissions,
    // dynamic tags and relocations remain the responsibility of each loader.
    struct ImageView final {
        const Header* FileHeader{};
        const ProgramHeader* Programs{};

        [[nodiscard]] ImageError Initialize(const void* data, Uint64 size, FileType type, Uint64 maximum_programs) noexcept {
            FileHeader = nullptr;
            Programs = nullptr;
            if (data == nullptr || size < sizeof(Header)) return ImageError::TooSmall;
            const auto* header = static_cast<const Header*>(data);
            const auto* id = header->Identification;
            if (id[0] != Magic0 || id[1] != Magic1 || id[2] != Magic2 || id[3] != Magic3) return ImageError::Magic;
            if (id[4] != Class64) return ImageError::Class;
            if (id[5] != LittleEndian) return ImageError::Endianness;
            if (id[6] != CurrentVersion || header->Version != CurrentVersion) return ImageError::Version;
            if (header->Type != type) return ImageError::Type;
            if (header->MachineValue != Machine::AMD64) return ImageError::Machine;
            if (header->HeaderSize != sizeof(Header) || header->ProgramHeaderEntrySize != sizeof(ProgramHeader))
                return ImageError::Header;
            if (header->ProgramHeaderCount == 0 || header->ProgramHeaderOffset < sizeof(Header) ||
                header->ProgramHeaderOffset > size) return ImageError::ProgramTable;
            if (header->ProgramHeaderCount > maximum_programs) return ImageError::ProgramLimit;
            if (header->ProgramHeaderCount > (size - header->ProgramHeaderOffset) / sizeof(ProgramHeader))
                return ImageError::ProgramTable;
            FileHeader = header;
            Programs = reinterpret_cast<const ProgramHeader*>(static_cast<const Uint8*>(data) + header->ProgramHeaderOffset);
            return ImageError::Success;
        }
    };

    [[nodiscard]] constexpr bool ValidLoadRange(const ProgramHeader& program, Uint64 file_size) noexcept {
        return program.FileSize <= program.MemorySize &&
            ContainsRange(program.Offset, program.FileSize, file_size) &&
            program.MemorySize <= ~Uint64{0} - program.VirtualAddress &&
            (program.Alignment <= 1 ||
                ((program.Alignment & (program.Alignment - 1)) == 0 &&
                 program.VirtualAddress % program.Alignment == program.Offset % program.Alignment));
    }

    [[nodiscard]] constexpr bool ValidLoadPermissions(const ProgramHeader& program) noexcept {
        return (program.Flags & Read) != 0 &&
            (program.Flags & ~(Read | Write | Execute)) == 0 &&
            (program.Flags & (Write | Execute)) != (Write | Execute);
    }
}
