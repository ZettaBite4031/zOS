#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::IPC::SystemCalls {
    [[nodiscard]] Uint64 SendMessage(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 type,
        Uint64 data0, Uint64 data1, Uint64 data2, Uint64 data3) noexcept;

    [[nodiscard]] Uint64 ReceiveMessage(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 raw_output) noexcept;
}
