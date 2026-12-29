#pragma once

#include <Boot/BootPackage.hpp>
#include <Kernel/Devices/Device.hpp>
#include <Kernel/Devices/Resources.hpp>
#include <Kernel/Drivers/DriverImage.hpp>
#include <Kernel/Drivers/DriverSelection.hpp>

namespace Zos::Kernel::Drivers {
    enum class DriverState : Uint8 { Empty, Catalogued, Loading, Active, Failed, DependencyFailed };

    class DriverRegistry final {
    public:
        // Boot-only, serialized phases. Package views are borrowed only by Prepare.
        [[nodiscard]] bool Prepare(Memory::State& memory, Devices::DeviceManager& devices,
            const ::Zos::Boot::BootPackage& package) noexcept;
        void BindDevices(Memory::State& memory, Devices::DeviceManager& devices,
            const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept;

        [[nodiscard]] Uint32 Count() const noexcept { return m_Count; }
        [[nodiscard]] Uint32 ActiveCount() const noexcept { return m_ActiveCount; }
        [[nodiscard]] DriverState State(Uint32 index) const noexcept { return m_Drivers[index].State; }
        [[nodiscard]] const ABI::DriverDescriptor& Descriptor(Uint32 index) const noexcept { return m_Drivers[index].Descriptor; }
        // Meaningful for an attempted activation (Active or Failed).
        [[nodiscard]] DriverImage::LoadResult LoadResult(Uint32 index) const noexcept { return m_Drivers[index].Result; }
        [[nodiscard]] Objects::ObjectId Id(Uint32 index) const noexcept { return m_Drivers[index].Id(); }
        [[nodiscard]] const Devices::ResourceSession& Resources(Uint32 device_index) const noexcept { return m_Resources[device_index]; }
        [[nodiscard]] bool ValidateBindings(const Devices::DeviceManager& devices) const noexcept;
#if ZOS_INTEGRATION_TESTS
        [[nodiscard]] bool VerifyLoadedProbes(const Devices::DeviceManager& devices) const noexcept;
#endif

    private:
        class Driver final : public Objects::Object {
        public:
            [[nodiscard]] bool Initialize() noexcept { return InitializeObject(Objects::ObjectType::Driver); }
            ABI::DriverDescriptor Descriptor{};
            DriverImage Image{};
            DriverState State{DriverState::Empty};
            DriverImage::LoadResult Result{DriverImage::LoadResult::Success};
        };

        enum class Phase : Uint8 { Empty, Prepared, Bound };
        Driver m_Drivers[MaximumDrivers]{};
        // Stable table and resource state for each immutable device-manager slot.
        Devices::ResourceSession m_Resources[Devices::DeviceManager::MaximumDevices]{};
        Uint32 m_Bindings[Devices::DeviceManager::MaximumDevices]{};
        Uint32 m_Count{};
        Uint32 m_ActiveCount{};
        Uint32 m_DeviceCount{};
        Phase m_Phase{Phase::Empty};
    };
}
