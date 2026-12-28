#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::Processes::SystemCalls {
    [[nodiscard]] Uint64 GetProcessId(::Zos::Kernel::SystemCalls::Context& context) noexcept;

    [[nodiscard]] Uint64 OpenCurrentProcess(::Zos::Kernel::SystemCalls::Context& context) noexcept;

    [[nodiscard]] Uint64 GetProcessIdFromHandle(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;

    [[noreturn]] void ExitProcess(::Zos::Kernel::SystemCalls::Context& context, Uint64 status) noexcept;
}
