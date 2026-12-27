#pragma once

#include <ABI/Drivers.hpp>
#include <Kernel/Executables/ExecutableImageView.hpp>
#include <Kernel/Memory/State.hpp>

namespace Zos::Kernel::Modules {
    class DriverManager final {
    public:
        constexpr DriverManager() noexcept = default;

        DriverManager(const DriverManager&) = delete;
        DriverManager& operator=(const DriverManager&) = delete;

        void Initialize(Memory::State& memory, Executables::ExecutableImageView image) noexcept;

        [[nodiscard]] bool VerifyLoadedProbe() const noexcept;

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

        Memory::VirtualReservation m_Reservation{};
        Memory::PhysicalAllocation m_Backing{};
        inline static constexpr Memory::Uint64 MaximumPages{ 256 };
        bool m_Mapped[MaximumPages]{};
        bool m_Protected[MaximumPages]{};
        ABI::DriverContext m_Context{};
        ABI::DriverInterface m_Interface{};
    };
}
