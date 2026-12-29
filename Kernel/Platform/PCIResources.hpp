#pragma once

#include <Kernel/Devices/Device.hpp>
#include <Kernel/Memory/MMIO.hpp>
#include <Kernel/Memory/MemoryState.hpp>

namespace Zos::Kernel::Platform::PCI {
    using ::Zos::Kernel::Uint32;
    using ::Zos::Kernel::Uint64;

    // Decode an original BAR and its size-probe response. A 64-bit BAR consumes two slots.
    [[nodiscard]] constexpr bool DecodeResource(Uint32 low, Uint32 high, Uint32 mask_low, Uint32 mask_high, ABI::ResourceInformation& resource) noexcept {
        resource = {};
        const bool port = (low & 1) != 0;
        const Uint32 type = (low >> 1) & 3;
        if ((!port && type != 0 && type != 2) || (port && (low & 2) != 0)) return false;
        const bool wide = !port && type == 2;
        const Uint64 address_mask = port ? 0xFFFFFFFCULL : wide ? 0xFFFFFFFFFFFFFFF0ULL : 0xFFFFFFF0ULL;
        const Uint64 value = wide ? (static_cast<Uint64>(high) << 32) | low : low;
        const Uint64 mask = (wide ? (static_cast<Uint64>(mask_high) << 32) | mask_low : mask_low) & address_mask;
        if (mask == 0) return low == 0 && (!wide || high == 0);
        // Reject non-contiguous masks and unsupported address widths.
        const Uint64 width_mask = wide ? ~Uint64{ 0 } : port && (mask_low & 0xFFFF0000) == 0 ? 0xFFFFULL : 0xFFFFFFFFULL;
        const Uint64 length = ((~mask) & width_mask) + 1;
        const Uint64 base = value & address_mask;
        if ((mask_low & (port ? 3u : 15u)) != (low & (port ? 3u : 15u)) ||
            length == 0 || (length & (length - 1)) != 0 || (base & (length - 1)) != 0 ||
            base > width_mask - (length - 1) || (port && (base >= 0x10000 || length > 0x10000 - base))) return false;
        resource = {
            .Base = base,
            .Length = length,
            .Type = port ? ABI::ResourceType::Port : wide ? ABI::ResourceType::Memory64 : ABI::ResourceType::Memory32,
            .Prefetchable = !port && (low & 8) != 0,
        };
        return true;
    }

    [[nodiscard]] constexpr bool IsMemory(const ABI::ResourceInformation& resource) noexcept {
        return resource.Type == ABI::ResourceType::Memory32 || resource.Type == ABI::ResourceType::Memory64;
    }

    [[nodiscard]] constexpr bool ValidRegisterAccess(Uint64 length, Uint64 offset, Uint32 width) noexcept {
        return (width == 1 || width == 2 || width == 4) && offset % width == 0 &&
            offset <= length && width <= length - offset;
    }

    [[nodiscard]] constexpr bool Overlaps(Uint64 base, Uint64 length, Uint64 other, Uint64 other_length) noexcept {
        if (length == 0 || other_length == 0) return false;
        return base <= other ? other - base < length : base - other < other_length;
    }

    // The registry must admit exclusive ownership of an idle endpoint before
    // probing BARs or modifying command bits. This is not general PCI enumeration.
    class ResourceConfiguration final {
    public:
        [[nodiscard]] bool Initialize(Memory::State& memory, const Devices::Device& device) noexcept;
        [[nodiscard]] bool Probe(ABI::ResourceInformation (&resources)[6]) noexcept;
        [[nodiscard]] bool SetMemoryDecode(bool enabled) noexcept;
        [[nodiscard]] bool SetBusMaster(bool enabled) noexcept;
        [[nodiscard]] bool Close() noexcept;

    private:
        Memory::MmioMapping m_Mapping{};
    };

    [[nodiscard]] bool DiscoverResources(Memory::State& memory, Devices::Device& device) noexcept;
    [[nodiscard]] bool ValidateResources(const Memory::State& memory, const Devices::DeviceManager& devices) noexcept;
}
