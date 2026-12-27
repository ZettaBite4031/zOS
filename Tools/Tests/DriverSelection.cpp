#include <Kernel/Modules/DriverSelection.hpp>

#include <cassert>
#include <cstdio>

int main() {
    using namespace Zos::ABI;
    using namespace Zos::Kernel::Modules;

    DriverDescriptor dependency{ .Name = "Hello.sys" };
    DriverDescriptor exact{ .Name = "Edu.sys", .Dependency = "Hello.sys", .Match = DriverMatch::PciId,
        .VendorId = 0x1234, .DeviceId = 0x11E8 };
    DriverDescriptor fallback{ .Name = "Fallback.sys", .Match = DriverMatch::PciClass,
        .Class = 0xFF };
    DriverDescriptor other{ .Name = "Other.sys", .Match = DriverMatch::PciId,
        .VendorId = 0x4321, .DeviceId = 0x11E8 };
    const DriverDescriptor* descriptors[]{ &fallback, &exact, &dependency, &other };
    PciDeviceInformation device{ .VendorId = 0x1234, .DeviceId = 0x11E8, .Class = 0xFF };
    assert(SelectDriver(descriptors, 4, device) == 1);
    device.DeviceId++;
    assert(SelectDriver(descriptors, 4, device) == 0);
    device.Class = 0;
    assert(SelectDriver(descriptors, 4, device) == NoDriver);
    device.DeviceId--;
    other.VendorId = 0x1234;
    assert(SelectDriver(descriptors, 4, device) == AmbiguousDriver);
    other = { .Name = "Other.sys", .Match = DriverMatch::PciClass, .Class = 0xFF };
    device.Class = 0xFF;
    assert(SelectDriver(descriptors, 4, device) == 1);
    device.DeviceId++;
    assert(SelectDriver(descriptors, 4, device) == AmbiguousDriver);

    bool selected[]{ false, true, false, false };
    DriverPlan plan{};
    assert(PlanDrivers(descriptors, 4, selected, plan));
    assert(plan.Count == 2 && plan.Order[0] == 2 && plan.Order[1] == 1);
    dependency.Dependency[0] = 'X';
    assert(!PlanDrivers(descriptors, 4, selected, plan));
    dependency = { .Name = "Hello.sys", .Dependency = "Edu.sys" };
    assert(!PlanDrivers(descriptors, 4, selected, plan));
    dependency = { .Name = "Hello.sys" };
    selected[1] = false;
    assert(PlanDrivers(descriptors, 4, selected, plan) && plan.Count == 0);
    selected[1] = true;
    other = { .Name = "Edu.sys" };
    assert(!PlanDrivers(descriptors, 4, selected, plan));
    const DriverDescriptor* empty[]{ nullptr };
    bool none[]{ false };
    assert(PlanDrivers(empty, 0, none, plan) && plan.Count == 0);
    std::puts("Driver matching and dependency planning verified.");
}
