#include <Kernel/Security/Policy.hpp>

#include <cstdlib>
#include <iostream>

using namespace Zos::Kernel;
namespace {
    unsigned checks{};
    void Require(bool condition, const char* message) {
        ++checks;
        if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
    }
}

int main() {
    using namespace Security;
    constexpr auto alice = Token::Application(10);
    constexpr auto bob = Token::Application(11);
    constexpr auto service = Token::Service(1, 12);
    constexpr auto restarted = Token::Service(1, 13);
    constexpr auto kernel = Token::Kernel(1);
    Require(alice.IsUserToken() && service.IsUserToken() && !kernel.IsUserToken(), "execution classes");
    Require(!Token{}.IsValid() && !Token::Application(0).IsValid() && !Token::Service(0, 2).IsValid() &&
        !Token::Service(1, 0).IsValid() && !Token::Kernel(0).IsValid(), "invalid identity construction");
    Require(alice.Identity() != bob.Identity() && service.Identity() == restarted.Identity() &&
        service.InstanceId() != restarted.InstanceId(), "logical identity versus execution instance");
    Require(kernel.HasPrivilege(Zos::ABI::ManageServices) && kernel.HasPrivilege(Zos::ABI::ProvisionInitialCapabilities) &&
        !kernel.HasPrivilege(0) && !kernel.HasPrivilege(1ULL << 63) && !alice.HasPrivilege(Zos::ABI::ManageServices) &&
        !service.HasPrivilege(Zos::ABI::ProvisionInitialCapabilities), "privilege restrictions");

    SecurityDescriptor empty{};
    for (const auto& token : { alice, bob, service, kernel })
        Require(AccessCheck(token, empty, 7, 1) == AccessDecision::Denied, "empty policy denies every principal including kernel");

    // Exhaust all subsets of a three-right object for both exact and class
    // policies. A request succeeds exactly when every requested bit is allowed.
    for (Objects::AccessMask allowed = 1; allowed <= 7; ++allowed) {
        const auto exact = SecurityDescriptor::ForPrincipal(alice.Identity(), allowed);
        const auto by_kind = SecurityDescriptor::ForKind(PrincipalKind::Application, allowed);
        for (Objects::AccessMask requested = 1; requested <= 7; ++requested) {
            const bool expected = (requested & allowed) == requested;
            Require((AccessCheck(alice, exact, 7, requested) == AccessDecision::Granted) == expected, "exact allowlist subset property");
            Require(AccessCheck(bob, exact, 7, requested) == AccessDecision::Denied, "same-role peer separation");
            Require((AccessCheck(bob, by_kind, 7, requested) == AccessDecision::Granted) == expected, "explicit class policy");
            Require(AccessCheck(service, by_kind, 7, requested) == AccessDecision::Denied, "role does not leak authority");
            Require(AccessCheck(kernel, exact, 7, requested) == AccessDecision::Denied, "no implicit kernel policy exception");
        }
    }
    SecurityDescriptor split{};
    Require(split.Allow(alice.Identity(), 1) && split.Allow(alice.Identity(), 2) && split.Allow(bob.Identity(), 4), "split policy construction");
    Require(AccessCheck(alice, split, 7, 3) == AccessDecision::Granted && AccessCheck(alice, split, 7, 7) == AccessDecision::Denied,
        "matching entries accumulate without cross-subject rights");
    Require(AccessCheck(Token{}, split, 7, 1) == AccessDecision::InvalidToken, "invalid tokens fail closed");
    Require(AccessCheck(alice, split, 7, 0) == AccessDecision::InvalidRights &&
        AccessCheck(alice, split, 7, 8) == AccessDecision::InvalidRights &&
        AccessCheck(alice, split, 7, 1ULL << 63) == AccessDecision::InvalidRights &&
        AccessCheck(alice, split, 0, 1) == AccessDecision::InvalidRights, "zero and unknown rights fail closed");

    auto malformed = split;
    malformed.Count = SecurityDescriptor::Capacity + 1;
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "oversized count is rejected before indexing");
    malformed = split; malformed.Rules[0].Rights = 8;
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "unknown descriptor rights");
    malformed = split; malformed.Rules[0].Match = static_cast<SubjectMatch>(99);
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "unknown match mode");
    malformed = split; malformed.Rules[0].Subject.Kind = static_cast<PrincipalKind>(99);
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "unknown principal kind");
    malformed = split; malformed.Rules[0].Subject.Id = 0;
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "zero exact principal");
    malformed = SecurityDescriptor::ForKind(PrincipalKind::Application, 1); malformed.Rules[0].Subject.Id = 10;
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "malformed class selector");
    malformed = split; malformed.Rules[0].Subject = { PrincipalKind::Kernel, 2 };
    Require(AccessCheck(alice, malformed, 7, 1) == AccessDecision::InvalidDescriptor, "unknown kernel principal");

    SecurityDescriptor full{};
    for (Value i = 0; i < SecurityDescriptor::Capacity; ++i) Require(full.Allow(alice.Identity(), 1), "bounded policy capacity");
    Require(!full.Allow(bob.Identity(), 1) && !full.AllowKind(PrincipalKind::Service, 1) && full.Count == SecurityDescriptor::Capacity,
        "capacity failure preserves policy");
    const auto snapshot = service.Snapshot();
    Require(snapshot.Version == 1 && snapshot.Kind == PrincipalKind::Service && snapshot.PrincipalId == 1 && snapshot.ProcessInstanceId == 12 &&
        snapshot.Privileges == 0 && snapshot.Reserved[0] == 0 && snapshot.Reserved[1] == 0 && snapshot.Reserved[2] == 0, "fully initialized ABI snapshot");
    std::cout << "PASS: " << checks << " security policy assertions\n";
}
