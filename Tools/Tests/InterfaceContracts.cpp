#include <Kernel/Devices/Interfaces.hpp>

#include <cassert>
#include <cstdio>

namespace {
    using namespace Zos::ABI;
    using namespace Zos::Kernel::Devices;

    bool Query(unsigned long long context, DiagnosticInformation* output) noexcept {
        if (context == 0) return false;
        *output = { context, DiagnosticRegistersVerified, 0 };
        return true;
    }

    bool ForeignQuery(unsigned long long, DiagnosticInformation* output) noexcept {
        *output = { 99, 0, 0 };
        return true;
    }

    bool InvalidResult(unsigned long long context, DiagnosticInformation* output) noexcept {
        *output = { context, 0x80000000, 1 };
        return true;
    }
}

int main() {
    const auto executable = [](DeviceDiagnosticQuery query) noexcept { return query == &Query; };
    DeviceInterfaceSet valid{};
    assert(ValidateInterfaces(valid, executable));
    valid.Count = 1;
    valid.Entries[0] = { { DeviceInterfaceType::Diagnostic, DiagnosticInterfaceVersion, sizeof(DeviceInterface) }, { &Query } };
    assert(ValidateInterfaces(valid, executable));

    auto invalid = valid;
    invalid.Count = MaximumDeviceInterfaces + 1;
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Reserved = 1;
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Count = 2;
    invalid.Entries[1] = invalid.Entries[0];
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Entries[0].Header.Type = DeviceInterfaceType::BlockDevice;
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Entries[0].Header.Version++;
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Entries[0].Header.Size--;
    assert(!ValidateInterfaces(invalid, executable));
    invalid = valid;
    invalid.Entries[0].Diagnostic.Query = nullptr;
    assert(!ValidateInterfaces(invalid, executable));
    invalid.Entries[0].Diagnostic.Query = &ForeignQuery;
    assert(!ValidateInterfaces(invalid, executable));

    const DeviceInterface* result{};
    assert(FindInterface(valid, DeviceInterfaceType::Diagnostic, 1, result) == InterfaceError::Success && result == &valid.Entries[0]);
    DiagnosticInformation information{};
    assert(QueryDiagnostic(*result, 12, 12, information) == InterfaceError::Success && information.ObjectId == 12);
    assert(QueryDiagnostic(*result, 13, 13, information) == InterfaceError::Success && information.ObjectId == 13);
    assert(QueryDiagnostic(*result, 12, 13, information) == InterfaceError::OperationFailed && information.ObjectId == 0);
    assert(QueryDiagnostic(*result, 12, 0, information) == InterfaceError::OperationFailed && information.ObjectId == 0);
    auto bad_result = *result;
    bad_result.Diagnostic.Query = &InvalidResult;
    assert(QueryDiagnostic(bad_result, 12, 12, information) == InterfaceError::OperationFailed && information.Flags == 0);
    assert(FindInterface(valid, DeviceInterfaceType::Diagnostic, 2, result) == InterfaceError::IncompatibleVersion && result == nullptr);
    assert(FindInterface(valid, DeviceInterfaceType::NetworkAdapter, 1, result) == InterfaceError::NotSupported && result == nullptr);
    assert(FindInterface({}, DeviceInterfaceType::Diagnostic, 1, result) == InterfaceError::NotSupported && result == nullptr);

    std::puts("Device interface declarations, version lookup, callback ownership, and instance dispatch verified.");
}
