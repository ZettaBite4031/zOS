#pragma once

#include <ABI/IPC.hpp>

namespace Zos::ABI {
    using ServiceId = unsigned long long;

    inline constexpr ServiceId InvalidServiceId{ 0 };

    inline constexpr IpcValue ServiceReadyMessage{ 0x5352565245414459ULL };
    inline constexpr IpcValue ServiceBootstrapAddress{ 0x0000000040010000ULL };

    struct ServiceBootstrap final {
        ServiceId Service{};
        IpcValue SupervisorPort{};
        IpcValue RequestPort{};
        IpcValue ReplyPort{};
        IpcValue StartupData{};
    };

    static_assert(sizeof(ServiceBootstrap) == 5 * sizeof(IpcValue));
}
