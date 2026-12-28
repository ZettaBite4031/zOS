#pragma once

#include <Boot/BootPackage.hpp>
#include <Kernel/Devices/Device.hpp>
#include <Kernel/Drivers/DriverImage.hpp>
#include <Kernel/Drivers/DriverSelection.hpp>
#include <Kernel/Time/Clock.hpp>
#include <Kernel/Platform/IOMMU/Remapper.hpp>

namespace Zos::Kernel::Drivers {
    class DriverRegistry final {
    public:
        void Initialize(Memory::State& memory, Devices::DeviceManager& devices, const ::Zos::Boot::BootPackage& package, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;

        [[nodiscard]] bool VerifyLoadedProbes(const Devices::DeviceManager& devices) const noexcept;

    private:
        class Driver final : public Objects::Object {
        public:
            [[nodiscard]] bool Initialize(const ABI::DriverDescriptor& descriptor) noexcept {
                if (!InitializeObject(Objects::ObjectType::Driver)) return false;
                Descriptor = descriptor;
                return true;
            }

            ABI::DriverDescriptor Descriptor{};
            DriverImage Image{};
        };

        Driver m_Drivers[MaximumDrivers]{};
        Memory::Uint32 m_Count{};
        bool m_Initialized{};
    };
}
