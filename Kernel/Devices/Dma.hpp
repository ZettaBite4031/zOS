#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Memory/State.hpp>

namespace Zos::Kernel::Devices {
    inline constexpr Memory::Uint32 MaximumDmaPages{ 16 };

    [[nodiscard]] constexpr bool ValidDmaRequest(Memory::Uint32 pages, Memory::Uint64 maximum_address) noexcept {
        return pages != 0 && pages <= MaximumDmaPages && maximum_address <= Memory::Dma32AddressLimit &&
            maximum_address >= Memory::PageSize + pages * Memory::PageSize - 1;
    }

    [[nodiscard]] constexpr bool ValidDmaSpan(Memory::Uint64 base, Memory::Uint64 length, Memory::Uint64 maximum_address) noexcept {
        return base >= Memory::PageSize && base % Memory::PageSize == 0 && length != 0 && length % Memory::PageSize == 0 &&
            base <= maximum_address && length - 1 <= maximum_address - base;
    }

    // Owns coherent, contiguous RAM. Device addresses are physical until DMA translation exists.
    class DmaAllocation final {
    public:
        [[nodiscard]] bool Allocate(Memory::State& memory, Memory::Uint32 pages, Memory::Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept;
        [[nodiscard]] bool Release(Memory::State& memory) noexcept;
        [[nodiscard]] bool IsAllocated() const noexcept { return m_Backing.IsValid(); }

    private:
        Memory::PhysicalAllocation m_Backing{};
    };
}
