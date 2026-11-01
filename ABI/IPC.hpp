#pragma once

namespace Zos::ABI {
    using IpcValue = unsigned long long;

    struct IpcMessage final {
        IpcValue SenderProcessId{};
        IpcValue Type{};
        IpcValue Data[4]{};
    };

    static_assert(sizeof(IpcMessage) == 6 * sizeof(IpcValue));
}