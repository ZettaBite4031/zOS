#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Diagnostics {
    void WriteChar(char value) noexcept;
    void Write(const char* message) noexcept;
    void WriteHex(Uint64 value) noexcept;
    void WriteDecimal(Uint64 value) noexcept;

    [[noreturn]] void Halt() noexcept;
    [[noreturn]] void Fatal(const char* subsystem, const char* reason) noexcept;
}
