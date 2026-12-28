#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::Scheduling::SystemCalls {
    [[nodiscard]] Uint64 OpenCurrentThread(::Zos::Kernel::SystemCalls::Context& context) noexcept;

    [[nodiscard]] Uint64 GetThreadIdFromHandle(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;
}
