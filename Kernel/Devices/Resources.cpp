#include <Kernel/Devices/Resources.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

namespace Zos::Kernel::Devices {
    using namespace Memory;

    bool ResourceSession::Initialize(State& memory, Device& device, const Time::MonotonicClock& clock,
        Platform::IOMMU::Remapper& iommu, Uint64 dma_limit, ABI::DriverDmaPolicy dma_policy, ABI::DriverDmaIdle idle, PhysicalAddress minimum_dma_backing) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Access.Context != nullptr || !clock.IsInitialized() || (dma_limit == 0) != (idle == nullptr) ||
            (dma_limit == 0 ? dma_policy != ABI::DriverDmaPolicy::None :
                (!ValidDmaRequest(1, dma_limit) || (dma_policy != ABI::DriverDmaPolicy::TranslatedOnly &&
                    dma_policy != ABI::DriverDmaPolicy::AllowUntranslated))) ||
            !device.m_Lifecycle.Claim(this)) return false;
        if (!m_Configuration.Initialize(memory, device)) {
            if (!device.m_Lifecycle.Release(this)) Diagnostics::Fatal("Devices", "Lease claim rollback failed");
            return false;
        }
        m_Memory = &memory;
        m_Device = &device;
        m_Clock = &clock;
        m_Iommu = &iommu;
        m_DmaLimit = dma_limit;
        m_DmaPolicy = dma_policy;
        m_DmaIdle = idle;
        m_MinimumDmaBacking = minimum_dma_backing;
        m_Access = {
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
                Architecture::AMD64::ScopedInterruptDisable guard{};
                const auto* session = static_cast<ResourceSession*>(context);
                return session != nullptr && session->m_Clock != nullptr ? session->m_Clock->Milliseconds() : 0;
            },
        };
        return true;
    }

    bool ResourceSession::Query(Uint32 index, ABI::ResourceInformation& resource) const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        resource = {};
        if (m_Device == nullptr || index >= 6 || m_Device->Resource(index).Type == ABI::ResourceType::None) return false;
        resource = m_Device->Resource(index);
        return true;
    }

    bool ResourceSession::Acquire(Uint32 index) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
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
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsOpen() || !m_Mapping.IsMapped() || !Platform::PCI::ValidRegisterAccess(m_Resource.Length, offset, width) ||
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
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsOpen() || !m_Mapping.IsMapped() || !Platform::PCI::ValidRegisterAccess(m_Resource.Length, offset, width) ||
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
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Mapping.IsMapped() || m_BusMaster || m_Dma.IsAllocated()) return false;
        if (!m_Configuration.SetMemoryDecode(false) || m_Mapping.Release() != MmioMappingError::Success)
            Diagnostics::Fatal("Devices", "Resource release failed");
        m_Resource = {};
        m_RegisterBase = {};
        return true;
    }

    bool ResourceSession::Close() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsOpen() || m_Device->State() == DeviceState::Bound) return false;
        // A timeout is not proof of quiescence. Never release backing or a
        // translation while the device may still be using it.
        if (m_BusMaster && !SetBusMaster(false))
            Diagnostics::Fatal("DMA", "Cannot establish device quiescence; backing retained");
        if (m_Dma.IsAllocated() && !ReleaseDMA()) Diagnostics::Fatal("Devices", "DMA rollback failed");
        if (m_Mapping.IsMapped() && !Release()) Diagnostics::Fatal("Devices", "MMIO rollback failed");
        if (!m_Configuration.Close()) Diagnostics::Fatal("Devices", "Configuration rollback failed");
        if (!m_Device->m_Lifecycle.Release(this)) Diagnostics::Fatal("Devices", "Lease release failed");
        m_Device = nullptr;
        m_Memory = nullptr;
        m_Clock = nullptr;
        m_Iommu = nullptr;
        m_DmaLimit = 0;
        m_DmaPolicy = ABI::DriverDmaPolicy::None;
        m_DmaIdle = nullptr;
        m_MinimumDmaBacking = {};
        // Keep the table itself intact at its stable address. Stale callbacks
        // reject because the lease is closed; sessions are not recycled.
        return true;
    }

    bool ResourceSession::AllocateDMA(Uint32 pages, Uint64 maximum_address, ABI::DmaBuffer& buffer) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!IsOpen() || !m_Mapping.IsMapped() || m_BusMaster || m_DmaLimit == 0 ||
            maximum_address > m_DmaLimit || (!m_Iommu->IsActive() &&
                m_DmaPolicy != ABI::DriverDmaPolicy::AllowUntranslated)) return false;
        return m_Dma.Allocate(*m_Memory, *m_Iommu, *m_Device, pages, maximum_address, buffer, m_MinimumDmaBacking);
    }

    bool ResourceSession::SetBusMaster(bool enabled) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Dma.IsAllocated() || !m_Mapping.IsMapped() || m_BusMaster == enabled) return false;
        // Device-specific idleness is the validated driver callback, not a
        // PCI-wide register convention. It must not recurse into SetBusMaster.
        if (m_DmaIdle == nullptr || !m_DmaIdle(&m_Access)) return false;
        if (!m_Configuration.SetBusMaster(enabled)) Diagnostics::Fatal("DMA", "PCI bus master transition failed");
        m_BusMaster = enabled;
        return true;
    }

    bool ResourceSession::ReleaseDMA() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Memory == nullptr || m_BusMaster) return false;
        return m_Dma.Release(*m_Memory);
    }
}
