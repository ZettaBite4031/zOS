#include <Kernel/Drivers/DriverRegistry.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Drivers {
    bool DriverRegistry::VerifyLoadedProbes(const Devices::DeviceManager& devices) const noexcept {
        if (!ValidateBindings(devices)) return false;
        for (Uint32 i = 0; i < m_Count; ++i)
            if (m_Drivers[i].State == DriverState::Active && !m_Drivers[i].Image.VerifyLoadedProbe()) return false;
        for (Uint32 i = 0; i < devices.Count(); ++i) {
            const auto& device = devices.At(i);
            if (device.Driver() == 0) continue;
            if (!m_Drivers[m_Bindings[i]].Image.ProbeDevice(device.Information(), device.DriverContext())) return false;
        }
        return true;
    }
}

namespace Zos::Kernel::Tests::Integration {
    namespace {
        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("DriverTests", reason);
        }
        bool EduIdle(const ABI::DeviceResources* access) noexcept {
            Uint32 command{};
            return access->Read(access->Context, 0x98, 4, &command) && (command & 1) == 0;
        }
    }

    // Run before permanent bindings. Exercise cleanup of a partially
    // initialized lease, duplicate admission, and closed callback rejection.
    void VerifyResourceRollback(Memory::State& memory, Devices::DeviceManager& devices,
        const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept {
        for (Uint32 i = 0; i < devices.Count(); ++i) {
            auto& device = devices.At(i);
            if (device.Information().VendorId != 0x1234 || device.Information().DeviceId != 0x11E8) continue;
            if (!iommu.IsActive()) {
                Devices::ResourceSession translated_only{};
                constexpr Uint64 Limit = 0x0FFFFFFF;
                Require(translated_only.Initialize(memory, device, clock, iommu, Limit,
                    ABI::DriverDmaPolicy::TranslatedOnly, EduIdle), "Translated-only lease setup failed");
                const auto& access = translated_only.Interface();
                ABI::DmaBuffer buffer{};
                Require(access.Acquire(access.Context, 0) &&
                    !access.AllocateDMA(access.Context, 1, Limit, &buffer) &&
                    translated_only.Close(), "Untranslated DMA bypassed driver policy");
            }
            // First attempt may grow reusable allocator metadata.
            for (Uint32 attempt = 0; attempt < 2; ++attempt) {
                const auto reserved = memory.MmioAddresses.Statistics().ReservedPages;
                const auto mapped = memory.KernelPageMap.Statistics().MappedPages;
                const auto free = memory.Physical.Statistics().FreePages;
                Devices::ResourceSession lease{}, duplicate{};
                constexpr Uint64 Limit = 0x0FFFFFFF;
                Require(lease.Initialize(memory, device, clock, iommu, Limit, ABI::DriverDmaPolicy::AllowUntranslated, EduIdle) &&
                    !duplicate.Initialize(memory, device, clock, iommu, Limit, ABI::DriverDmaPolicy::AllowUntranslated, EduIdle), "Duplicate resource lease accepted");
                const auto& access = lease.Interface();
                ABI::DmaBuffer buffer{};
                Require(access.Acquire(access.Context, 0) &&
                    access.AllocateDMA(access.Context, 1, Limit, &buffer), "Rollback fixture setup failed");
                Require(lease.Close() && !lease.IsOpen() && !device.HasResourceLease() &&
                    device.State() == Devices::DeviceState::ResourcesReady && !device.Driver() &&
                    !access.Acquire(access.Context, 0) && !access.ReleaseDMA(access.Context) &&
                    !lease.Initialize(memory, device, clock, iommu, Limit, ABI::DriverDmaPolicy::AllowUntranslated, EduIdle), "Closed lease remained usable");
                Require(memory.MmioAddresses.Statistics().ReservedPages == reserved &&
                    memory.KernelPageMap.Statistics().MappedPages == mapped &&
                    (attempt == 0 || memory.Physical.Statistics().FreePages == free) && iommu.FaultFree(), "Aborted lease leaked resources");
            }
            return;
        }
        Require(false, "Missing EDU rollback fixture");
    }

    void VerifyDriverLifecycle(const Drivers::DriverRegistry& drivers, const Devices::DeviceManager& devices,
        const Platform::IOMMU::Remapper& iommu) noexcept {
        using namespace Drivers;
        using namespace Devices;
        Require(drivers.Count() == 4 && drivers.ActiveCount() == 3 &&
            drivers.VerifyLoadedProbes(devices), "Unexpected Full driver activation");
        Objects::ObjectId hello{}, edu_driver{};
        Uint64 edu_context{};
        bool unused{}, bridged{};
        Uint32 edu{}, pci_test{}, bound{};
        for (Uint32 i = 0; i < drivers.Count(); ++i) {
            if (EqualDriverName(drivers.Descriptor(i).Name, "Hello.sys"))
                hello = drivers.Id(i);
            if (EqualDriverName(drivers.Descriptor(i).Name, "Unused.sys"))
                unused = drivers.State(i) == DriverState::Catalogued && drivers.Id(i) == 0;
            if (EqualDriverName(drivers.Descriptor(i).Name, "Edu.sys"))
                edu_driver = drivers.Id(i);
        }
        Require(hello != 0 && edu_driver > hello && unused, "Driver dependency ordering or unused activation invalid");
        for (Uint32 i = 0; i < devices.Count(); ++i) {
            const auto& device = devices.At(i);
            const auto& info = device.Information();
            const auto& resources = drivers.Resources(i);
            if (device.State() == DeviceState::Bound) ++bound;
            Require(device.State() != DeviceState::Failed, "Fixture device binding failed");
            if (info.VendorId == 0x1234 && info.DeviceId == 0x11E8) {
                Require(device.Driver() == edu_driver && (edu == 0 || edu_context != device.DriverContext()) &&
                    device.Parent() == 0 && info.Bus == 0 && resources.IsOpen() &&
                    !resources.HasMapping() && !resources.HasDMA(), "EDU lease or instance binding invalid");
                edu_context = device.DriverContext();
                ++edu;
            }
            if (info.VendorId == 0x1B36 && info.DeviceId == 0x0005) {
                Require(device.Driver() != 0 && resources.IsOpen() && resources.HasMapping() &&
                    !resources.HasDMA(), "Persistent PCI test resource lease missing");
                bridged |= device.Parent() != 0 && info.Bus != 0;
                ++pci_test;
            }
        }
        Require(edu == 2 && pci_test == 1 && bound == 3 && bridged && devices.Count() > bound,
            "Unexpected Full driver topology");
        Diagnostics::Write("[zOS/Step28] Native driver entry, relocation, permissions, and rollback verified.\n");
        Diagnostics::Write("[zOS/Step30] PCI discovery, dependency ordering, and native device binding verified.\n");
        Diagnostics::Write("[zOS/Step31A] PCI resources, device MMIO, and resource release verified.\n");
        Diagnostics::Write("[zOS/Step31B] DMA allocation, bidirectional transfer, and release verified.\n");
        if (iommu.IsActive())
            Diagnostics::Write("[zOS/Step31C] Translated DMA, cross-domain denial, and revocation verified.\n");
    }
}
