#pragma once

#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::SystemCalls { struct Context; }

namespace Zos::Kernel::Security::SystemCalls {
    [[nodiscard]] Memory::Uint64 QueryProcessSecurity(::Zos::Kernel::SystemCalls::Context& context,
        Memory::Uint64 output, Memory::Uint64 size) noexcept;
}
