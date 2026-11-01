#pragma once

namespace Zos::ABI {
    using VirtualAddressValue = unsigned long long;

    inline constexpr VirtualAddressValue InvalidMappingAddress{ 0 };

    enum class MemoryProtection : unsigned long long {
        Read = 1,
        ReadWrite = 2,
        ReadExecute = 3,
    };
}