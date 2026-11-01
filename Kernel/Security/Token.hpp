#pragma once

#include <ABI/Security.hpp>

namespace Zos::Kernel::Security {
    using PrincipalKind = ABI::PrincipalKind;
    using Value = ABI::SecurityValue;

    struct Principal final {
        PrincipalKind Kind{ PrincipalKind::Invalid };
        Value Id{};

        [[nodiscard]] constexpr bool IsValid() const noexcept {
            return Id != 0 &&
                (Kind == PrincipalKind::Kernel ||
                Kind == PrincipalKind::Service ||
                Kind == PrincipalKind::Application);
        }

        [[nodiscard]] friend constexpr bool operator==(Principal, Principal) noexcept = default;
    };

    class Token final {
    public:
        constexpr Token() noexcept = default;

        [[nodiscard]] static constexpr Token Kernel(Value instance) noexcept {
            return Token({ PrincipalKind::Kernel, 1 }, instance, ABI::KnownPrivileges);
        }

        [[nodiscard]] static constexpr Token Application(Value instance) noexcept {
            return Token({ PrincipalKind::Application, instance }, instance, 0);
        }

        [[nodiscard]] static constexpr Token Service(Value service, Value instance) noexcept {
            return Token({ PrincipalKind::Service, service }, instance, 0);
        }

        [[nodiscard]] constexpr bool IsValid() const noexcept {
            return m_Principal.IsValid() && m_Instance != 0 && (m_Privileges & ~ABI::KnownPrivileges) == 0 &&
                (m_Principal.Kind != PrincipalKind::Kernel || m_Principal.Id == 1) &&
                (m_Principal.Kind == PrincipalKind::Kernel || m_Privileges == 0) &&
                (m_Principal.Kind != PrincipalKind::Application || m_Principal.Id == m_Instance);
        }

        [[nodiscard]] constexpr bool IsUserToken() const noexcept {
            return IsValid() && (m_Principal.Kind == PrincipalKind::Application || m_Principal.Kind == PrincipalKind::Service);
        }

        [[nodiscard]] constexpr Principal Identity() const noexcept { return m_Principal; }
        [[nodiscard]] constexpr Value InstanceId() const noexcept { return m_Instance; }
        [[nodiscard]] constexpr Value Privileges() const noexcept { return m_Privileges; }
        
        [[nodiscard]] constexpr bool HasPrivilege(Value privilege) const noexcept {
            return IsValid() && privilege != 0 && (privilege & ~ABI::KnownPrivileges) == 0 && (m_Privileges & privilege) == privilege;
        }

        [[nodiscard]] constexpr ABI::SecuritySnapshot Snapshot() const noexcept {
            return { ABI::SecuritySnapshotVersion, m_Principal.Kind, m_Principal.Id, m_Instance, m_Privileges, {} };
        }

    private:
        constexpr Token(Principal identity, Value instance, Value privileges) noexcept
            : m_Principal(identity), m_Instance(instance), m_Privileges(privileges) {}
        
        Principal m_Principal{};
        Value m_Instance{};
        Value m_Privileges{};
    };
}