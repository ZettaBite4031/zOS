#pragma once

#include <Kernel/Platform/ACPI/Tables.hpp>

namespace Zos::Kernel::Platform::ACPI {
    inline constexpr TableSignature DmarSignature{ 'D', 'M', 'A', 'R' };

    struct DmarInformation final {
        Memory::Uint64 RegisterBase{};
        Memory::Uint32 HostAddressWidth{};
        bool IncludeAll{};
        bool RootRequesters[256]{};

        [[nodiscard]] constexpr bool CoversRoot(Memory::Uint16 requester) const noexcept {
            return requester < 256 && (IncludeAll || RootRequesters[requester]);
        }
    };

    // Initial target: one segment-zero DRHD. Reserved-memory
    // requirements and additional remapping units must not be silently ignored.
    [[nodiscard]] constexpr bool ParseDmar(const Memory::Uint8* bytes, Memory::Uint64 length, DmarInformation& information) noexcept {
        using namespace Memory;
        if (bytes == nullptr || length < 48 || length > 65536 ||
            bytes[0] != 'D' || bytes[1] != 'M' || bytes[2] != 'A' || bytes[3] != 'R') return false;
        const auto read = [bytes](Uint64 offset, Uint32 count) constexpr noexcept {
            Uint64 value{};
            for (Uint32 i = 0; i < count; i++) value |= static_cast<Uint64>(bytes[offset + i]) << (8 * i);
            return value;
        };
        if (read(4, 4) != length || bytes[36] < 31 || bytes[36] > 51) return false;
        Uint8 checksum{};
        for (Uint64 i = 0; i < length; i++) checksum = static_cast<Uint8>(checksum + bytes[i]);
        if (checksum != 0) return false;

        DmarInformation result{};
        result.HostAddressWidth = bytes[36] + 1;
        for (Uint64 offset = 48; offset < length;) {
            if (length - offset < 4) return false;
            const auto type = read(offset, 2);
            const auto size = read(offset + 2, 2);
            if (size < 16 || size > length - offset || type != 0 || result.RegisterBase != 0 ||
                bytes[offset + 4] > 1 || bytes[offset + 5] != 0 || read(offset + 6, 2) != 0) return false;
            result.IncludeAll = bytes[offset + 4] == 1;
            result.RegisterBase = read(offset + 8, 8);
            if (result.RegisterBase == 0 || (result.RegisterBase & 0xFFF) != 0 ||
                result.RegisterBase >= (1ULL << result.HostAddressWidth)) return false;
            for (Uint64 scope = offset + 16; scope < offset + size;) {
                if (offset + size - scope < 6) return false;
                const auto scope_size = bytes[scope + 1];
                if (scope_size < 8 || (scope_size & 1) != 0 || scope_size > offset + size - scope ||
                    (bytes[scope] < 1 || bytes[scope] > 4)) return false;
                for (Uint64 path = scope + 6; path < scope + scope_size; path += 2)
                    if (bytes[path] >= 32 || bytes[path + 1] >= 8) return false;
                if (bytes[scope] == 1 && bytes[scope + 5] == 0 && scope_size == 8)
                    result.RootRequesters[bytes[scope + 6] * 8 + bytes[scope + 7]] = true;
                scope += scope_size;
            }
            offset += size;
        }
        if (result.RegisterBase == 0) return false;
        bool covered = result.IncludeAll;
        for (bool requester : result.RootRequesters) covered |= requester;
        if (!covered) return false;
        information = result;
        return true;
    }
}
