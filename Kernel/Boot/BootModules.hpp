#pragma once

#include <Kernel/Boot/BootContext.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Drivers/DriverRegistry.hpp>

namespace Zos::Kernel::Boot {
    void InitializeModules(Context& context, Memory::State& memory, Drivers::DriverRegistry& drivers, Devices::DeviceManager& devices, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;
}
