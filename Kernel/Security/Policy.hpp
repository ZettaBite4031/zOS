#pragma once

#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Security/Token.hpp>

namespace Zos::Kernel::Security {
    enum class SubjectMatch : Value { Exact = 1, Kind = 2 };

    struct AccessRule final {
        SubjectMatch Match{ SubjectMatch::Exact };
        Principal Subject{};
        Objects::AccessMask Rights{};
    };

    struct SecurityDescriptor final {
        inline static constexpr Value Capacity{ 8 };
        AccessRule Rules[Capacity]{};
        Value Count{};

        [[nodiscard]] bool Allow(Principal subject, Objects::AccessMask rights) noexcept;
        [[nodiscard]] bool AllowKind(PrincipalKind kind, Objects::AccessMask rights) noexcept;
        [[nodiscard]] bool Validate(Objects::AccessMask valid_rights) const noexcept;

        [[nodiscard]] static SecurityDescriptor ForPrincipal(Principal subject, Objects::AccessMask rights) noexcept;
        [[nodiscard]] static SecurityDescriptor ForKind(PrincipalKind kind, Objects::AccessMask rights) noexcept;
    };

    enum class AccessDecision { Granted, Denied, InvalidToken, InvalidDescriptor, InvalidRights };

    [[nodiscard]] AccessDecision AccessCheck(const Token& token, const SecurityDescriptor& descriptor,
        Objects::AccessMask valid_rights, Objects::AccessMask requested) noexcept;

}
