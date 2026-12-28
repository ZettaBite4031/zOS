#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::Platform::IOMMU {
    using namespace Memory;
    
    inline constexpr Uint32 MaximumDomains{ 2 };
    inline constexpr Uint32 WindowPages{ 16 };
    inline constexpr Uint64 WindowBase{ 0x200000 };
    inline constexpr Uint64 WindowSize{ WindowPages * PageSize };
    inline constexpr Uint64 ProbeBase{ WindowBase + MaximumDomains * WindowSize };
    inline constexpr Uint64 AddressMask{ 0x000FFFFFFFFFF000ULL };

    [[nodiscard]] constexpr bool DirectRequester(const ABI::PciDeviceInformation& info, bool has_parent) noexcept {
        return !has_parent && info.Segment == 0 && info.Bus == 0 && info.Device < 32 && info.Function < 8;
    }

    [[nodiscard]] constexpr Uint16 RequesterId(const ABI::PciDeviceInformation& info) noexcept {
        return static_cast<Uint16>((info.Bus << 8) | (info.Device << 3) | info.Function);
    }

    [[nodiscard]] constexpr Uint64 WindowAddress(Uint32 domain, bool probe) noexcept {
        return probe ? ProbeBase : WindowBase + domain * WindowSize;
    }

    [[nodiscard]] constexpr bool ValidMapping(Uint64 address, Uint64 physical, Uint64 pages, Uint64 limit, Uint64 physical_limit) noexcept {
        if (pages == 0 || pages > WindowPages || address < WindowBase || address >= ProbeBase + WindowSize ||
            address % WindowSize != 0 || physical == 0 || physical % PageSize != 0) return false;
        const Uint64 length = pages * PageSize;
        return address <= limit && length - 1 <= limit - address &&
            physical <= physical_limit && length - 1 <= physical_limit - physical;
    }

    [[nodiscard]] constexpr Uint64 TranslationEntry(Uint64 physical) noexcept { return (physical & AddressMask) | 3; }
    [[nodiscard]] constexpr Uint64 ContextEntry(Uint32 domain) noexcept { return (static_cast<Uint64>(domain) << 8) | 1; }
    [[nodiscard]] constexpr Uint32 LeafIndex(Uint64 address) noexcept { return static_cast<Uint32>((address >> 12) & 0x1FF); }

    [[nodiscard]] constexpr bool MatchesWriteFault(Uint64 low, Uint64 high, Uint16 requester, Uint64 address) noexcept {
        return (high & (1ULL << 63)) != 0 && (high & (1ULL << 62)) == 0 &&
            (high & 0xFFFF) == requester && ((high >> 32) & 0xFF) == 5 &&
            (low % ~0xFFFULL) == (address & ~0xFFFULL);
    }
}