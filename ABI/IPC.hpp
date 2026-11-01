#pragma once

#include <ABI/Security.hpp>

namespace Zos::ABI {
    using IpcValue = unsigned long long;

    struct IpcMessage final {
        IpcValue SenderProcessId{};
        IpcValue Type{};
        IpcValue Data[4]{};
        IpcValue SenderInstanceId{};
        PrincipalKind SenderPrincipalKind{};
        IpcValue SenderPrincipalId{};
    };

    static_assert(sizeof(IpcMessage) == 9 * sizeof(IpcValue));
}
