#include <Kernel/Devices/Resources.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Devices {
    using namespace Memory;

    bool ResourceSession::Initialize(State& memory, const Device& device, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept {
        if (m_Device != nullptr || !clock.IsInitialized() || !device.ResourcesReady() || !m_Configuration.Initialize(memory, device)) return false;
        m_Memory = &memory;
        m_Device = &device;
        m_Clock = &clock;
        m_Iommu = &iommu;
        return true;
    }

    ABI::DeviceResources ResourceSession::Interface() noexcept {
        return {
            .Context = this,
            .Query = [](void* context, Uint32 index, ABI::ResourceInformation* resource) noexcept {
                return context != nullptr && resource != nullptr && static_cast<ResourceSession*>(context)->Query(index, *resource);
            },
            .Acquire = [](void* context, Uint32 index) noexcept {
                return context != nullptr && static_cast<ResourceSession*>(context)->Acquire(index);
            },
            .Read = [](void* context, Uint64 offset, Uint32 width, Uint32* value) noexcept {
                return context != nullptr && value != nullptr && static_cast<ResourceSession*>(context)->Read(offset, width, *value);
            },
            .Write = [](void* context, Uint64 offset, Uint32 width, Uint32 value) noexcept {
                return context != nullptr && static_cast<ResourceSession*>(context)->Write(offset, width, value);
            },
            .Release = [](void* context) noexcept {
                return context != nullptr && static_cast<ResourceSession*>(context)->Release();
            },
            .AllocateDMA = [](void* context, Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer* buffer) noexcept {
                return context != nullptr && buffer != nullptr && static_cast<ResourceSession*>(context)->AllocateDMA(pages, maximum_address, *buffer);
            },
            .SetBusMaster = [](void* context, bool enabled) noexcept {
                return context != nullptr && static_cast<ResourceSession*>(context)->SetBusMaster(enabled);
            },
            .ReleaseDMA = [](void* context) noexcept {
                return context != nullptr && static_cast<ResourceSession*>(context)->ReleaseDMA();
            },
            .Milliseconds = [](void* context) noexcept -> Uint64 {
                const auto* session = static_cast<ResourceSession*>(context);
                return session != nullptr && session->m_Clock != nullptr ? session->m_Clock->Milliseconds() : 0;
            },
        };
    }

    bool ResourceSession::Query(Uint32 index, ABI::ResourceInformation& resource) const noexcept {
        if (m_Device == nullptr || index >= 6 || m_Device->Resource(index).Type == ABI::ResourceType::None) return false;
        resource = m_Device->Resource(index);
        return true;
    }

    bool ResourceSession::Acquire(Uint32 index) noexcept {
        ABI::ResourceInformation resource{};
        if (m_Mapping.IsMapped() || !Query(index, resource) || !Platform::PCI::IsMemory(resource) ||
            resource.Base == 0 || resource.Length > 1024 * 1024) return false;
        const Uint64 page_base = resource.Base & ~(PageSize - 1);
        const Uint64 offset = resource.Base - page_base;
        const Uint64 pages = (offset + resource.Length + PageSize - 1) / PageSize;
        if (m_Mapping.Initialize(m_Memory->MmioAddresses, m_Memory->KernelPageMap,
            PhysicalAddress(page_base), pages) != MmioMappingError::Success) return false;
        if (!m_Configuration.SetMemoryDecode(true)) {
            if (!m_Configuration.SetMemoryDecode(false) || m_Mapping.Release() != MmioMappingError::Success)
                Diagnostics::Fatal("Devices", "Resource acquisition rollback failed");
            return false;
        }
        m_RegisterBase = m_Mapping.Base() + offset;
        m_Resource = resource;
        return true;
    }

    bool ResourceSession::Read(Uint64 offset, Uint32 width, Uint32& value) const noexcept {
        if (!m_Mapping.IsMapped() || !Platform::PCI::ValidRegisterAccess(m_Resource.Length, offset, width) ||
            (m_Resource.Base + offset) % width != 0) return false;
        const Uint64 address = (m_RegisterBase + offset).Value();
        switch (width) {
        case 1: value = *reinterpret_cast<const volatile Uint8*>(address); break;
        case 2: value = *reinterpret_cast<const volatile Uint16*>(address); break;
        case 4: value = *reinterpret_cast<const volatile Uint32*>(address); break;
        default: return false;
        }
        return true;
    }

    bool ResourceSession::Write(Uint64 offset, Uint32 width, Uint32 value) const noexcept {
        if (!m_Mapping.IsMapped() || !Platform::PCI::ValidRegisterAccess(m_Resource.Length, offset, width) ||
            (m_Resource.Base + offset) % width != 0) return false;
        const Uint64 address = (m_RegisterBase + offset).Value();
        switch (width) {
        case 1: *reinterpret_cast<volatile Uint8*>(address) = static_cast<Uint8>(value); break;
        case 2: *reinterpret_cast<volatile Uint16*>(address) = static_cast<Uint16>(value); break;
        case 4: *reinterpret_cast<volatile Uint32*>(address) = value; break;
        default: return false;
        }
        return true;
    }

    bool ResourceSession::Release() noexcept {
        if (!m_Mapping.IsMapped() || m_BusMaster || m_Dma.IsAllocated()) return false;
        if (!m_Configuration.SetMemoryDecode(false) || m_Mapping.Release() != MmioMappingError::Success)
            Diagnostics::Fatal("Devices", "Resource release failed");
        m_Resource = {};
        m_RegisterBase = {};
        return true;
    }

    bool ResourceSession::Close() noexcept {
        if (m_Device == nullptr) return false;
        if (m_BusMaster) Diagnostics::Fatal("DMA", "Driver returned with bus mastering enabled");
        const bool dma_leaked = m_Dma.IsAllocated();
        if (dma_leaked && !ReleaseDMA()) return false;
        const bool leaked = m_Mapping.IsMapped();
        if (leaked && !Release()) return false;
        const bool closed = m_Configuration.Close();
        m_Device = nullptr;
        m_Memory = nullptr;
        m_Clock = nullptr;
        m_Iommu = nullptr;
        return closed && !leaked && !dma_leaked;
    }

    bool ResourceSession::AllocateDMA(Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept {
        if (m_Device == nullptr || !m_Mapping.IsMapped() || m_BusMaster) return false;
        const auto& info = m_Device->Information();
        // DMA remains restricted to the admitted EDU fixtures.
        if (info.VendorId != 0x1234 || info.DeviceId != 0x11E8 || maximum_address > 0x0FFFFFFF) return false;
        return m_Dma.Allocate(*m_Memory, *m_Iommu, *m_Device, pages, maximum_address, buffer);
    }

    bool ResourceSession::SetBusMaster(bool enabled) noexcept {
        if (!m_Dma.IsAllocated() || !m_Mapping.IsMapped() || m_BusMaster == enabled) return false;
        // The driver must observe completion before surrendering DMA ownership.
        Uint32 command{};
        if (!Read(0x98, 4, command) || (command & 1) != 0) return false;
        if (!m_Configuration.SetBusMaster(enabled)) Diagnostics::Fatal("DMA", "PCI bus master transition failed");
        m_BusMaster = enabled;
        return true;
    }

    bool ResourceSession::ReleaseDMA() noexcept {
        if (m_Memory == nullptr || m_BusMaster) return false;
        return m_Dma.Release(*m_Memory);
    }
}
