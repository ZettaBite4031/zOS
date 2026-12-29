#pragma once

#include <Kernel/Devices/Lifecycle.hpp>

namespace Zos::Kernel::Drivers {
    struct BindingResult final {
        Devices::DeviceFailure Failure{Devices::DeviceFailure::None};
        bool Safe{true};
    };

    // All operations are serialized. The lease is already open. Publication
    // is the last fallible operation, and must leave the device unchanged on
    // rejection. A rejected Add owns no private context; a successful Add
    // must be undone before the lease is closed. Unsafe cleanup is fatal at
    // the real caller, never an opportunity to recycle backing.
    template<typename Add, typename Probe, typename Publish, typename Remove, typename Close>
    [[nodiscard]] BindingResult BindTransaction(Add add, Probe probe, Publish publish, Remove remove, Close close) noexcept {
        using Devices::DeviceFailure;
        Uint64 context{};
        const bool added = add(context);
        if (added != (context != 0)) return {DeviceFailure::AddRejected, false};
        DeviceFailure failure = DeviceFailure::None;
        if (!added) failure = DeviceFailure::AddRejected;
        else if (!probe(context)) failure = DeviceFailure::ProbeRejected;
        else if (!publish(context)) failure = DeviceFailure::InterfaceRejected;
        if (failure == DeviceFailure::None) return {};
        if (added && !remove(context)) return {failure, false};
        return {failure, close()};
    }
}
