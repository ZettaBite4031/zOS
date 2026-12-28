#pragma once

#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel {
    struct KernelRuntime;
}

namespace Zos::Kernel::Services {
    struct State final {
        ServiceManager Manager{};
    };

    void Initialize(KernelRuntime& runtime) noexcept;
}
