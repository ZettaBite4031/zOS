#pragma once

namespace Zos::ABI {
    using SecurityValue = unsigned long long;

    enum class PrincipalKind : SecurityValue {
        Invalid = 0,
        Kernel = 1,
        Service = 2,
        Application = 3,
    };

    inline constexpr SecurityValue SecuritySnapshotVersion{ 1 };
    inline constexpr SecurityValue ProvisionInitialCapabilities{ 1ULL << 0 };
    inline constexpr SecurityValue ManageServices{ 1ULL << 1 };
    inline constexpr SecurityValue KnownPrivileges{ ProvisionInitialCapabilities | ManageServices };

    // A value snapshot only. No mutable state.
    struct SecuritySnapshot final {
        SecurityValue Version{};
        PrincipalKind Kind{};
        SecurityValue PrincipalId{};
        SecurityValue ProcessInstanceId{};
        SecurityValue Privileges{};
        SecurityValue Reserved[3]{};
    };

    static_assert(sizeof(SecuritySnapshot) == 64);
    static_assert(alignof(SecuritySnapshot) == 8);
}
