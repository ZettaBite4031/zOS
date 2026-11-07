#include <Kernel/Security/Policy.hpp>

namespace Zos::Kernel::Security {
    namespace {
        [[nodiscard]] bool KindValid(PrincipalKind kind) noexcept {
            return kind == PrincipalKind::Kernel || kind == PrincipalKind::Service || kind == PrincipalKind::Application;
        }
    }

    bool SecurityDescriptor::Allow(Principal subject, Objects::AccessMask rights) noexcept {
        if (Count >= Capacity || !subject.IsValid() || rights == 0) return false;
        Rules[Count++] = { SubjectMatch::Exact, subject, rights };
        return true;
    }

    bool SecurityDescriptor::AllowKind(PrincipalKind kind, Objects::AccessMask rights) noexcept {
        if (Count >= Capacity || !KindValid(kind) || rights == 0) return false;
        Rules[Count++] = { SubjectMatch::Kind, { kind, 0 }, rights };
        return true;
    }

    SecurityDescriptor SecurityDescriptor::ForPrincipal(Principal subject, Objects::AccessMask rights) noexcept {
        SecurityDescriptor descriptor{};
        (void)descriptor.Allow(subject, rights);
        return descriptor;
    }

    SecurityDescriptor SecurityDescriptor::ForKind(PrincipalKind kind, Objects::AccessMask rights) noexcept {
        SecurityDescriptor descriptor{};
        (void)descriptor.AllowKind(kind, rights);
        return descriptor;
    }

    bool SecurityDescriptor::Validate(Objects::AccessMask valid_rights) const noexcept {
        if (valid_rights == 0 || Count > Capacity) return false;
        for (Value i = 0; i < Count; i++) {
            const auto& rule = Rules[i];
            if (rule.Rights == 0 || (rule.Rights & ~valid_rights) != 0 || !KindValid(rule.Subject.Kind)) return false;
            if (rule.Match == SubjectMatch::Exact) {
                if (!rule.Subject.IsValid() || (rule.Subject.Kind == PrincipalKind::Kernel && rule.Subject.Id != 1)) return false;
            } else if (rule.Match == SubjectMatch::Kind) {
                if (rule.Subject.Id != 0) return false;
            } else return false;
        }
        return true;
    }

    AccessDecision AccessCheck(const Token& token, const SecurityDescriptor& descriptor,
        Objects::AccessMask valid_rights, Objects::AccessMask requested) noexcept {
        if (!token.IsValid()) return AccessDecision::InvalidToken;
        if (requested == 0 || (requested & ~valid_rights) != 0) return AccessDecision::InvalidRights;
        if (!descriptor.Validate(valid_rights)) return AccessDecision::InvalidDescriptor;

        Objects::AccessMask allowed{};
        for (Value i = 0; i < descriptor.Count; ++i) {
            const auto& rule = descriptor.Rules[i];
            if ((rule.Match == SubjectMatch::Exact && rule.Subject == token.Identity()) ||
                (rule.Match == SubjectMatch::Kind && rule.Subject.Kind == token.Identity().Kind))
                allowed |= rule.Rights;
        }
        return Objects::GrantsAccess(allowed, requested) ? AccessDecision::Granted : AccessDecision::Denied;
    }
}
