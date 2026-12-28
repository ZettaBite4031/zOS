#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Executables/ExecutableImageView.hpp>
#include <Kernel/Memory/State.hpp>

namespace Zos::Kernel::Modules {
    class DriverImage final {
    public:
        constexpr DriverImage() noexcept = default;

        DriverImage(const DriverImage&) = delete;
        DriverImage& operator=(const DriverImage&) = delete;

        [[nodiscard]] static const ABI::DriverDescriptor* InspectDescriptor(Executables::ExecutableImageView image) noexcept;

        void Initialize(Memory::State& memory, Executables::ExecutableImageView image) noexcept;

        [[nodiscard]] bool VerifyLoadedProbe() const noexcept;

        [[nodiscard]] bool AddDevice(const ABI::PciDeviceInformation& information, const ABI::DeviceResources& resources, unsigned long long& context) const noexcept;
        [[nodiscard]] bool ProbeDevice(const ABI::PciDeviceInformation& information, unsigned long long context) const noexcept;
        [[nodiscard]] bool DescribeDevice(const ABI::PciDeviceInformation& information, unsigned long long context, ABI::DeviceInterfaceSet& interfaces) const noexcept;

        [[nodiscard]] bool IsLoaded() const noexcept { return m_Interface.Probe != nullptr; }

    private:
        enum class LoadResult : Memory::Uint32 {
            Success,
            InvalidImage,
            AllocationFailed,
            MappingFailed,
            EntryRejected,
            InvalidInterface,
        };

        [[nodiscard]] LoadResult Load(Memory::State& memory, Executables::ExecutableImageView image, ABI::DriverLog log) noexcept;
        void Rollback(Memory::State& memory) noexcept;

        struct ExecutableRange final {
            Memory::Uint64 Base{};
            Memory::Uint64 Length{};
        };

        [[nodiscard]] bool IsExecutable(Memory::Uint64 address) const noexcept;

        ExecutableRange m_ExecutableRanges[16]{};
        Memory::Uint32 m_ExecutableCount{};
        
        Memory::VirtualReservation m_Reservation{};
        Memory::PhysicalAllocation m_Backing{};
        inline static constexpr Memory::Uint64 MaximumPages{ 256 };
        bool m_Mapped[MaximumPages]{};
        bool m_Protected[MaximumPages]{};
        ABI::DriverContext m_Context{};
        ABI::DriverInterface m_Interface{};
    };
}
