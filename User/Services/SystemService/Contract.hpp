#pragma once

namespace Zos::User::SystemService {
    using Value = unsigned long long;
    inline constexpr Value ProbeRequest{ 0x53525650524F4245ULL };
    inline constexpr Value ProbeReply{ 0x5352565245504C59ULL };
    inline constexpr Value TransformMask{ 0x5A4F535345525632ULL };
    // Example-program startup data, never a kernel privilege or service right.
    inline constexpr Value FailureProbe{ 1ULL << 0 };
}
