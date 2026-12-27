#include <Kernel/Boot/BootModules.hpp>

#include <Boot/BootPackage.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Boot {
    namespace {
        using namespace Memory;

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("BootModules", reason);
        }
    }

    void InitializeModules(Context& context, Memory::State& memory, Modules::DriverManager& drivers) noexcept {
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
            Require(package.Count() == 1, "Unexpected Full boot module count.");
            const auto image = package.Find("Hello.sys", ::Zos::Boot::BootModuleKind::Driver);
            Require(image.Data != nullptr, "Required boot driver is missing.");
            drivers.Initialize(memory, { image.Data, image.Size });
#else
            Require(package.Count() == 0, "Unexpected Core boot module count.");
            drivers.Initialize(memory, {});
#endif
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
        // Reuse and overwrite an original package page, then call the driver.
        PhysicalAllocation reused{};
        PhysicalAllocationConstraints constraints{
            .MinimumAddress = span.Base,
            .MaximumAddress = span.Base + PageSize - 1,
        };
        Require(memory.Physical.AllocatePage(reused, constraints) == PhysicalAllocationError::Success &&
            reused.Base() == span.Base, "Could not reuse package backing.");
        auto* bytes = reinterpret_cast<volatile Uint8*>(direct.Value());
        for (Uint64 i = 0; i < PageSize; i++) bytes[i] = 0;
        Require(drivers.VerifyLoadedProbe(), "Driver depends on reclaimed package bytes.");
        Require(memory.Physical.Release(reused) == PhysicalAllocationError::Success, "Package reuse probe leaked memory.");
#endif

        Diagnostics::Write("[zOS/Memory] Boot module storage reclaimed.\n");
        Diagnostics::Write("[zOS/Step29] Native boot module package verified.\n");
    }   
}