#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Tests::Integration::SystemServices {
    void Run(KernelRuntime& runtime) noexcept;
}
