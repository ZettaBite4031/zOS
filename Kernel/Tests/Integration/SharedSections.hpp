#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Tests::Integration::SharedSections {
    void Run(KernelRuntime& runtime) noexcept;
}
