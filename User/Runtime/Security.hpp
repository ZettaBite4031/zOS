#pragma once

#include <ABI/Security.hpp>

namespace Zos::User::Runtime {
    [[nodiscard]] bool QueryProcessSecurity(ABI::SecuritySnapshot& snapshot) noexcept;
}
