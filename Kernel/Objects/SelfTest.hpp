#pragma once

namespace Zos::Kernel::Processes { class Process; }

namespace Zos::Kernel::Objects::SelfTest {
    void VerifyFoundation(Processes::Process& subject) noexcept;
}
