#include <ABI/Drivers.hpp>

#include <cassert>
#include <cstdio>

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext*, Zos::ABI::DriverInterface*) noexcept;

namespace {
    using namespace Zos::ABI;
    struct Fixture {
        bool Mapped{};
        unsigned char Registers[32]{};
    };

    DeviceResources MakeResources(Fixture& fixture) {
        fixture.Registers[1] = 4;
        fixture.Registers[4] = 16;
        fixture.Registers[8] = 0xA5;
        return {
            .Context = &fixture,
            .Query = [](void*, unsigned int index, ResourceInformation* out) noexcept {
                if (index == 0) *out = {0x80000000, 4096, ResourceType::Memory32, 0};
                else if (index == 1) *out = {0x1000, 16, ResourceType::Port, 0};
                else if (index == 2) *out = {0x100000000, 64 * 1024 * 1024, ResourceType::Memory64, 0};
                else return false;
                return true;
            },
            .Acquire = [](void* ptr, unsigned int index) noexcept {
                auto& f = *static_cast<Fixture*>(ptr);
                if (index != 0 || f.Mapped) return false;
                return f.Mapped = true;
            },
            .Read = [](void* ptr, unsigned long long offset, unsigned int width, unsigned int* out) noexcept {
                auto& f = *static_cast<Fixture*>(ptr);
                if (!f.Mapped || width != 1 || offset >= sizeof(f.Registers)) return false;
                *out = f.Registers[offset];
                return true;
            },
            .Write = [](void* ptr, unsigned long long offset, unsigned int width, unsigned int value) noexcept {
                auto& f = *static_cast<Fixture*>(ptr);
                if (!f.Mapped) return false;
                if (offset == 0 && width == 1 && value == 0) return true;
                if (offset != 16 || width != 4 || value != 0xA5) return false;
                ++f.Registers[12];
                return true;
            },
            .Release = [](void* ptr) noexcept {
                auto& f = *static_cast<Fixture*>(ptr);
                if (!f.Mapped) return false;
                f.Mapped = false;
                return true;
            },
            .AllocateDMA = [](void*, unsigned int, unsigned long long, DmaBuffer*) noexcept { return false; },
            .SetBusMaster = [](void*, bool) noexcept { return false; },
        };
    }
}

int main() {
    DriverContext entry_context{.Log = [](const char*) noexcept { return true; }};
    DriverInterface driver{};
    assert(::DriverEntry(&entry_context, &driver) == DriverStatus::Success);
    PciDeviceInformation device{.ObjectId = 43, .VendorId = 0x1B36, .DeviceId = 0x0005};
    device.Bars[2] = 4;
    Fixture fixture{};
    const auto resources = MakeResources(fixture);
    unsigned long long context{};
    assert(driver.AddDevice(&device, &resources, &context) == DriverStatus::Success && context != 0);
    assert(fixture.Mapped && driver.ProbeDevice(&device, context));
    DeviceInterfaceSet set{};
    assert(driver.DescribeDevice(&device, context, &set) && set.Count == 1);
    const auto query = set.Entries[0].Diagnostic.Query;
    DiagnosticInformation result{};
    assert(query(context, &result) && result.ObjectId == device.ObjectId);
    fixture.Registers[12] = 0;
    assert(!query(context, &result)); // diagnostic actually reads the retained BAR
    fixture.Registers[12] = 1;
    assert(query(context, &result));
    assert(driver.RemoveDevice(&device, context) && !query(context, &result) && !driver.ProbeDevice(&device, context));
    // Driver-side context is gone. Owner controls the final resource revocation.
    assert(fixture.Mapped && resources.Release(resources.Context) && !fixture.Mapped);
    std::puts("Persistent PCI resource access and device-context teardown verified.");
}
