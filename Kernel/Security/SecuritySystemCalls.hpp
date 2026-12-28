#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls { struct Context; }

namespace Zos::Kernel::Security::SystemCalls {
    [[nodiscard]] Uint64 QueryProcessSecurity(::Zos::Kernel::SystemCalls::Context& context,
        Uint64 output, Uint64 size) noexcept;
}
