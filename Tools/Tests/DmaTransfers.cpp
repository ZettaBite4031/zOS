#include <Kernel/Devices/Dma.hpp>

#include <cassert>
#include <cstdio>
#include <cstring>

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext*, Zos::ABI::DriverInterface*) noexcept;

namespace {
    using namespace Zos::ABI;
    using namespace Zos::Kernel::Devices;

    struct EduFixture final {
        static constexpr unsigned int PageSize{ 4096 };
        static constexpr unsigned int Address{ 0x0FFFE000 };
        unsigned char Ram[2 * PageSize]{};
        unsigned char Device[PageSize]{};
        unsigned int Source{}, Destination{}, Count{}, Command{}, Liveness{}, Transfers{};
        unsigned long long Time{};
        bool Mapped{}, Allocated{}, Master{}, Timeout{}, Corrupt{};
    };

    DeviceResources Interface(EduFixture& fixture) {
        return {
            .Context = &fixture,
            .Query = [](void*, unsigned int index, ResourceInformation* output) noexcept {
                if (index != 0) return false;
                *output = { 0x81000000, 0x100000, ResourceType::Memory32, 0 };
                return true;
            },
            .Acquire = [](void* context, unsigned int index) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (f.Mapped || index != 0) return false;
                return f.Mapped = true;
            },
            .Read = [](void* context, unsigned long long offset, unsigned int width, unsigned int* value) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Mapped || width != 4) return false;
                switch (offset) {
                case 0: *value = 0x010000ED; break;
                case 4: *value = f.Liveness; break;
                case 0x98: *value = f.Command; break;
                default: return false;
                }
                return true;
            },
            .Write = [](void* context, unsigned long long offset, unsigned int width, unsigned int value) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Mapped || width != 4) return false;
                switch (offset) {
                case 4: f.Liveness = ~value; break;
                case 0x80: f.Source = value; break;
                case 0x88: f.Destination = value; break;
                case 0x90: f.Count = value; break;
                case 0x98:
                    if (!f.Master || f.Count != f.PageSize || (f.Command & 1) != 0) return false;
                    f.Command = value;
                    if (f.Timeout) return true;
                    if (value == 1 && f.Source == f.Address && f.Destination == 0x40000)
                        std::memcpy(f.Device, f.Ram, f.Count);
                    else if (value == 3 && f.Source == 0x40000 && f.Destination == f.Address + f.PageSize) {
                        std::memcpy(f.Ram + f.PageSize, f.Device, f.Count);
                        if (f.Corrupt) f.Ram[f.PageSize] ^= 1;
                    } else return false;
                    f.Transfers++;
                    f.Command &= ~1u;
                    break;
                default: return false;
                }
                return true;
            },
            .Release = [](void* context) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Mapped || f.Allocated || f.Master) return false;
                f.Mapped = false;
                return true;
            },
            .AllocateDMA = [](void* context, unsigned int pages, unsigned long long limit, DmaBuffer* buffer) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Mapped || f.Allocated || f.Master || limit > 0x0FFFFFFF ||
                    !ValidDmaRequest(pages, limit) || pages != 2 || !ValidDmaSpan(f.Address, sizeof(f.Ram), limit)) return false;
                f.Allocated = true;
                *buffer = { f.Ram, f.Address, sizeof(f.Ram) };
                return true;
            },
            .SetBusMaster = [](void* context, bool enabled) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Mapped || !f.Allocated || f.Master == enabled || (f.Command & 1) != 0) return false;
                f.Master = enabled;
                return true;
            },
            .ReleaseDMA = [](void* context) noexcept {
                auto& f = *static_cast<EduFixture*>(context);
                if (!f.Allocated || f.Master) return false;
                f.Allocated = false;
                std::memset(f.Ram, 0, sizeof(f.Ram));
                return true;
            },
            .Milliseconds = [](void* context) noexcept { return static_cast<EduFixture*>(context)->Time += 1000; },
        };
    }

    void Run(const DriverInterface& driver, EduFixture& fixture, unsigned long long id, bool success) {
        const PciDeviceInformation info{ .ObjectId = id, .VendorId = 0x1234, .DeviceId = 0x11E8 };
        const auto resources = Interface(fixture);
        unsigned long long context{};
        assert((driver.AddDevice(&info, &resources, &context) == DriverStatus::Success) == success);
        DeviceInterfaceSet interfaces{};
        assert(driver.DescribeDevice(&info, context, &interfaces) == success);
        if (success) {
            assert(driver.ProbeDevice(&info, context) && interfaces.Count == 1);
            assert(interfaces.Entries[0].Header.Type == DeviceInterfaceType::Diagnostic &&
                interfaces.Entries[0].Header.Version == DiagnosticInterfaceVersion &&
                interfaces.Entries[0].Header.Size == sizeof(DeviceInterface));
            assert(driver.DmaIdle != nullptr && driver.RemoveDevice != nullptr);
            DiagnosticInformation result{};
            assert(interfaces.Entries[0].Diagnostic.Query(context, &result) && result.ObjectId == id &&
                result.Flags == (DiagnosticRegistersVerified | DiagnosticDmaVerified));
            assert(driver.RemoveDevice(&info, context) && !driver.ProbeDevice(&info, context) &&
                !driver.RemoveDevice(&info, context) && !interfaces.Entries[0].Diagnostic.Query(context, &result));
        } else assert(interfaces.Count == 0);
        if (fixture.Timeout) {
            assert(fixture.Master && fixture.Allocated && fixture.Mapped && (fixture.Command & 1) != 0 && fixture.Transfers == 0);
        } else {
            assert(!fixture.Master && !fixture.Allocated && !fixture.Mapped && fixture.Transfers == 2);
        }
    }
}

int main() {
    assert(ValidDmaRequest(1, 8191));
    assert(!ValidDmaRequest(1, 8190));
    assert(ValidDmaRequest(16, 0xFFFFFFFF));
    assert(!ValidDmaRequest(0, 0xFFFFFFFF));
    assert(!ValidDmaRequest(17, 0xFFFFFFFF));
    assert(!ValidDmaRequest(1, 0x100000000ULL));
    assert(ValidDmaSpan(0x0FFFE000, 8192, 0x0FFFFFFF));
    assert(!ValidDmaSpan(0x0FFFE000, 8192, 0x0FFFFFFE));
    assert(!ValidDmaSpan(0x0FFFF000, 8192, 0x0FFFFFFF));
    assert(!ValidDmaSpan(0x1001, 4096, 0xFFFFFFFF));
    assert(!ValidDmaSpan(0, 4096, 0xFFFFFFFF));
    assert(!ValidDmaSpan(0x1000, 0, 0xFFFFFFFF));
    assert(!ValidDmaSpan(~0ULL - 4095, 8192, ~0ULL));

    DriverContext context{ .Log = [](const char*) noexcept { return true; } };
    DriverInterface driver{};
    assert(::DriverEntry(&context, &driver) == DriverStatus::Success);
    EduFixture first{}, second{}, corrupt{}, timeout{};
    Run(driver, first, 3, true);
    Run(driver, second, 8, true);
    corrupt.Corrupt = true;
    Run(driver, corrupt, 9, false);
    timeout.Timeout = true;
    Run(driver, timeout, 10, false);
    std::puts("DMA ranges, EDU round trip, corruption detection, and timeout ownership verified.");
}
