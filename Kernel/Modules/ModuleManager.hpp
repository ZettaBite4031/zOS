#pragma once

#include <ABI/ModuleRuntime.hpp>
#include <ABI/Modules.hpp>
#include <Kernel/Memory/PhysicalMemory.hpp>
#include <Kernel/Memory/VirtualAddressAllocator.hpp>
#include <Kernel/Modules/ModuleRepository.hpp>

namespace Zos::Kernel::Processes {
    class Process;
}

namespace Zos::Kernel::Modules {
    inline constexpr Uint64 MaximumProcessModules{ 16 };
    inline constexpr Uint64 MaximumModuleDependencies{ 8 };
    inline constexpr Uint64 MaximumModuleDepth{ 8 };
    inline constexpr Uint64 MaximumModuleSegments{ 8 };
    inline constexpr Uint64 MaximumModuleExports{ 64 };
    inline constexpr Uint64 MaximumModuleRelocations{ 1024 };
    inline constexpr Uint64 MaximumModuleFileBytes{ 8 * 1024 * 1024 };
    inline constexpr Uint64 MaximumModulePages{ 2048 };
    inline constexpr Uint64 MaximumProcessModulePages{ 4096 };
    inline constexpr Uint64 MaximumModuleSymbolNameBytes{ 64 };

    enum class ModuleLoadError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        InvalidImage,
        UnsupportedFormat,
        UnsupportedMachine,
        UnsupportedProgramHeader,
        InvalidDynamicTable,
        InvalidMetadata,
        NameMismatch,
        VersionConflict,
        DependencyNotFound,
        DependencyCycle,
        DependencyDepthExceeded,
        ResourceLimitExceeded,
        AddressReservationFailed,
        AllocationFailed,
        DirectMapUnavailable,
        MappingFailed,
        UnsupportedRelocation,
        InvalidRelocation,
        SymbolNotFound,
        AmbiguousSymbol,
        BootstrapFailed,
        RollbackFailed,
    };

    enum class ModuleState : Uint8 {
        Empty,
        Loading,
        Loaded,
    };

    struct LoadedModuleSegment final {
        Memory::VirtualSpan Virtual{};
        Memory::PhysicalAllocation Backing{};
        Memory::MappingOptions Mapping{};
        Uint64 FileSize{};
        Uint64 MemorySize{};
    };

    struct ModuleExport final {
        char Name[MaximumModuleSymbolNameBytes]{};
        Memory::VirtualAddress Address{};
    };

    struct LoadedModule final {
        char Name[ABI::MaximumZdlNameBytes]{};
        ABI::ModuleVersion Version{};
        Memory::VirtualAddress LoadBias{};
        Memory::VirtualReservation Reservation{};
        LoadedModuleSegment Segments[MaximumModuleSegments]{};
        ModuleExport Exports[MaximumModuleExports]{};
        Uint16 Dependencies[MaximumModuleDependencies]{};
        Uint64 SegmentCount{};
        Uint64 ExportCount{};
        Uint64 DependencyCount{};
        ModuleState State{ ModuleState::Empty };
    };

    class ModuleManager final {
    public:
        constexpr ModuleManager() noexcept = default;
        ModuleManager(const ModuleManager&) = delete;
        ModuleManager& operator=(const ModuleManager&) = delete;

        [[nodiscard]] ModuleLoadError Initialize(Processes::Process& process, Memory::PhysicalMemoryManager& physical_memory, Memory::KernelHeap& heap) noexcept;
        [[nodiscard]] ModuleLoadError LinkExecutable(const Executables::ExecutableImageView& executable, const ModuleRepository& repository) noexcept;

        [[nodiscard]] bool Destroy() noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Process != nullptr && m_PhysicalMemory != nullptr && m_Addresses.IsInitialized(); }
        [[nodiscard]] Uint64 ModuleCount() const noexcept { return m_ModuleCount; }
        [[nodiscard]] const LoadedModule& Module(Uint64 index) const noexcept { return m_Modules[index]; }
        [[nodiscard]] Memory::VirtualAddress RuntimeBootstrap() const noexcept { return m_RuntimeBootstrap; }
        [[nodiscard]] bool IsLinked() const noexcept { return m_Linked; }

        [[nodiscard]] static const char* Describe(ModuleLoadError error) noexcept;

    private:
        [[nodiscard]] ModuleLoadError LoadDependency(const char* name, const ModuleRepository& repository, Uint64 depth, Uint16& output_index) noexcept;
        [[nodiscard]] ModuleLoadError RollbackTo(Uint64 first_module) noexcept;
        [[nodiscard]] ModuleLoadError BuildRuntimeBootstrap() noexcept;

        Processes::Process* m_Process{};
        Memory::PhysicalMemoryManager* m_PhysicalMemory{};
        Memory::VirtualAddressAllocator m_Addresses{};
        LoadedModule m_Modules[MaximumProcessModules]{};
        ABI::ModuleInitializer m_Initializers[ABI::MaximumModuleInitializers]{};
        ABI::ModuleInitializer m_Finalizers[ABI::MaximumModuleInitializers]{};
        Memory::PhysicalAllocation m_BootstrapBacking{};
        Memory::VirtualReservation m_BootstrapReservation{};
        Memory::VirtualAddress m_RuntimeBootstrap{};
        Uint64 m_ModuleCount{};
        Uint64 m_ModulePages{};
        Uint64 m_InitializerCount{};
        Uint64 m_FinalizerCount{};
        bool m_Linked{};
    };
}
