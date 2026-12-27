#include <Kernel/Devices/Resources.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Devices {
    using namespace Memory;

    bool ResourceSession::Initialize(State& memory, const Device& device) noexcept {
        if (m_Device != nullptr || !device.ResourcesReady() || !m_Configuration.Initialize(memory, device)) return false;
        m_Memory = &memory;
        m_Device = &device;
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
        if (!m_Mapping.IsMapped()) return false;
        if (!m_Configuration.SetMemoryDecode(false) || m_Mapping.Release() != MmioMappingError::Success)
            Diagnostics::Fatal("Devices", "Resource release failed");
        m_Resource = {};
        m_RegisterBase = {};
        return true;
    }

    bool ResourceSession::Close() noexcept {
        if (m_Device == nullptr) return false;
        const bool leaked = m_Mapping.IsMapped();
        if (leaked && !Release()) return false;
        const bool closed = m_Configuration.Close();
        m_Device = nullptr;
        m_Memory = nullptr;
        return closed && !leaked;
    }
}
