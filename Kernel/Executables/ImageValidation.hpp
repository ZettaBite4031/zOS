#pragma once

#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::Executables {
    using Memory::Uint64;
    using Memory::MaximumValue;

    [[nodiscard]] constexpr bool RangeInside(Uint64 offset, Uint64 size, Uint64 total) noexcept {
        return offset <= total && size <= total - offset;
    }

    [[nodiscard]] constexpr bool IsPowerOfTwo(Uint64 value) noexcept {
        return value != 0 && (value & (value - 1)) == 0;
    }

    [[nodiscard]] constexpr bool AlignUp(Uint64 value, Uint64 alignment, Uint64& result) noexcept {
        if (!IsPowerOfTwo(alignment)) return false;
        const Uint64 mask = alignment - 1;
        if (value > MaximumValue - mask) return false;
        result = (value + mask) & ~mask;
        return true;
    }

    [[nodiscard]] constexpr bool AddSigned(Uint64 base, long long addend, Uint64& result) noexcept {
        if (addend >= 0) {
            const Uint64 value = static_cast<Uint64>(addend);
            if (value > MaximumValue - base) return false;
            result = base + value;
            return true;
        }
        const Uint64 magnitude = static_cast<Uint64>(-(addend + 1)) + 1;
        if (magnitude > base) return false;
        result = base - magnitude;
        return true;
    }
}
