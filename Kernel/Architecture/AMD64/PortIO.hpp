#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Architecture::AMD64 {
    [[nodiscard]] inline Uint8 ReadPort8(Uint16 port) noexcept {
        Uint8 value{};

        __asm__ volatile(
            "inb %1, %0"
            : "=a"(value)
            : "Nd"(port)
            : "memory"
        );

        return value;
    }

    inline void WritePort8(Uint16 port, Uint8 value) noexcept {
        __asm__ volatile(
            "outb %0, %1"
            :
            : "a"(value), "Nd"(port)
            : "memory"
        );
    }
}
