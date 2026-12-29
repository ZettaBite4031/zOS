#include <ABI/Drivers.hpp>

namespace {
    using namespace Zos::ABI;

    [[gnu::used, gnu::section(".zos.driver")]] const DriverDescriptor g_Descriptor{
        .Name = "Edu.sys",
        .Dependency = "Hello.sys",
        .Match = DriverMatch::PciId,
        .VendorId = 0x1234,
        .DeviceId = 0x11E8,
        .Resources = DriverResources::IdlePciEndpoint,
        .DmaPolicy = DriverDmaPolicy::AllowUntranslated,
        .DmaAddressLimit = 0x0FFFFFFF,
    };

    unsigned long long g_Devices[8]{};

    unsigned long long Probe() noexcept { return DriverProbeValue; }

    bool Transfer(const DeviceResources& resources, unsigned int source, unsigned int destination, unsigned int length, unsigned int direction) noexcept {
        void* access = resources.Context;
        unsigned int command{};
        if (!resources.Read(access, 0x98, 4, &command) || (command & 1) != 0 ||
            !resources.Write(access, 0x80, 4, source) || !resources.Write(access, 0x88, 4, destination) ||
            !resources.Write(access, 0x90, 4, length)) return false;

        asm volatile("mfence" ::: "memory");
        const auto start = resources.Milliseconds(access);
        if (!resources.Write(access, 0x98, 4, 1 | direction)) return false;
        do {
            if (!resources.Read(access, 0x98, 4, &command)) return false;
            if ((command & 1) == 0) {
                asm volatile ("mfence" ::: "memory");
                return true;
            }
            asm volatile("pause");
        } while (resources.Milliseconds(access) - start < 5000);
        return false;
    }

    unsigned char Pattern(unsigned long long id, unsigned int index) noexcept {
        return static_cast<unsigned char>((id * 29 + index * 17 + (index >> 8)) ^ 0xA5);
    }

    bool VerifyDMA(const PciDeviceInformation& device, const DeviceResources& resources) noexcept {
        void* access = resources.Context;
        constexpr unsigned int PageSize{ 4096 };
        constexpr unsigned int DeviceBuffer{ 0x40000 };
        constexpr unsigned long long AddressLimit{ 0x0FFFFFFF };
        DmaBuffer buffer{}, other{};
        if (resources.SetBusMaster(access, true) || resources.ReleaseDMA(access) ||
            resources.AllocateDMA(access, 0, AddressLimit, &other) ||
            resources.AllocateDMA(access, 17, AddressLimit, &other) ||
            resources.AllocateDMA(access, 2, PageSize - 1, &other) ||
            resources.AllocateDMA(access, 2, AddressLimit + 1, &other) ||
            !resources.AllocateDMA(access, 2, AddressLimit, &buffer)) return false;

        bool verified = buffer.VirtualBase != nullptr && buffer.Length == 2 * PageSize &&
            buffer.DeviceAddress >= PageSize && buffer.DeviceAddress % PageSize == 0 &&
            buffer.DeviceAddress <= AddressLimit - (2 * PageSize - 1) &&
            !resources.AllocateDMA(access, 1, AddressLimit, &other) && !resources.Release(access);
        if (!verified) {
            resources.ReleaseDMA(access);
            return false;
        }

        auto* bytes = static_cast<volatile unsigned char*>(buffer.VirtualBase);
        for (unsigned int i = 0; i < buffer.Length; i++)
            if (bytes[i] != 0) verified = false;
        for (unsigned int i = 0; i < PageSize; i++) bytes[i] = Pattern(device.ObjectId, i);
        if (!verified || !resources.SetBusMaster(access, true)) {
            resources.ReleaseDMA(access);
            return false;
        }

        const auto source = static_cast<unsigned int>(buffer.DeviceAddress);
        const auto destination = source + PageSize;
        verified = !resources.SetBusMaster(access, true) && !resources.ReleaseDMA(access) && !resources.Release(access);
        // On an incomplete transfer, leave the lease active. The kernel must not free it.
        if (!Transfer(resources, source, DeviceBuffer, PageSize, 0)) return false;
        for (unsigned int i = 0; i < PageSize; i++) bytes[i] = 0;
        if (!Transfer(resources, DeviceBuffer, destination, PageSize, 2)) return false;

        for (unsigned int i = 0; i < PageSize; i++)
            if (bytes[i] != 0 || bytes[PageSize + i] != Pattern(device.ObjectId, i)) verified = false;

        if (!resources.SetBusMaster(access, false)) return false;
        const bool released = resources.ReleaseDMA(access);
        return verified && released && !resources.ReleaseDMA(access) && !resources.SetBusMaster(access, true);
    }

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
        const bool dma = verified && VerifyDMA(*device, *resources);
        const bool released = resources->Release(access);
        if (!verified || !dma || !released || resources->Read(access, 0, 4, &result) || resources->Release(access))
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

    bool RemoveDevice(const PciDeviceInformation* device, unsigned long long context) noexcept {
        if (!ProbeDevice(device, context)) return false;
        g_Devices[context - 1] = 0;
        return true;
    }

    bool DmaIdle(const DeviceResources* resources) noexcept {
        unsigned int command{};
        return resources != nullptr && resources->Read(resources->Context, 0x98, 4, &command) && (command & 1) == 0;
    }

    bool QueryDiagnostic(unsigned long long context, DiagnosticInformation* result) noexcept {
        if (result == nullptr || context == 0 || context > sizeof(g_Devices) / sizeof(g_Devices[0]) ||
            g_Devices[context - 1] == 0) return false;

        result->ObjectId = g_Devices[context - 1];
        result->Flags = DiagnosticRegistersVerified | DiagnosticDmaVerified;
        result->Reserved = 0;
        return true;
    }

    DeviceDiagnosticQuery volatile g_QueryDiagnostic{ &QueryDiagnostic };

    bool DescribeDevice(const PciDeviceInformation* device, unsigned long long context, DeviceInterfaceSet* interfaces) noexcept {
        if (interfaces == nullptr || !ProbeDevice(device, context)) return false;
        interfaces->Entries[0].Header.Type = DeviceInterfaceType::Diagnostic;
        interfaces->Entries[0].Header.Version = DiagnosticInterfaceVersion;
        interfaces->Entries[0].Header.Size = sizeof(DeviceInterface);
        interfaces->Entries[0].Diagnostic.Query = g_QueryDiagnostic;
        interfaces->Count = 1;
        return true;
    }

    DriverProbe volatile g_Probe{ &Probe };
    DriverAddDevice volatile g_AddDevice{ &AddDevice };
    DriverProbeDevice volatile g_ProbeDevice{ &ProbeDevice };
    DriverDescribeDevice volatile g_DescribeDevice{ &DescribeDevice };
    DriverRemoveDevice volatile g_RemoveDevice{ &RemoveDevice };
    DriverDmaIdle volatile g_DmaIdle{ &DmaIdle };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    using namespace Zos::ABI;

    if (context == nullptr || interface == nullptr || context->Size != sizeof(DriverContext) ||
        context->AbiVersion != DriverAbiVersion || context->Log == nullptr ||
        !context->Log("[zOS/Edu] Driver entry reached.\n")) return DriverStatus::Rejected;

    interface->Size = sizeof(DriverInterface);
    interface->AbiVersion = DriverAbiVersion;
    interface->Probe = g_Probe;
    interface->AddDevice = g_AddDevice;
    interface->ProbeDevice = g_ProbeDevice;
    interface->DescribeDevice = g_DescribeDevice;
    interface->RemoveDevice = g_RemoveDevice;
    interface->DmaIdle = g_DmaIdle;

    return DriverStatus::Success;
}
