#pragma once

namespace Zos::ABI {
    using VirtualAddressValue = unsigned long long;

    inline constexpr VirtualAddressValue InvalidMappingAddress{ 0 };
    inline constexpr VirtualAddressValue MaximumSectionViews{ 64 };
    inline constexpr VirtualAddressValue MaximumSectionMappedPages{ 4096 };

    enum class MemoryProtection : unsigned long long {
        Read = 1,
        ReadWrite = 2,
        ReadExecute = 3,
    };
}
