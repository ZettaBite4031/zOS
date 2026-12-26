#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Tests::Integration::NativeModules {
    void Run(KernelRuntime& runtime) noexcept;
}
