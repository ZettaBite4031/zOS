#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Integer {
    // Half-open byte range; subtraction avoids overflow even at the address limit.
    [[nodiscard]] constexpr bool RangeInside(Uint64 offset, Uint64 size, Uint64 total) noexcept {
        return offset <= total && size <= total - offset;
    }

    [[nodiscard]] constexpr bool IsPowerOfTwo(Uint64 value) noexcept {
        return value != 0 && (value & (value - 1)) == 0;
    }

    // Checked arithmetic leaves the output unchanged on failure.
    [[nodiscard]] constexpr bool TryAlignUp(Uint64 value, Uint64 alignment, Uint64& result) noexcept {
        if (!IsPowerOfTwo(alignment)) return false;
        const Uint64 mask = alignment - 1;
        if (value > MaximumValue - mask) return false;
        result = (value + mask) & ~mask;
        return true;
    }

    [[nodiscard]] constexpr bool TryAdd(Uint64 left, Uint64 right, Uint64& result) noexcept {
        if (right > MaximumValue - left) return false;
        result = left + right;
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
