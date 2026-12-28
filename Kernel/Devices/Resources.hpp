#pragma once

#include <Kernel/Devices/Dma.hpp>
#include <Kernel/Platform/PCIResources.hpp>
#include <Kernel/Time/Clock.hpp>

namespace Zos::Kernel::Devices {
    // A synchronous resource lease. No raw register pointer crosses the driver ABI.
    class ResourceSession final {
    public:
        [[nodiscard]] bool Initialize(Memory::State& memory, const Device& device, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;
        [[nodiscard]] ABI::DeviceResources Interface() noexcept;
        [[nodiscard]] bool Close() noexcept;

    private:
        [[nodiscard]] bool Query(Memory::Uint32 index, ABI::ResourceInformation& resource) const noexcept;
        [[nodiscard]] bool Acquire(Memory::Uint32 index) noexcept;
        [[nodiscard]] bool Read(Memory::Uint64 offset, Memory::Uint32 width, Memory::Uint32& value) const noexcept;
        [[nodiscard]] bool Write(Memory::Uint64 offset, Memory::Uint32 width, Memory::Uint32 value) const noexcept;
        [[nodiscard]] bool Release() noexcept;
        [[nodiscard]] bool AllocateDMA(Memory::Uint32 pages, Memory::Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept;
        [[nodiscard]] bool SetBusMaster(bool enable) noexcept;
        [[nodiscard]] bool ReleaseDMA() noexcept;

        Memory::State* m_Memory{};
        const Device* m_Device{};
        Platform::PCI::ResourceConfiguration m_Configuration{};
        Memory::MmioMapping m_Mapping{};
        ABI::ResourceInformation m_Resource{};
        Memory::VirtualAddress m_RegisterBase{};
        const Time::MonotonicClock* m_Clock{};
        Platform::IOMMU::Remapper* m_Iommu{};
        DmaAllocation m_Dma{};
        bool m_BusMaster{};
    };
}
