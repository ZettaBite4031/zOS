#pragma once

namespace Zos::Kernel::Processes { class Process; }

namespace Zos::Kernel::Objects::SelfTest {
    void VerifyLifecycle() noexcept;
    void VerifyFoundation(Processes::Process& subject) noexcept;
}
