#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Tests::Integration::NativeIPC {
    void Run(KernelRuntime& runtime) noexcept;
}
