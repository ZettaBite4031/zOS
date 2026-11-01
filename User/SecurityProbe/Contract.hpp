#pragma once

#include <ABI/Services.hpp>

namespace Zos::User::SecurityProbe {
    using Uint64 = unsigned long long;
    inline constexpr Uint64 StateAddress{ 0x0000000040010000ULL };
    inline constexpr Uint64 StackBaseAddress{ 0x0000000070001000ULL };
    inline constexpr Uint64 StackPageCount{ 4 };
    inline constexpr Uint64 MessageType{ 0x53454350524F4245ULL };
    inline constexpr Uint64 SpoofedIdentity{ 0x1000 };
    inline constexpr Uint64 CompletionMarker{ 0x5345435552453236ULL };
    inline constexpr int TestExitStatus{ 26 };
    enum class Mode : Uint64 { General = 0, DivideFault = 1, FloatingPeer = 2, AvxFault = 3, ProtectionKeyFault = 4 };

    struct State final {
        // Manager startup writes exactly this prefix when run as a service.
        ABI::ServiceBootstrap Bootstrap{};
        Mode ProbeMode{};
        Uint64 FloatingSeed{};
        Uint64 FloatingReady{};
        Uint64 FloatingResume{};
        Uint64 FloatingVector[2]{};
        Uint64 FloatingInteger{};
        Uint64 SendOnlyPort{};
        Uint64 ReadOnlySection{};
        Uint64 ExitGate{};
        Uint64 ObservedKind{};
        Uint64 ObservedPrincipal{};
        Uint64 ObservedInstance{};
        Uint64 ObservedPrivileges{};
        Uint64 OpenedHandles{};
        Uint64 PeakViews{};
        Uint64 PageBudgetRejected{};
        Uint64 Waiting{};
        Uint64 Passed{};
        Uint64 Marker{};
    };
    static_assert(sizeof(State) < 4096);
}
