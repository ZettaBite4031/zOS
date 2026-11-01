#pragma once

#include <ABI/IPC.hpp>

namespace Zos::ABI {
    using ServiceId = unsigned long long;

    inline constexpr ServiceId InvalidServiceId{ 0 };

    inline constexpr IpcValue ServiceReadyMessage{ 0x5352565245414459ULL };
    inline constexpr IpcValue SystemServiceProbeRequest{ 0x53525650524F4245ULL };
    inline constexpr IpcValue SystemServiceProbeReply{ 0x5352565245504C59ULL };
    inline constexpr IpcValue SystemServiceTransformMask{ 0x5A4F535345525632ULL };
    inline constexpr IpcValue ServiceBootstrapAddress{ 0x0000000040010000ULL };
    inline constexpr IpcValue ServiceBootstrapFailureProbe{ 1ULL << 0 };

    struct ServiceBootstrap final {
        ServiceId Service{};
        IpcValue SupervisorPort{};
        IpcValue RequestPort{};
        IpcValue ReplyPort{};
        IpcValue Flags{};
    };

    static_assert(sizeof(ServiceBootstrap) == 5 * sizeof(IpcValue));
}
