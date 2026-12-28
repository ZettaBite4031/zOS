#include <Kernel/Devices/Device.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

namespace Zos::Kernel::Tests::Integration {
    namespace {
        using namespace Devices;
        using namespace Memory;

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("Interfaces", reason);
        }
    }

    void VerifyDeviceInterfaces(const DeviceManager& devices) noexcept {
        using namespace ABI;
        const DeviceInterface* entry{};
        DiagnosticInformation information{};
        Require(devices.QueryInterface(0, DeviceInterfaceType::Diagnostic, DiagnosticInterfaceVersion, entry) == InterfaceError::DeviceNotFound &&
            entry == nullptr && devices.QueryDiagnostic(0, information) == InterfaceError::DeviceNotFound, "Unknown device exposed an interface");

        Uint32 published{}, edu{}, pci_test{};
        for (Uint32 i = 0; i < devices.Count(); i++) {
            const auto& device = devices.At(i);
            const auto id = device.Id();
            const auto error = devices.QueryInterface(id, DeviceInterfaceType::Diagnostic, DiagnosticInterfaceVersion, entry);
            if (device.Driver() == 0) {
                Require(error == InterfaceError::NotBound && entry == nullptr &&
                    devices.QueryDiagnostic(id, information) == InterfaceError::NotBound && information.ObjectId == 0, "Unbound device exposed an interface");
                continue;
            }

            Require(error == InterfaceError::Success && entry != nullptr &&
                devices.QueryDiagnostic(id, information) == InterfaceError::Success && information.ObjectId == id,
                "Diagnostic interface dispatch failed");
            published++;

            const auto& pci = device.Information();
            if (pci.VendorId == 0x1234 && pci.DeviceId == 0x11E8) {
                Require(information.Flags == (DiagnosticRegistersVerified | DiagnosticDmaVerified), "EDU diagnostic result invalid");
                edu++;
            } else if (pci.VendorId == 0x1B36 && pci.DeviceId == 0x0005) {
                Require(information.Flags == DiagnosticRegistersVerified, "PCI diagnostic result invalid");
                pci_test++;
            } else Require(false, "Unexpected diagnostic provider");

            Require(devices.QueryInterface(id, DeviceInterfaceType::Diagnostic, DiagnosticInterfaceVersion + 1, entry) == InterfaceError::IncompatibleVersion &&
                entry == nullptr && devices.QueryInterface(id, DeviceInterfaceType::BlockDevice, 1, entry) == InterfaceError::NotSupported &&
                entry == nullptr && devices.QueryInterface(id, DeviceInterfaceType::NetworkAdapter, 1, entry) == InterfaceError::NotSupported &&
                entry == nullptr && devices.QueryInterface(id, DeviceInterfaceType::GraphicsAdapter, 1, entry) == InterfaceError::NotSupported &&
                entry == nullptr, "Unsupported device interface was resolved");

            Require(devices.QueryDiagnostic(id, information) == InterfaceError::Success && information.ObjectId == id,
                "Rejected interface lookup modified device binding");
        }
        Require(published == 3 && edu == 2 && pci_test == 1, "Unexpected diagnostic interface topology");
        Diagnostics::Write("[zOS/Step32] Device interface publication, versioning, and dispatch verified.\n");
    }
}
