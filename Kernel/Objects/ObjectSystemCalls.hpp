#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::Objects::SystemCalls {
    [[nodiscard]] Uint64 CloseHandle(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;
}
