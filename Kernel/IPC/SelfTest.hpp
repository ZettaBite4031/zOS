#pragma once

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::IPC::SelfTest {
    void VerifyFoundation(KernelRuntime& runtime) noexcept;
}
