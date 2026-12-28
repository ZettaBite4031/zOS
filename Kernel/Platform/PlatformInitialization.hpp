#pragma once

namespace Zos::Kernel::Boot { struct Context; }
namespace Zos::Kernel::Memory { struct State; }
namespace Zos::Kernel::Architecture::AMD64 { struct State; }
namespace Zos::Kernel::Time { struct State; }
namespace Zos::Kernel::Devices { class DeviceManager; }

namespace Zos::Kernel::Platform {
    struct State;

    /*
     * Discovers the machine and brings bootstrap-processor platform facilities
     * online. Timekeeping initialization is delegated to the Time subsystem.
     */
    void Initialize(State& platform, Time::State& time, const Boot::Context& boot, Architecture::AMD64::State& architecture, Memory::State& memory) noexcept;

    // Enumerates requesters before establishing DMA translation policy.
    void InitializeDevices(State& platform, Time::State& time, Memory::State& memory, Devices::DeviceManager& devices) noexcept;
}
