#pragma once

#include <Kernel/Devices/Dma.hpp>
#include <Kernel/Platform/PCIResources.hpp>
#include <Kernel/Time/Clock.hpp>

namespace Zos::Kernel::Devices {
    // Permanent per-binding lease. No raw register pointer crosses the driver ABI.
    // Close is a pre-publication rollback operation, not runtime detach.
    class ResourceSession final {
    public:
        ResourceSession() noexcept = default;
        ResourceSession(const ResourceSession&) = delete;
        ResourceSession& operator=(const ResourceSession&) = delete;

        [[nodiscard]] bool Initialize(Memory::State& memory, Device& device, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu,
            Uint64 dma_limit, ABI::DriverDmaPolicy dma_policy, ABI::DriverDmaIdle idle, Memory::PhysicalAddress minimum_dma_backing = {}) noexcept;
        [[nodiscard]] const ABI::DeviceResources& Interface() const noexcept { return m_Access; }
        [[nodiscard]] bool IsOpen() const noexcept { return m_Device != nullptr; }
        [[nodiscard]] bool HasMapping() const noexcept { return m_Mapping.IsMapped(); }
        [[nodiscard]] bool HasDMA() const noexcept { return m_Dma.IsAllocated(); }
        [[nodiscard]] bool Close() noexcept;

    private:
        [[nodiscard]] bool Query(Uint32 index, ABI::ResourceInformation& resource) const noexcept;
        [[nodiscard]] bool Acquire(Uint32 index) noexcept;
        [[nodiscard]] bool Read(Uint64 offset, Uint32 width, Uint32& value) const noexcept;
        [[nodiscard]] bool Write(Uint64 offset, Uint32 width, Uint32 value) const noexcept;
        [[nodiscard]] bool Release() noexcept;
        [[nodiscard]] bool AllocateDMA(Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept;
        [[nodiscard]] bool SetBusMaster(bool enable) noexcept;
        [[nodiscard]] bool ReleaseDMA() noexcept;

        Memory::State* m_Memory{};
        Device* m_Device{};
        ABI::DeviceResources m_Access{};
        Uint64 m_DmaLimit{};
        ABI::DriverDmaPolicy m_DmaPolicy{};
        ABI::DriverDmaIdle m_DmaIdle{};
        Memory::PhysicalAddress m_MinimumDmaBacking{};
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
