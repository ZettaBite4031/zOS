#pragma once

namespace Zos::Kernel {
    using Uint8 = unsigned char;
    using Uint16 = unsigned short;
    using Uint32 = unsigned int;
    using Uint64 = unsigned long long;

    inline constexpr Uint64 MaximumValue{ ~Uint64{ 0 } };

    static_assert(sizeof(Uint8) == 1 && sizeof(Uint16) == 2 &&
        sizeof(Uint32) == 4 && sizeof(Uint64) == 8);
}
