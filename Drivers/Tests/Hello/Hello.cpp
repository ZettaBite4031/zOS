#include <ABI/Drivers.hpp>

namespace {
    using namespace Zos::ABI;

    [[gnu::used, gnu::section(".zos.driver")]] const DriverDescriptor g_Descriptor{ .Name = "Hello.sys" };

    unsigned long long Probe() noexcept {
        return DriverProbeValue;
    }

    DriverProbe volatile g_Probe{ &Probe };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    using namespace Zos::ABI;

    if (context == nullptr || interface == nullptr || context->Size != sizeof(DriverContext) ||
        context->AbiVersion != DriverAbiVersion || context->Log == nullptr)
        return DriverStatus::Rejected;

    if (!context->Log("[zOS/Hello] Driver entry reached.\n"))
        return DriverStatus::Rejected;

    interface->Size = sizeof(DriverInterface);
    interface->AbiVersion = DriverAbiVersion;
    interface->Probe = g_Probe;
    interface->AddDevice = nullptr;
    interface->ProbeDevice = nullptr;
    interface->DescribeDevice = nullptr;
    interface->RemoveDevice = nullptr;
    interface->DmaIdle = nullptr;

    return DriverStatus::Success;
}
