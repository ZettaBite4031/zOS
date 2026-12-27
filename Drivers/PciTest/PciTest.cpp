#include <ABI/Drivers.hpp>

namespace {
    using namespace Zos::ABI;

    [[gnu::used, gnu::section(".zos.driver")]] const DriverDescriptor g_Descriptor{
        .Name = "PciTest.sys",
        .Match = DriverMatch::PciId,
        .VendorId = 0x1B36,
        .DeviceId = 0x0005,
    };

    unsigned long long Probe() noexcept { return DriverProbeValue; }

    DriverStatus AddDevice(const PciDeviceInformation* device, unsigned long long* context) noexcept {
        if (device == nullptr || context == nullptr || device->ObjectId == 0 ||
            device->VendorId != 0x1B36 || device->DeviceId != 0x0005 || device->HeaderType != 0 ||
            (device->Bars[2] & 7) != 4) return DriverStatus::Rejected;
        *context = device->ObjectId;
        return DriverStatus::Success;
    }

    bool ProbeDevice(const PciDeviceInformation* device, unsigned long long context) noexcept {
        return device != nullptr && context != 0 && device->ObjectId == context && (device->Bars[2] & 7) == 4;
    }

    DriverProbe volatile g_Probe{ &Probe };
    DriverAddDevice volatile g_AddDevice{ &AddDevice };
    DriverProbeDevice volatile g_ProbeDevice{ &ProbeDevice };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    using namespace Zos::ABI;

    if (context == nullptr || interface == nullptr || context->Size != sizeof(DriverContext) ||
        context->AbiVersion != DriverAbiVersion || context->Log == nullptr ||
        !context->Log("[zOS/PciTest] Driver entry reached.\n")) return DriverStatus::Rejected;

    *interface = { .Probe = g_Probe, .AddDevice = g_AddDevice, .ProbeDevice = g_ProbeDevice };
    return DriverStatus::Success;
}
