#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::Synchronization::SystemCalls {
    [[nodiscard]] Uint64 WaitForObject(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;

    [[nodiscard]] Uint64 SignalEvent(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;

    [[nodiscard]] Uint64 ResetEvent(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;

    [[nodiscard]] Uint64 ReleaseSemaphore(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 count) noexcept;

    [[nodiscard]] Uint64 ReleaseMutex(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept;
}
