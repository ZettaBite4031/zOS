#include <Kernel/Modules/DriverRegistry.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Devices/Resources.hpp>

#if ZOS_INTEGRATION_TESTS
namespace Zos::Kernel::Tests::Integration {
    void VerifyDmaIsolation(Memory::State&, const Devices::DeviceManager&, const Time::MonotonicClock&, Platform::IOMMU::Remapper&) noexcept;
}
#endif

namespace Zos::Kernel::Modules {
    namespace {
        using namespace Memory;

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("Drivers", reason);
        }
    }

    void DriverRegistry::Initialize(State& memory, Devices::DeviceManager& devices, const ::Zos::Boot::BootPackage& package, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Require(!m_Initialized && memory.KernelPageMap.IsActive() && package.Count() <= MaximumDrivers, "Invalid driver registery state");

        const ABI::DriverDescriptor* descriptors[MaximumDrivers]{};
        Executables::ExecutableImageView images[MaximumDrivers]{};
        bool selected[MaximumDrivers]{};
        Uint32 bindings[Devices::DeviceManager::MaximumDevices]{};
        for (Uint32 i = 0; i < package.Count(); i++) {
            const auto image = package.Image(i);
            images[i] = { image.Data, image.Size };
            descriptors[i] = DriverImage::InspectDescriptor(images[i]);
            Require(descriptors[i] != nullptr && EqualDriverName(descriptors[i]->Name, package.Name(i)),
                "Invalid boot driver descriptor or package name.");
        }

        for (Uint32 i = 0; i < devices.Count(); i++) {
            bindings[i] = SelectDriver(descriptors, package.Count(), devices.At(i).Information());
            Require(bindings[i] != AmbiguousDriver, "Ambiguous driver match.");
            if (bindings[i] != NoDriver) selected[bindings[i]] = true;
        }

        DriverPlan plan{};
        Require(PlanDrivers(descriptors, package.Count(), selected, plan), "Invalid driver dependency graph.");
        Uint32 loaded[MaximumDrivers]{};
        for (Uint32 i = 0; i < plan.Count; i++) {
            const Uint32 index = plan.Order[i];
            auto& driver = m_Drivers[m_Count];
            driver.Image.Initialize(memory, images[index]);
            Require(driver.Initialize(*descriptors[index]), "Driver object initialization failed.");
            loaded[index] = m_Count++;
            Diagnostics::Write("[zOS/Drivers] Loaded ");
            Diagnostics::Write(driver.Descriptor.Name);
            Diagnostics::Write("\n");
        }

        const auto reserved = memory.MmioAddresses.Statistics().ReservedPages;
        const auto mapped = memory.KernelPageMap.Statistics().MappedPages;
        for (Uint32 i = 0; i < devices.Count(); i++) {
            if (bindings[i] == NoDriver) continue;
            Require(Platform::PCI::DiscoverResources(memory, devices.At(i)), "PCI resource discovery failed");
        }
        Require(Platform::PCI::ValidateResources(memory, devices), "Invalid or overlapping PCI resources");

#if ZOS_INTEGRATION_TESTS
        if (iommu.IsActive()) Tests::Integration::VerifyDmaIsolation(memory, devices, clock, iommu);
#endif

        Uint32 bound{};
        for (Uint32 i = 0; i < devices.Count(); i++) {
            if (bindings[i] == NoDriver) continue;
            auto& driver = m_Drivers[loaded[bindings[i]]];
            auto& device = devices.At(i);
            unsigned long long context{};
            const auto free_pages = memory.Physical.Statistics().FreePages;
            const auto allocated_pages = memory.Physical.Statistics().AllocatedPages;
            Devices::ResourceSession resources{};
            Require(resources.Initialize(memory, device, clock, iommu), "Device resource session failed");
            const auto access = resources.Interface();
            const bool added = driver.Image.AddDevice(device.Information(), access, context);
            Require(resources.Close() && iommu.FaultFree(), "Device resource session or DMA fault");
            Require(memory.Physical.Statistics().FreePages == free_pages &&
                memory.Physical.Statistics().AllocatedPages == allocated_pages, "Device DMA allocation leaked");
            Require(added && driver.Image.ProbeDevice(device.Information(), context), "Device initialization rejected.");
            ABI::DeviceInterfaceSet interfaces{};
#if ZOS_INTEGRATION_TESTS
            interfaces.Count = ABI::MaximumDeviceInterfaces + 1;
            const ABI::DeviceInterface* entry{};
            Require(!device.Bind(driver.Id(), context, interfaces) && device.Driver() == 0 &&
                !driver.Image.DescribeDevice(device.Information(), 0, interfaces) && interfaces.Count == 0 &&
                device.QueryInterface(ABI::DeviceInterfaceType::Diagnostic, ABI::DiagnosticInterfaceVersion, entry) == Devices::InterfaceError::NotBound &&
                entry == nullptr, "Rejected device interface publication changed binding");
#endif
            Require(driver.Image.DescribeDevice(device.Information(), context, interfaces) &&
                device.Bind(driver.Id(), context, interfaces), "Device interface publication rejected.");
#if ZOS_INTEGRATION_TESTS
            Require(!device.Bind(driver.Id(), context, interfaces), "Device interface publication repeated");
#endif
            bound++;
            Diagnostics::Write("[zOS/Devices] Bound device ");
            Diagnostics::WriteDecimal(device.Id());
            Diagnostics::Write(" to ");
            Diagnostics::Write(driver.Descriptor.Name);
            Diagnostics::Write("\n");
        }

        Require(memory.MmioAddresses.Statistics().ReservedPages == reserved &&
            memory.KernelPageMap.Statistics().MappedPages == mapped, "Device resource mappings leaked");

        m_Initialized = true;
        Require(VerifyLoadedProbes(devices), "Driver registery verification failed.");
#if ZOS_INTEGRATION_TESTS
        Uint32 edu{}, pci_test{};
        Objects::ObjectId edu_driver{};
        unsigned long long edu_context{};
        bool bridged{};
        for (Uint32 i = 0; i < devices.Count(); i++) {
            const auto& device = devices.At(i);
            const auto& info = device.Information();
            if (info.VendorId == 0x1234 && info.DeviceId == 0x11E8) {
                Require(device.Driver() != 0 && (edu == 0 || (edu_driver == device.Driver() && edu_context != device.DriverContext())), "EDU instance binding invalid");
                edu_driver = device.Driver();
                edu_context = device.DriverContext();
                Require(device.Parent() == 0 && info.Bus == 0, "EDU requester must reside on the root bus");                edu++;
            }
            if (info.VendorId == 0x1B36 && info.DeviceId == 0x0005) {
                Require(device.Driver() != 0, "PCI test driver is missing.");
                bridged |= device.Parent() != 0 && info.Bus != 0;
                pci_test++;
            }
        }
        Require(m_Count == 3 && edu == 2 && pci_test == 1 && bound == 3 && bridged &&
            devices.Count() > bound && EqualDriverName(m_Drivers[0].Descriptor.Name, "Hello.sys"),
            "Unexpected Full driver topology.");
        Diagnostics::Write("[zOS/Step30] PCI discovery, dependency ordering, and native device binding verified.\n");
        Diagnostics::Write("[zOS/Step31A] PCI resources, device MMIO, and resource release verified.\n");
        Diagnostics::Write("[zOS/Step31B] DMA allocation, bidirectional transfer, and release verified.\n");
        
        if (iommu.IsActive())
            Diagnostics::Write("[zOS/Step31C] Translated DMA, cross-domain denial, and revocation verified.\n");        
#else
        Require(m_Count == 0 && bound == 0 && devices.Count() != 0, "Unexpected Core driver topology");
        Diagnostics::Write("[zOS/Drivers] Core profile: no boot drivers selected.\n");
        for (Uint32 i = 0; i < devices.Count(); i++) {
            ABI::DiagnosticInformation information{};
            Require(devices.QueryDiagnostic(devices.At(i).Id(), information) == Devices::InterfaceError::NotBound &&
                information.ObjectId == 0, "Unexpected Core device interface");
        }
        Diagnostics::Write("[zOS/Devices] Core profile: no device interfaces published.\n");
#endif
    }

    bool DriverRegistry::VerifyLoadedProbes(const Devices::DeviceManager& devices) const noexcept {
        if (!m_Initialized) return false;
        for (Uint32 i = 0; i < m_Count; i++) 
            if (!m_Drivers[i].IsObjectInitialized() || !m_Drivers[i].Image.VerifyLoadedProbe()) return false;

        for (Uint32 i = 0; i < devices.Count(); i++) {
            const auto& device = devices.At(i);
            if (device.Driver() == 0) continue;
            bool verified{};
            for (Uint32 j = 0; j < m_Count; j++) {
                const auto& driver = m_Drivers[j];
                if (driver.Id() != device.Driver()) continue;
                verified = driver.Image.ProbeDevice(device.Information(), device.DriverContext());
                break;
            }
            if (!verified) return false;
        }
        return true;
    }
}
