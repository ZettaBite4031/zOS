#pragma once

#include <ABI/Security.hpp>
#include <ABI/SystemCalls.hpp>

namespace Zos::ABI {
    using IpcValue = unsigned long long;

    // Non-success never transfers a message. Existing bool wrappers remain false.
    enum class IpcStatus : SystemCallNumber {
        Success = 0,
        Closed = 1,
        Cancelled = 2,
        Failed = InvalidSystemCallResult,
    };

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
