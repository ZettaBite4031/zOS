#pragma once

#include <Kernel/Boot/Context.hpp>
#include <Kernel/Memory/State.hpp>
#include <Kernel/Modules/DriverRegistry.hpp>

namespace Zos::Kernel::Boot {
    void InitializeModules(Context& context, Memory::State& memory, Modules::DriverRegistry& drivers, Devices::DeviceManager& devices, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;
}
