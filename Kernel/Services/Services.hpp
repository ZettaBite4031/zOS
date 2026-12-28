#pragma once

#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Memory { struct State; }
namespace Zos::Kernel::Processes { struct State; }
namespace Zos::Kernel::Scheduling { struct State; }
namespace Zos::Kernel::Time { struct State; }

namespace Zos::Kernel::Services {
    struct State final {
        ServiceManager Manager{};
    };

    void Initialize(State& services, Processes::State& processes, Memory::State& memory, Scheduling::State& scheduling, const Time::State& time) noexcept;
}
