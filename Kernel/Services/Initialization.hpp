#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Services {
    void Initialize(KernelRuntime& runtime) noexcept;
}
