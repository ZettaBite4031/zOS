#pragma once

#include <Kernel/Devices/Device.hpp>
#include <Kernel/Memory/MMIO.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Platform/ACPI/ACPI.hpp>
#include <Kernel/Platform/IOMMU/Translation.hpp>
#include <Kernel/Time/Clock.hpp>

namespace Zos::Kernel::Platform::IOMMU {
    class Remapper final {
    public:
        void Initialize(const ACPI::TableDirectory& tables, Memory::State& memory, const Devices::DeviceManager& devices, const Time::MonotonicClock& clock) noexcept;

        [[nodiscard]] bool IsActive() const noexcept { return m_Active; }
        [[nodiscard]] bool Map(const Devices::Device& device, const Memory::PhysicalAllocation& backing, Uint64 limit, Uint64& address, bool probe = false) noexcept;
        [[nodiscard]] bool Unmap(const Devices::Device& device, Uint64 address, Uint64 pages) noexcept;
        [[nodiscard]] bool FaultFree() const noexcept;
        [[nodiscard]] bool ConsumeWriteFault(const Devices::Device& device, Uint64 address) noexcept;

    private:
        struct Domain final {
            Objects::ObjectId Device{};
            Uint16 Requester{};
            Memory::PhysicalAllocation Tables{};
            Uint64 Pages[2]{};
        };

        [[nodiscard]] Domain* Find(const Devices::Device& device) noexcept;
        [[nodiscard]] Uint32 Read32(Uint32 offset) const noexcept;
        [[nodiscard]] Uint64 Read64(Uint32 offset) const noexcept;
        void Write32(Uint32 offset, Uint32 value) noexcept;
        void Write64(Uint32 offset, Uint64 value) noexcept;
        void Flush(const volatile Uint64* entries, Uint64 bytes) const noexcept;
        void Invalidate(bool context) noexcept;

        Memory::MmioMapping m_Registers{};
        Memory::PhysicalAllocation m_Root{};
        Domain m_Domains[MaximumDomains]{};
        const Time::MonotonicClock* m_Clock{};
        Uint64 m_PhysicalLimits{};
        Uint32 m_Iotlb{};
        Uint32 m_FaultOffset{};
        Uint32 m_FaultCount{};
        Uint32 m_CacheLine{};
        bool m_Active{};
    };
}
