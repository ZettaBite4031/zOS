#pragma once

#include <Kernel/Boot/BootContext.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Drivers/DriverRegistry.hpp>
#include <Kernel/Architecture/AMD64/ArchitectureState.hpp>
#include <Kernel/Platform/PlatformState.hpp>
#include <Kernel/Time/TimeState.hpp>
#include <Kernel/Processes/ProcessState.hpp>
#include <Kernel/Scheduling/SchedulerState.hpp>
#include <Kernel/Userspace/Userspace.hpp>
#include <Kernel/Services/Services.hpp>
#include <Kernel/Runtime/Entry.hpp>

namespace Zos::Kernel {
    /*
     * Permanent ownership root only.
     *
     * Each subsystem owns the shape and initialization of its own state.
     * KernelRuntime simply keeps those subsystem states alive for the kernel
     * lifetime; it is not a service locator for normal runtime code.
     */
    struct KernelRuntime final {
        Boot::Context Boot{};
        Memory::State Memory{};
        Devices::DeviceManager Devices{};
        Drivers::DriverRegistry Drivers{};
        Architecture::AMD64::State Architecture{};
        Platform::State Platform{};
        Time::State Time{};
        Processes::State Processes{};
        Scheduling::State Scheduling{};
        Userspace::State Userspace{};
        Services::State Services{};
        Runtime::State PermanentRuntime{};
    };
}
