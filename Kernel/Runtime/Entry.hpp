#pragma once

namespace Zos::Kernel::Services { class ServiceManager; }

namespace Zos::Kernel::Runtime {
    [[noreturn]] void Enter(Services::ServiceManager& services) noexcept;
}
