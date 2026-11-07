#pragma once

namespace Zos::Kernel { struct KernelRuntime; }

namespace Zos::Kernel::Tests::Integration::MemorySerialization {
    void Run(KernelRuntime& runtime) noexcept;
}
