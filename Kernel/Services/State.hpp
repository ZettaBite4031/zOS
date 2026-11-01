#pragma once

#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Services {
    struct State final {
        ServiceManager Manager{};
    };
}
