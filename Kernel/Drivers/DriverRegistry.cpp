#include <Kernel/Drivers/DriverRegistry.hpp>
#include <Kernel/Drivers/BindingTransaction.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Drivers {
    namespace {
        using namespace Memory;
        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("Drivers", reason);
        }
    }

    bool DriverRegistry::Prepare(Memory::State& memory, Devices::DeviceManager& devices,
        const ::Zos::Boot::BootPackage& package) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Phase != Phase::Empty || !memory.KernelPageMap.IsActive() || package.Count() > MaximumDrivers) return false;

        const ABI::DriverDescriptor* descriptors[MaximumDrivers]{};
        Executables::ExecutableImageView images[MaximumDrivers]{};
        bool selected[MaximumDrivers]{};
        for (Uint32 i = 0; i < package.Count(); ++i) {
            const auto image = package.Image(i);
            images[i] = {image.Data, image.Size};
            descriptors[i] = DriverImage::InspectDescriptor(images[i]);
            if (descriptors[i] == nullptr || !EqualDriverName(descriptors[i]->Name, package.Name(i))) return false;
        }

        for (Uint32 i = 0; i < devices.Count(); ++i) {
            const auto& device = devices.At(i);
            // This resource model supports exclusively admitted PCI endpoints,
            // not bridges or firmware-owned devices which require a bus manager.
            m_Bindings[i] = device.Information().HeaderType == 0 ?
                SelectDriver(descriptors, package.Count(), device.Information()) : NoDriver;
            if (m_Bindings[i] < package.Count()) selected[m_Bindings[i]] = true;
        }

        DriverPlan plan{};
        if (!PlanDrivers(descriptors, package.Count(), selected, plan)) return false;
        m_Count = package.Count();
        m_DeviceCount = devices.Count();
        for (Uint32 i = 0; i < m_Count; ++i) {
            auto& driver = m_Drivers[i];
            driver.Descriptor = *descriptors[i]; // no dependency on reclaimed package bytes
            driver.State = DriverState::Catalogued;
        }

        for (Uint32 i = 0; i < plan.Count; ++i) {
            const Uint32 index = plan.Order[i];
            auto& driver = m_Drivers[index];
            if (driver.Descriptor.Dependency[0] != 0) {
                bool active = false;
                for (Uint32 j = 0; j < m_Count; ++j)
                    if (EqualDriverName(driver.Descriptor.Dependency, m_Drivers[j].Descriptor.Name))
                        active = m_Drivers[j].State == DriverState::Active;
                if (!active) {
                    driver.State = DriverState::DependencyFailed;
                    continue;
                }
            }
            driver.State = DriverState::Loading;
            driver.Result = driver.Image.Initialize(memory, images[index]);
            if (driver.Result != DriverImage::LoadResult::Success) {
                driver.State = DriverState::Failed;
                Diagnostics::Write("[zOS/Drivers] Driver activation rejected: ");
                Diagnostics::Write(driver.Descriptor.Name);
                Diagnostics::Write("\n");
                continue;
            }
            Require(driver.Initialize(), "Driver object initialization failed");
            driver.State = DriverState::Active;
            ++m_ActiveCount;
            Diagnostics::Write("[zOS/Drivers] Loaded ");
            Diagnostics::Write(driver.Descriptor.Name);
            Diagnostics::Write("\n");
        }

        using Devices::DeviceFailure;
        for (Uint32 i = 0; i < m_DeviceCount; ++i) {
            auto& device = devices.At(i);
            const Uint32 binding = m_Bindings[i];
            if (binding == NoDriver) continue;
            if (binding == AmbiguousDriver)
                Require(device.m_Lifecycle.Fail(DeviceFailure::AmbiguousDriver), "Ambiguous device state");
            else if (m_Drivers[binding].State != DriverState::Active)
                Require(device.m_Lifecycle.Fail(DeviceFailure::DriverUnavailable), "Unavailable driver state");
            else if (!Platform::PCI::DiscoverResources(memory, device))
                Require(device.m_Lifecycle.Fail(DeviceFailure::ResourceDiscovery), "Resource discovery state");
        }
        if (!Platform::PCI::ValidateResources(memory, devices)) {
            // Reject the whole candidate aperture set rather than guessing
            // which overlapping BAR owns the hardware.
            for (Uint32 i = 0; i < m_DeviceCount; ++i) {
                auto& device = devices.At(i);
                if (device.ResourcesReady())
                    Require(device.m_Lifecycle.Fail(DeviceFailure::ResourceConflict), "Resource conflict state");
            }
        }

        m_Phase = Phase::Prepared;
        return true;
    }

    void DriverRegistry::BindDevices(Memory::State& memory, Devices::DeviceManager& devices,
        const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Require(m_Phase == Phase::Prepared && m_DeviceCount == devices.Count(), "Invalid device binding phase");
        using Devices::DeviceFailure;
        for (Uint32 i = 0; i < m_DeviceCount; ++i) {
            auto& device = devices.At(i);
            if (device.State() != Devices::DeviceState::ResourcesReady) continue;
            auto& driver = m_Drivers[m_Bindings[i]];
            auto& resources = m_Resources[i];
            Require(device.m_Lifecycle.BeginBinding(), "Invalid binding transition");
            if (!resources.Initialize(memory, device, clock, iommu, driver.Descriptor.DmaAddressLimit, driver.Descriptor.DmaPolicy, driver.Image.DmaIdle())) {
                Require(device.m_Lifecycle.Fail(DeviceFailure::ResourceLease), "Invalid lease failure transition");
                continue;
            }

            const auto result = BindTransaction(
                [&](Uint64& context) noexcept { return driver.Image.AddDevice(device.Information(), resources.Interface(), context); },
                [&](Uint64 context) noexcept { return driver.Image.ProbeDevice(device.Information(), context); },
                [&](Uint64 context) noexcept {
                    ABI::DeviceInterfaceSet interfaces{};
                    return driver.Image.DescribeDevice(device.Information(), context, interfaces) &&
                        device.Bind(driver.Id(), context, interfaces);
                },
                [&](Uint64 context) noexcept { return driver.Image.RemoveDevice(device.Information(), context); },
                [&]() noexcept { return resources.Close() && iommu.FaultFree(); });
            Require(result.Safe, "Unsafe driver binding rollback or unexpected DMA fault");
            if (result.Failure != DeviceFailure::None) {
                Require(device.m_Lifecycle.Fail(result.Failure), "Invalid binding failure transition");
                Diagnostics::Write("[zOS/Devices] Binding rejected: ");
                Diagnostics::WriteDecimal(device.Id());
                Diagnostics::Write("\n");
                continue;
            }

            Require(iommu.FaultFree(), "Unexpected DMA fault after binding");
            Diagnostics::Write("[zOS/Devices] Bound device ");
            Diagnostics::WriteDecimal(device.Id());
            Diagnostics::Write(" to ");
            Diagnostics::Write(driver.Descriptor.Name);
            Diagnostics::Write("\n");
        }

        m_Phase = Phase::Bound;
        Require(ValidateBindings(devices), "Driver registry invariant failed");
    }

    bool DriverRegistry::ValidateBindings(const Devices::DeviceManager& devices) const noexcept {
        if (m_Phase != Phase::Bound || devices.Count() != m_DeviceCount) return false;
        Uint32 active{};
        for (Uint32 i = 0; i < m_Count; ++i) {
            const auto& driver = m_Drivers[i];
            const bool loaded = driver.State == DriverState::Active;
            if (loaded != driver.Image.IsLoaded() || loaded != driver.IsObjectInitialized()) return false;
            if (loaded) ++active;
        }
        if (active != m_ActiveCount) return false;
        for (Uint32 i = 0; i < m_DeviceCount; ++i) {
            const auto& device = devices.At(i);
            const bool bound = device.State() == Devices::DeviceState::Bound;
            if (bound != (device.Driver() != 0) || bound != m_Resources[i].IsOpen() ||
                bound != device.HasResourceLease() || bound != (device.DriverContext() != 0)) return false;
            if (device.State() == Devices::DeviceState::Binding || device.State() == Devices::DeviceState::ResourcesReady) return false;
            if (bound && (m_Bindings[i] >= m_Count || m_Drivers[m_Bindings[i]].State != DriverState::Active ||
                device.Driver() != m_Drivers[m_Bindings[i]].Id())) return false;
        }
        return true;
    }
}
