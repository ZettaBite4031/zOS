#pragma once

namespace Zos::User::IPCTest {
    using Uint64 = unsigned long long;

    inline constexpr Uint64 StateAddress{ 0x0000000040010000ULL };

    inline constexpr Uint64 StackGuardAddress{ 0x0000000070000000ULL };
    inline constexpr Uint64 StackBaseAddress{ 0x0000000070001000ULL };

    inline constexpr Uint64 StackPageCount{ 4 };
    inline constexpr Uint64 PageSize{ 4096 };

    inline constexpr Uint64 StackTopAddress{ StackBaseAddress + StackPageCount * PageSize };

    inline constexpr Uint64 SharedPageCount{ 1 };

    inline constexpr Uint64 RequestType{ 0x4950435245513234ULL };
    inline constexpr Uint64 ReplyType{ 0x4950435245503234ULL };

    inline constexpr Uint64 RequestToken{ 0xA24A24A24A24A24AULL };
    inline constexpr Uint64 ReplyToken{ 0xB24B24B24B24B24BULL };

    inline constexpr Uint64 ClientWord0{ 0x434C49454E543234ULL };
    inline constexpr Uint64 ClientWord1{ 0x5348415245443234ULL };

    inline constexpr Uint64 ServerWord0{ 0x5345525645523234ULL };
    inline constexpr Uint64 ServerWord1{ 0x5245504C49454424ULL };

    inline constexpr Uint64 CompletionMarker{ 0x5A4F534950433234ULL };

    inline constexpr int TestExitStatus{ 24 };

    enum class Role : Uint64 {
        Client = 1,
        Server = 2,
    };

    struct State final {
        Uint64 RoleId{};

        Uint64 SectionHandle{};
        Uint64 SendPortHandle{};
        Uint64 ReceivePortHandle{};

        Uint64 ProcessId{};
        Uint64 Entered{};
        Uint64 Waiting{};
        Uint64 MappedAddress{};

        Uint64 ReceivedSenderProcessId{};
        Uint64 ReceivedType{};
        Uint64 SharedDataVerified{};

        Uint64 Completed{};
        Uint64 Marker{};
    };

    static_assert(sizeof(State) == 13 * sizeof(Uint64));
}
