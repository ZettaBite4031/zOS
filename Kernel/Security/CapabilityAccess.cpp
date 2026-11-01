#include <Kernel/Security/CapabilityAccess.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Processes/Process.hpp>

namespace Zos::Kernel::Security {
    namespace {
        [[nodiscard]] bool KernelAuthorityWith(const Processes::Process& authority, Value privilege) noexcept {
            return authority.IsInitialized() && !authority.OwnsAddressSpace() && authority.State() == Processes::ProcessState::Active && 
                authority.SecurityToken().Identity().Kind == PrincipalKind::Kernel && authority.SecurityToken().HasPrivilege(privilege);
        }
    }

    Objects::HandleError CapabilityAccess::Open(Processes::Process& subject, Objects::Object& object, Objects::AccessMask requested, Objects::Handle& output) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!subject.IsInitialized() || subject.State() != Processes::ProcessState::Active || !object.IsObjectInitialized())
            return Objects::HandleError::InvalidObject;

        if (output.IsValid())
            return Objects::HandleError::OutputBusy;

        const auto decision = AccessCheck(subject.SecurityToken(), object.SecurityPolicy(), object.ValidRights(), requested);
        if (decision == AccessDecision::InvalidRights) return Objects::HandleError::InvalidRights;
        if (decision != AccessDecision::Granted) return Objects::HandleError::AccessDenied;
        return subject.Handles().Install(object, requested, output);
    }

    bool CapabilityAccess::CanManageServices(const Processes::Process& authority) noexcept {
        return KernelAuthorityWith(authority, ABI::ManageServices);
    }

    Objects::HandleError CapabilityAccess::ProvisionInitial(const Processes::Process& authority, Processes::Process& recipient, Objects::Object& object, Objects::AccessMask rights, Objects::Handle& output) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!KernelAuthorityWith(authority, ABI::ProvisionInitialCapabilities))
            return Objects::HandleError::AccessDenied;

        if (!recipient.IsInitialized() || !recipient.OwnsAddressSpace() || recipient.State() != Processes::ProcessState::Active ||
            !recipient.SecurityToken().IsUserToken() || !recipient.InitialCapabilitiesOpen()) 
            return Objects::HandleError::AccessDenied;
        
        return recipient.Handles().Install(object, rights, output);
    }

}