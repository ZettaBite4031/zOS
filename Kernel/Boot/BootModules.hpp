#pragma once

namespace Zos::Kernel::Memory { struct State; }
namespace Zos::Kernel::Drivers { class DriverRegistry; }
namespace Zos::Kernel::Devices { class DeviceManager; }
namespace Zos::Kernel::Time { class MonotonicClock; }
namespace Zos::Kernel::Platform::IOMMU { class Remapper; }

namespace Zos::Kernel::Boot {
    struct Context;

    void InitializeModules(Context& context, Memory::State& memory, Drivers::DriverRegistry& drivers, Devices::DeviceManager& devices, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;
}
