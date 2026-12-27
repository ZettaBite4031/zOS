#include <Kernel/Platform/PCIResources.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Platform::PCI {
    namespace {
        using namespace Memory;

        [[nodiscard]] bool Supported(const ABI::PciDeviceInformation& info) noexcept {
            return info.HeaderType == 0 && ((info.VendorId == 0x1234 && info.DeviceId == 0x11E8) ||
                (info.VendorId == 0x1B36 && info.DeviceId == 0x0005));
        }
    }

    bool ResourceConfiguration::Initialize(Memory::State& memory, const Devices::Device& device) noexcept {
        const auto& info = device.Information();
        if (m_Mapping.IsMapped() || !Supported(info) || device.Configuration().IsNull() ||
            !device.Configuration().IsPageAligned()) return false;
        if (m_Mapping.Initialize(memory.MmioAddresses, memory.KernelPageMap, device.Configuration(), 1) != MmioMappingError::Success)
            return false;
        const auto* registers = reinterpret_cast<const volatile Uint32*>(m_Mapping.Base().Value());
        const Uint32 id = (static_cast<Uint32>(info.DeviceId) << 16) | info.VendorId;
        if (registers[0] != id || ((registers[3] >> 16) & 0x7F) != 0) {
            if (m_Mapping.Release() != MmioMappingError::Success) Diagnostics::Fatal("PCI", "Configuration release failed");
            return false;
        }
        return true;
    }

    bool ResourceConfiguration::SetMemoryDecode(bool enabled) noexcept {
        if (!m_Mapping.IsMapped()) return false;
        // Use a 16-bit command write: the neighboring status register is W1C.
        auto* command = reinterpret_cast<volatile Memory::Uint16*>(m_Mapping.Base().Value() + 4);
        const auto value = static_cast<Memory::Uint16>((*command & ~7u) | (enabled ? 2u : 0u));
        *command = value;
        return (*command & 7u) == (enabled ? 2u : 0u);
    }

    bool ResourceConfiguration::Probe(ABI::ResourceInformation (&resources)[6]) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!SetMemoryDecode(false)) return false;
        auto* bars = reinterpret_cast<volatile Uint32*>(m_Mapping.Base().Value() + 0x10);
        for (Uint32 i = 0; i < 6; i++) {
            const Uint32 low = bars[i];
            const bool wide = (low & 1) == 0 && (low & 6) == 4;
            if (wide && i == 5) return false;
            const Uint32 high = wide ? bars[i + 1] : 0;
            bars[i] = 0xFFFFFFFF;
            if (wide) bars[i + 1] = 0xFFFFFFFF;
            const Uint32 mask_low = bars[i];
            const Uint32 mask_high = wide ? bars[i + 1] : 0;
            if (wide) bars[i + 1] = high;
            bars[i] = low;
            if (bars[i] != low || (wide && bars[i + 1] != high) ||
                !DecodeResource(low, high, mask_low, mask_high, resources[i])) return false;
            if (wide) i++;
        }
        return true;
    }

    bool ResourceConfiguration::SetBusMaster(bool enabled) noexcept {
        if (!m_Mapping.IsMapped()) return false;
        auto* command = reinterpret_cast<volatile Memory::Uint16*>(m_Mapping.Base().Value() + 4);
        if ((*command & 3u) != 2u) return false;
        *command = static_cast<Memory::Uint16>((*command & ~4u) | (enabled ? 4u : 0u));
        return (*command & 7u) == (enabled ? 6u : 2u);
    }

    bool ResourceConfiguration::Close() noexcept {
        if (!m_Mapping.IsMapped()) return false;
        const bool disabled = SetMemoryDecode(false);
        return m_Mapping.Release() == MmioMappingError::Success && disabled;
    }

    bool DiscoverResources(Memory::State& memory, Devices::Device& device) noexcept {
        ResourceConfiguration configuration{};
        if (device.ResourcesReady() || !configuration.Initialize(memory, device)) return false;
        ABI::ResourceInformation resources[6]{};
        const bool probed = configuration.Probe(resources);
        if (!configuration.Close() || !probed) return false;
        if (!device.SetResources(resources)) return false;
        for (Uint32 i = 0; i < 6; i++) {
            if (resources[i].Type == ABI::ResourceType::None) continue;
            Diagnostics::Write("[zOS/PCI] Device ");
            Diagnostics::WriteDecimal(device.Id());
            Diagnostics::Write(" BAR");
            Diagnostics::WriteDecimal(i);
            Diagnostics::Write(": ");
            Diagnostics::WriteHex(resources[i].Base);
            Diagnostics::Write(" + ");
            Diagnostics::WriteHex(resources[i].Length);
            Diagnostics::Write("\n");
        }
        return true;
    }

    bool ValidateResources(const Memory::State& memory, const Devices::DeviceManager& devices) noexcept {
        for (Uint32 i = 0; i < devices.Count(); i++) {
            const auto& device = devices.At(i);
            if (!device.ResourcesReady()) continue;
            for (Uint32 bar = 0; bar < 6; bar++) {
                const auto& resource = device.Resource(bar);
                if (resource.Type == ABI::ResourceType::None || resource.Base == 0) continue;
                if (IsMemory(resource)) {
                    // Q35 fixed platform MMIO/firmware range is not a driver BAR aperture.
                    if (resource.Base < 0x100000 || resource.Base >= Layout::DirectMapSize ||
                        resource.Length > Layout::DirectMapSize - resource.Base || Overlaps(resource.Base, resource.Length, 0xFEC00000, 0x1400000)) return false;
                    const Uint64 start = resource.Base & ~(PageSize - 1);
                    const Uint64 last = (resource.Base + resource.Length - 1) & ~(PageSize - 1);
                    // Bound even validation work for the initial test environment.
                    if (last - start >= 128 * 1024 * 1024ULL) return false;
                    for (Uint64 page = start;; page += PageSize) {
                        const auto direct = Layout::DirectMapAddress(PhysicalAddress(page));
                        if (!direct.IsNull() && memory.KernelPageMap.Translate(direct).Mapped) return false;
                        if (page == last) break;
                    }
                }

                for (Uint32 j = 0; j < devices.Count(); j++) {
                    const auto& other = devices.At(j);
                    if (IsMemory(resource) && Overlaps(resource.Base, resource.Length, other.Ecam().Base.Value(), other.Ecam().SizeBytes()))
                        return false;
                    if (!other.ResourcesReady()) continue;
                    for (Uint32 b = 0; b < 6; b++) {
                        if (i == j && bar == b) continue;
                        const auto& candidate = other.Resource(b);
                        if (candidate.Type != ABI::ResourceType::None && candidate.Base != 0 && IsMemory(resource) == IsMemory(candidate) &&
                            Overlaps(resource.Base, resource.Length, candidate.Base, candidate.Length)) return false;
                    }
                }
            }
        }
        return true;
    }
}
