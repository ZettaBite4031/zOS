#include <ABI/Drivers.hpp>

namespace {
    using namespace Zos::ABI;

    [[gnu::used, gnu::section(".zos.driver")]] const DriverDescriptor g_Descriptor{ .Name = "Unused.sys" };

    DriverStatus Reject(const DriverContext*, DriverInterface*) noexcept {
        return DriverStatus::Rejected;
    }

    DriverEntry volatile g_Reject{ &Reject };
}

extern "C" Zos::ABI::DriverStatus DriverEntry(const Zos::ABI::DriverContext* context, Zos::ABI::DriverInterface* interface) noexcept {
    return g_Reject(context, interface);
}
