#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Runtime {
    [[noreturn]] void Enter(KernelRuntime& runtime) noexcept;
}
