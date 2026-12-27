#include <ABI/Drivers.hpp>

namespace {
    using namespace Zos::ABI;

    [[gnu::used, gnu::section(".zos.driver")]] const DriverDescriptor g_Descriptor{
        .Name = "Edu.sys",
        .Dependency = "Hello.sys",
        .Match = DriverMatch::PciId,
        .VendorId = 0x1234,
        .DeviceId = 0x11E8,
    };

    unsigned long long g_Devices[8]{};
    
    unsigned long long Probe() noexcept { return DriverProbeValue; }

    DriverStatus AddDevice(const PciDeviceInformation* device, const DeviceResources* resources, unsigned long long* context) noexcept {
        if (device == nullptr || resources == nullptr || context == nullptr || device->ObjectId == 0 ||
            device->VendorId != 0x1234 || device->DeviceId != 0x11E8 || device->HeaderType != 0 ||
            (device->Bars[0] & 1) != 0) return DriverStatus::Rejected;

        ResourceInformation bar{};
        void* access = resources->Context;
        if (!resources->Query(access, 0, &bar) || bar.Type != ResourceType::Memory32 ||
            bar.Length != 1024 * 1024 || !resources->Acquire(access, 0)) return DriverStatus::Rejected;

        unsigned int identification{}, result{};
        const unsigned int pattern = 0x12345678 ^ static_cast<unsigned int>(device->ObjectId);
        const bool verified = !resources->Acquire(access, 0) &&
            resources->Read(access, 0, 4, &identification) && (identification & 0xFFFF) == 0x00ED &&
            resources->Write(access, 4, 4, pattern) && resources->Read(access, 4, 4, &result) && result == ~pattern &&
            !resources->Read(access, bar.Length, 4, &result) &&
            !resources->Write(access, 1, 4, pattern);
        const bool released = resources->Release(access);
        if (!verified || !released || resources->Read(access, 0, 4, &result) || resources->Release(access))
            return DriverStatus::Rejected;
            
        for (auto id : g_Devices)
            if (id == device->ObjectId) return DriverStatus::Rejected;
        for (unsigned int i = 0; i < sizeof(g_Devices) / sizeof(g_Devices[0]); i++) {
            if (g_Devices[i] != 0) continue;
            g_Devices[i] = device->ObjectId;
            *context = i + 1;
            return DriverStatus::Success;
        }
        return DriverStatus::Rejected;
    }

    bool ProbeDevice(const PciDeviceInformation* device, unsigned long long context) noexcept {
        return device != nullptr && device->ObjectId != 0 && context != 0 &&
            context <= sizeof(g_Devices) / sizeof(g_Devices[0]) && g_Devices[context - 1] == device->ObjectId;
    }

    DriverProbe volatile g_Probe{ &Probe };
    DriverAddDevice volatile g_AddDevice{ &AddDevice };
    DriverProbeDevice volatile g_ProbeDevice{ &ProbeDevice };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    using namespace Zos::ABI;

    if (context == nullptr || interface == nullptr || context->Size != sizeof(DriverContext) ||
        context->AbiVersion != DriverAbiVersion || context->Log == nullptr ||
        !context->Log("[zOS/Edu] Driver entry reached.\n")) return DriverStatus::Rejected;

    *interface = { .Probe = g_Probe, .AddDevice = g_AddDevice, .ProbeDevice = g_ProbeDevice };
    return DriverStatus::Success;
}
