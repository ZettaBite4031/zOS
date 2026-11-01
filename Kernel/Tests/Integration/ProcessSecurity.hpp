#pragma once

namespace Zos::Kernel { 
    struct KernelRuntime; 
}

namespace Zos::Kernel::Tests::Integration::ProcessSecurity {
    void Run(KernelRuntime& runtime) noexcept;
}
