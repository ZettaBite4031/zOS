#include <Kernel/Boot/BootModules.hpp>
#include <Kernel/Boot/BootContext.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Drivers/DriverRegistry.hpp>

#include <Boot/BootPackage.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>

#if ZOS_INTEGRATION_TESTS
namespace Zos::Kernel::Tests::Integration {
    void VerifyDeviceInterfaces(const Devices::DeviceManager&) noexcept;
}
#endif

namespace Zos::Kernel::Boot {
    namespace {
        using namespace Memory;

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("BootModules", reason);
        }
    }

    void InitializeModules(Context& context, Memory::State& memory, Drivers::DriverRegistry& drivers, Devices::DeviceManager& devices, const Time::MonotonicClock& clock, Platform::IOMMU::Remapper& iommu) noexcept {
        const auto span = context.BootModuleStorage;
        Require(!span.IsEmpty() && context.BootModulePackageSize != 0 && memory.KernelPageMap.IsActive(), "Invalid package lifetime.");

        const auto direct = Layout::DirectMapAddress(span.Base);
        Require(!direct.IsNull(), "Package outside direct map");
        for (Uint64 i = 0; i < span.PageCount; i++) {
            const PhysicalAddress physical = span.Base + i * PageSize;
            const auto mapping = memory.KernelPageMap.Translate(direct + i * PageSize);
            Require(mapping.Mapped && mapping.Physical == physical &&
                mapping.Options.Access == (PageAccess::Read | PageAccess::Write | PageAccess::Global) &&
                mapping.Options.Cache == CachePolicy::WriteBack, "Invalid package mapping.");
        }

        // The borrowed package and image views die before physical reclamation.
        {
            ::Zos::Boot::BootPackage package;
            const auto* bytes = reinterpret_cast<const Uint8*>(direct.Value());
            Require(package.Initialize(bytes, context.BootModulePackageSize), "Invalid boot package.");

            Diagnostics::Write("[zOS/BootModules] Package validated. Modules: ");
            Diagnostics::WriteDecimal(package.Count());
            Diagnostics::Write("\n");

#if ZOS_INTEGRATION_TESTS
            Require(package.Count() == 4, "Unexpected Full boot module count.");
#else
            Require(package.Count() == 0, "Unexpected Core boot module count.");
#endif
            drivers.Initialize(memory, devices, package, clock, iommu);
        }

        const Uint64 free_pages = memory.Physical.Statistics().FreePages;
        BootstrapResourceReleaseResult release{};
        Require(memory.Physical.ReleaseBootModuleStorage(release) == BootstrapResourceReleaseError::Success &&
            release.ReleasedPages == span.PageCount &&
            memory.Physical.Statistics().FreePages == free_pages + span.PageCount, "Package reclamation failed.");
        context.BootModuleStorage = {};
        context.BootModulePackageSize = 0;
        Require(memory.Physical.ReleaseBootModuleStorage(release) == BootstrapResourceReleaseError::AlreadyReleased,
            "Package released twice.");

#if ZOS_INTEGRATION_TESTS
        // Reuse and overwrite every original package page, then call the drivers.
        PhysicalAllocation reused{};
        PhysicalAllocationConstraints constraints{
            .MinimumAddress = span.Base,
            .MaximumAddress = span.Base + span.SizeBytes() - 1,
        };
        Require(memory.Physical.AllocateContiguous(span.PageCount, reused, constraints) == PhysicalAllocationError::Success &&
            reused.Base() == span.Base, "Could not reuse package backing.");
        auto* bytes = reinterpret_cast<volatile Uint8*>(direct.Value());
        for (Uint64 i = 0; i < span.SizeBytes(); i++) bytes[i] = 0;
        Require(drivers.VerifyLoadedProbes(devices), "Driver depends on reclaimed package bytes.");
        Tests::Integration::VerifyDeviceInterfaces(devices);
        Require(memory.Physical.Release(reused) == PhysicalAllocationError::Success, "Package reuse probe leaked memory.");
#endif

        Diagnostics::Write("[zOS/Memory] Boot module storage reclaimed.\n");
        Diagnostics::Write("[zOS/Step29] Native boot module package verified.\n");
    }
}
