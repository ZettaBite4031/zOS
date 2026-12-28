#pragma once

#include <Kernel/Boot/BootContext.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Architecture/AMD64/ArchitectureState.hpp>
#include <Kernel/Platform/PlatformState.hpp>
#include <Kernel/Time/TimeState.hpp>

namespace Zos::Kernel::Platform {
    /*
     * Discovers the machine and brings bootstrap-processor platform facilities
     * online. Timekeeping initialization is delegated to the Time subsystem.
     */
    void Initialize(State& platform, Time::State& time, const Boot::Context& boot, Architecture::AMD64::State& architecture, Memory::State& memory) noexcept;
}
