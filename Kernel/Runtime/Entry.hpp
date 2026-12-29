#pragma once

#include <Kernel/Runtime/DeferredWork.hpp>
#include <Kernel/Scheduling/Thread.hpp>

namespace Zos::Kernel::Services { class ServiceManager; }
namespace Zos::Kernel::Processes { class Process; }
namespace Zos::Kernel::Memory { struct State; }
namespace Zos::Kernel::Scheduling { struct State; }
namespace Zos::Kernel::Time { class LocalApicTimer; }

namespace Zos::Kernel::Runtime {
    struct State final {
        Scheduling::Thread Worker{};
        DeferredWorkQueue Work{};
        Services::ServiceManager* Services{};
        Scheduling::Scheduler* Scheduler{};
        Scheduling::Thread* Bootstrap{};
        Memory::KernelStack* BootstrapStack{};
        bool Entered{};
        Uint64 IdleBaseline{};
        Uint64 PollCount{};
    };

    // Transfers service supervision from bootstrap to a permanent scheduler
    // worker. The worker reclaims the retired bootstrap stack off-stack.
    [[noreturn]] void Enter(State& state, Services::ServiceManager& services, Processes::Process& process,
        Memory::State& memory, Scheduling::State& scheduling, Time::LocalApicTimer& timer) noexcept;
}
