#include <Kernel/Devices/Lifecycle.hpp>
#include <Kernel/Drivers/BindingTransaction.hpp>

#include <cassert>
#include <cstdio>

using namespace Zos::Kernel;
using namespace Zos::Kernel::Devices;
using namespace Zos::Kernel::Drivers;

namespace {
    void Lifecycle() {
        DeviceLifecycle device;
        int owner{}, foreign{};
        assert(device.State() == DeviceState::Discovered && device.Failure() == DeviceFailure::None);
        assert(!device.Claim(&owner) && !device.BeginBinding() && !device.Publish());
        assert(device.Prepare() && !device.Prepare());
        assert(device.Claim(&owner) && !device.Claim(&foreign) && !device.Release(&foreign));
        assert(!device.BeginBinding() && !device.Fail(DeviceFailure::ResourceLease));
        assert(device.Release(&owner) && !device.Release(&owner));
        assert(device.BeginBinding() && !device.Publish() && device.Claim(&owner));
        assert(!device.Fail(DeviceFailure::ProbeRejected));
        assert(device.Release(&owner) && device.Fail(DeviceFailure::ProbeRejected));
        assert(device.State() == DeviceState::Failed && device.Failure() == DeviceFailure::ProbeRejected &&
            !device.ResourcesReady() && !device.HasLease());
        assert(!device.Prepare() && !device.BeginBinding() && !device.Claim(&owner) && !device.Fail(DeviceFailure::AddRejected));

        DeviceLifecycle bound;
        assert(bound.Prepare() && bound.BeginBinding() && bound.Claim(&owner) && bound.Publish());
        assert(bound.State() == DeviceState::Bound && bound.ResourcesReady() && bound.HasLease() &&
            !bound.Release(&owner) && !bound.Publish() && !bound.Fail(DeviceFailure::AddRejected));
    }

    enum class Reject { None, Add, Probe, Publish, Context, Remove, Close };
    void Transaction(Reject rejected, bool safe, DeviceFailure failure, unsigned calls) {
        unsigned sequence{};
        const auto result = BindTransaction(
            [&](Uint64& context) noexcept {
                sequence = 1;
                if (rejected == Reject::Add || rejected == Reject::Close) return false;
                if (rejected != Reject::Context) context = 42;
                return true;
            },
            [&](Uint64 context) noexcept {
                assert(sequence == 1 && context == 42);
                sequence = 12;
                return rejected != Reject::Probe && rejected != Reject::Remove;
            },
            [&](Uint64 context) noexcept {
                assert(sequence == 12 && context == 42);
                sequence = 123;
                return rejected != Reject::Publish;
            },
            [&](Uint64 context) noexcept {
                assert((sequence == 12 || sequence == 123) && context == 42);
                sequence = sequence * 10 + 4;
                return rejected != Reject::Remove;
            },
            [&]() noexcept {
                assert(sequence == 1 || sequence == 124 || sequence == 1234);
                sequence = sequence * 10 + 5;
                return rejected != Reject::Close;
            });
        assert(result.Safe == safe && result.Failure == failure && sequence == calls);
    }
}

int main() {
    Lifecycle();
    Transaction(Reject::None, true, DeviceFailure::None, 123);
    Transaction(Reject::Add, true, DeviceFailure::AddRejected, 15);
    Transaction(Reject::Probe, true, DeviceFailure::ProbeRejected, 1245);
    Transaction(Reject::Publish, true, DeviceFailure::InterfaceRejected, 12345);
    Transaction(Reject::Context, false, DeviceFailure::AddRejected, 1);
    Transaction(Reject::Remove, false, DeviceFailure::ProbeRejected, 124);
    Transaction(Reject::Close, false, DeviceFailure::AddRejected, 15);
    std::puts("Device state transitions, exclusive lease lifetime, and binding rollback ordering verified.");
}
