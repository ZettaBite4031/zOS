#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Platform/IOMMU/Remapper.hpp>

namespace Zos::Kernel::Devices {
    inline constexpr Uint32 MaximumDmaPages{ 16 };

    [[nodiscard]] constexpr bool ValidDmaRequest(Uint32 pages, Uint64 maximum_address) noexcept {
        return pages != 0 && pages <= MaximumDmaPages && maximum_address <= Memory::Dma32AddressLimit &&
            maximum_address >= Memory::PageSize + pages * Memory::PageSize - 1;
    }

    [[nodiscard]] constexpr bool ValidDmaSpan(Uint64 base, Uint64 length, Uint64 maximum_address) noexcept {
        return base >= Memory::PageSize && base % Memory::PageSize == 0 && length != 0 && length % Memory::PageSize == 0 &&
            base <= maximum_address && length - 1 <= maximum_address - base;
    }

    // Owns coherent RAM and, when active, its device-visible translation.
    class DmaAllocation final {
    public:
        [[nodiscard]] bool Allocate(Memory::State& memory, Platform::IOMMU::Remapper& iommu, const Device& device, Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer& buffer, Memory::PhysicalAddress minimum_backing = {}) noexcept;
        [[nodiscard]] bool Release(Memory::State& memory) noexcept;
        [[nodiscard]] bool IsAllocated() const noexcept { return m_Backing.IsValid(); }

    private:
        Memory::PhysicalAllocation m_Backing{};
        Platform::IOMMU::Remapper* m_Iommu{};
        const Device* m_Device{};
        Uint64 m_DeviceAddress{};
    };
}
