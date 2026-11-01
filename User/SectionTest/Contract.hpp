#pragma once

namespace Zos::User::SectionTest {
    using Uint64 = unsigned long long;

    inline constexpr Uint64 StateAddress{ 0x0000000040010000ULL };

    inline constexpr Uint64 StackGuardAddress{ 0x0000000070000000ULL };
    inline constexpr Uint64 StackBaseAddress{ 0x0000000070001000ULL };

    inline constexpr Uint64 StackPageCount{ 4 };
    inline constexpr Uint64 PageSize{ 4096 };

    inline constexpr Uint64 StackTopAddress{ StackBaseAddress + StackPageCount * PageSize };

    inline constexpr Uint64 SharedPageCount{ 2 };

    inline constexpr Uint64 ProducerMagic{ 0x53454354494F4E41ULL };
    inline constexpr Uint64 ReplyMagic{ 0x53454354494F4E42ULL };

    inline constexpr Uint64 ProducerSecondPage{ 0x50524F4450473233ULL };
    inline constexpr Uint64 ConsumerSecondPage{ 0x434F4E5350473233ULL };

    inline constexpr Uint64 CompletionMarker{ 0x5A4F535345433233ULL };

    inline constexpr int TestExitStatus{ 23 };

    enum class Role : Uint64 {
        Producer = 1,
        Consumer = 2,
        ProtectionProbe = 3,
    };

    struct State final {
        Uint64 RoleId{};

        Uint64 SectionHandle{};
        Uint64 FirstEventHandle{};
        Uint64 SecondEventHandle{};
        Uint64 ThirdEventHandle{};

        Uint64 ProcessId{};
        Uint64 MappedAddress{};

        Uint64 HandleClosed{};
        Uint64 ProtectionRejected{};
        Uint64 SharedDataVerified{};
        Uint64 Completed{};
        Uint64 Marker{};
    };

    static_assert(sizeof(State) == 12 * sizeof(Uint64));
}
