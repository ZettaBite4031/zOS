#pragma once

#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::IPC::SystemCalls {
    [[nodiscard]] Memory::Uint64 SendMessage(::Zos::Kernel::SystemCalls::Context& context, Memory::Uint64 raw_handle, Memory::Uint64 type,
        Memory::Uint64 data0, Memory::Uint64 data1, Memory::Uint64 data2, Memory::Uint64 data3) noexcept;

    [[nodiscard]] Memory::Uint64 ReceiveMessage(::Zos::Kernel::SystemCalls::Context& context, Memory::Uint64 raw_handle, Memory::Uint64 raw_output) noexcept;
}
