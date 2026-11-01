#pragma once

#include <Kernel/Objects/HandleTable.hpp>

namespace Zos::Kernel::Processes { class Process; }

namespace Zos::Kernel::Security {
    class CapabilityAccess final {
    public:
        [[nodiscard]] static Objects::HandleError Open(Processes::Process& subject, Objects::Object& object,
            Objects::AccessMask requested, Objects::Handle& output) noexcept;

        // Explicit root-authority delegation, only before first scheduling.
        // An object need not be publicly openable to have a bootstrap capability.
        [[nodiscard]] static Objects::HandleError ProvisionInitial(const Processes::Process& authority,
            Processes::Process& recipient, Objects::Object& object, Objects::AccessMask rights, Objects::Handle& output) noexcept;

        [[nodiscard]] static bool CanManageServices(const Processes::Process& authority) noexcept;
    };
}
