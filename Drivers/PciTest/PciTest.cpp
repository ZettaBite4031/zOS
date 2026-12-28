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

    bool ReadHeader32(const DeviceResources& resources, unsigned int offset, unsigned int& value) noexcept {
        value = 0;
        for (unsigned int i = 0; i < 4; i++) {
            unsigned int byte{};
            if (!resources.Read(resources.Context, offset + i, 1, &byte)) return false;
            value |= byte << (i * 8);
        }
        return true;
    }

    DriverStatus AddDevice(const PciDeviceInformation* device, const DeviceResources* resources, unsigned long long* context) noexcept {
        if (device == nullptr || resources == nullptr || context == nullptr || device->ObjectId == 0 ||
            device->VendorId != 0x1B36 || device->DeviceId != 0x0005 || device->HeaderType != 0 ||
            (device->Bars[2] & 7) != 4) return DriverStatus::Rejected;
        
        ResourceInformation mmio{}, port{}, large{}, upper{};
        void* access = resources->Context;
        if (!resources->Query(access, 0, &mmio) || mmio.Type != ResourceType::Memory32 ||
            !resources->Query(access, 1, &port) || port.Type != ResourceType::Port ||
            !resources->Query(access, 2, &large) || large.Type != ResourceType::Memory64 ||
            large.Length != 64 * 1024 * 1024 || resources->Query(access, 3, &upper) ||
            resources->Acquire(access, 1) || resources->Acquire(access, 2) ||
            !resources->Acquire(access, 0)) return DriverStatus::Rejected;

        // Test zero uses the synchronous no-eventfd path.
                unsigned int width{}, offset{}, data{}, before{}, after{};
        DmaBuffer dma{};
        const bool verified = !resources->AllocateDMA(access, 1, 0x0FFFFFFF, &dma) &&
            !resources->SetBusMaster(access, true) && resources->Write(access, 0, 1, 0) &&
            resources->Read(access, 1, 1, &width) && (width == 1 || width == 2 || width == 4) &&
            ReadHeader32(*resources, 4, offset) && ReadHeader32(*resources, 8, data) &&
            ReadHeader32(*resources, 12, before) && before == 0 &&
            offset >= 16 && resources->Write(access, offset, width, data) &&
            ReadHeader32(*resources, 12, after) && after == 1 &&
            !resources->Read(access, mmio.Length, 1, &after);
        const bool released = resources->Release(access);
        if (!verified || !released) return DriverStatus::Rejected;
        
        *context = device->ObjectId;
        return DriverStatus::Success;
    }

    bool ProbeDevice(const PciDeviceInformation* device, unsigned long long context) noexcept {
        return device != nullptr && context != 0 && device->ObjectId == context && (device->Bars[2] & 7) == 4;
    }

    bool QueryDiagnostic(unsigned long long context, DiagnosticInformation* result) noexcept {
        if (result == nullptr || context == 0) return false;
        result->ObjectId = context;
        result->Flags = DiagnosticRegistersVerified;
        result->Reserved = 0;
        return true;
    }

    DeviceDiagnosticQuery volatile g_QueryDiagnostic{ &QueryDiagnostic };

    bool DescribeDevice(const PciDeviceInformation* device, unsigned long long context, DeviceInterfaceSet* interfaces) noexcept {
        if (interfaces == nullptr || !ProbeDevice(device, context)) return false;
        interfaces->Entries[0].Header.Type = DeviceInterfaceType::Diagnostic;
        interfaces->Entries[0].Header.Version = DiagnosticInterfaceVersion;
        interfaces->Entries[0].Header.Size = sizeof(DeviceInterface);
        interfaces->Entries[0].QueryDiagnostic = g_QueryDiagnostic;
        interfaces->Count = 1;
        return true;
    }

    DriverProbe volatile g_Probe{ &Probe };
    DriverAddDevice volatile g_AddDevice{ &AddDevice };
    DriverProbeDevice volatile g_ProbeDevice{ &ProbeDevice };
    DriverDescribeDevice volatile g_DescribeDevice{ &DescribeDevice };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    using namespace Zos::ABI;

    if (context == nullptr || interface == nullptr || context->Size != sizeof(DriverContext) ||
        context->AbiVersion != DriverAbiVersion || context->Log == nullptr ||
        !context->Log("[zOS/PciTest] Driver entry reached.\n")) return DriverStatus::Rejected;

    interface->Size = sizeof(DriverInterface);
    interface->AbiVersion = DriverAbiVersion;
    interface->Probe = g_Probe;
    interface->AddDevice = g_AddDevice;
    interface->ProbeDevice = g_ProbeDevice;
    interface->DescribeDevice = g_DescribeDevice;

    return DriverStatus::Success;
}
