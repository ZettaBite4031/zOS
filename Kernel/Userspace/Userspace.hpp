#pragma once

#include <Kernel/Architecture/AMD64/SystemCallEntry.hpp>

namespace Zos::Kernel::Architecture::AMD64 {
    struct State;
}

namespace Zos::Kernel::Userspace {
    struct State final {
        Architecture::AMD64::SystemCallEntry SystemCalls{};
    };

    /*
     * Establishes persistent Ring 3 entry support: native SYSCALL/SYSRET and
     * the shared user-fault containment path.
     */
    void Initialize(State& userspace, Architecture::AMD64::State& architecture) noexcept;
}
