#pragma once

namespace Zos::User::ServiceClient {
    using Uint64 = unsigned long long;

    inline constexpr Uint64 StateAddress{ 0x0000000040010000ULL };

    inline constexpr Uint64 StackBaseAddress{ 0x0000000070001000ULL };
    inline constexpr Uint64 StackPageCount{ 4 };

    inline constexpr Uint64 ProbeValue{ 0x123456789ABCDEF0ULL };
    inline constexpr Uint64 ProbeTag{ 0x434C49454E543235ULL };

    inline constexpr Uint64 CompletionMarker{ 0x5A4F535356433235ULL };

    inline constexpr int TestExitStatus{ 25 };

    struct State final {
        Uint64 RequestPortHandle{};
        Uint64 ReplyPortHandle{};

        Uint64 ExpectedServiceId{};
        Uint64 ExpectedServiceProcessId{};

        Uint64 ProcessId{};
        Uint64 ReplySenderProcessId{};
        Uint64 Result{};
        Uint64 EchoedTag{};

        Uint64 Completed{};
        Uint64 Marker{};
        Uint64 ExpectClosure{};
        Uint64 ClosureObserved{};
    };

    static_assert(sizeof(State) == 12 * sizeof(Uint64));
}
