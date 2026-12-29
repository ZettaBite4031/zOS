#include <Kernel/Drivers/DriverImage.hpp>
#include <Kernel/Drivers/DriverRegistry.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Executables/ELF.hpp>
#include <Shared/Executables/ImageView.hpp>

namespace Zos::Kernel::Drivers {
    namespace {
        using namespace Memory;
        using namespace Executables;
        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("DriverTests", reason);
        }
        bool Log(const char*) noexcept { return true; }
        bool RejectLog(const char*) noexcept { return false; }
    }

    bool DriverImage::VerifyLoadedProbe() const noexcept {
        return IsLoaded() && m_Interface.Probe != nullptr && m_Interface.Probe() == ABI::DriverProbeValue;
    }

    void DriverImage::VerifyAdmission(Memory::State& memory, Executables::ExecutableImageView image) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Require(image.IsValid() && image.Size >= sizeof(ELF::Header), "Missing boot driver image.");
        Require(Load(memory, { image.Data, sizeof(ELF::Header) - 1}, &Log) == LoadResult::InvalidImage, "Truncated driver accepted");
        ELF::ImageView parsed;
        Require(parsed.Initialize(image.Data, image.Size, ELF::FileType::Dynamic, 16) == ELF::ImageError::Success &&
            InspectDescriptor(image) != nullptr, "Boot driver admission failed.");
        void* storage{};
        Require(memory.Heap.Allocate(image.Size, storage) == KernelHeapError::Success, "Driver admission probe allocation failed.");
        auto* bytes = static_cast<Uint8*>(storage);
        for (Uint64 i = 0; i < image.Size; i++) bytes[i] = image.Data[i];
        const ExecutableImageView copy{ bytes, image.Size };
        auto* header = reinterpret_cast<ELF::Header*>(bytes);
        auto* programs = reinterpret_cast<ELF::ProgramHeader*>(bytes + header->ProgramHeaderOffset);
        for (Uint64 i = 0; i < parsed.FileHeader->ProgramHeaderCount; i++) {
            auto& program = programs[i];
            if (program.Type == ELF::ProgramType::Load && (program.Flags & ELF::Execute) != 0) {
                program.Flags |= ELF::Write;
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Writable executable driver accepted");
                program.Flags &= ~ELF::Write;
            }
            if (program.Type == static_cast<ELF::ProgramType>(ABI::DriverDescriptorProgramType)) {
                auto* descriptor = reinterpret_cast<ABI::DriverDescriptor*>(bytes + program.Offset);
                descriptor->AbiVersion++;
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Incompatible driver ABI accepted.");
                descriptor->AbiVersion--;
                const auto resources = descriptor->Resources;
                descriptor->Resources = static_cast<ABI::DriverResources>(99);
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Unknown resource policy accepted");
                descriptor->Resources = resources;
                const auto policy = descriptor->DmaPolicy;
                descriptor->DmaPolicy = static_cast<ABI::DriverDmaPolicy>(99);
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Unknown DMA policy accepted");
                descriptor->DmaPolicy = policy;
            }
            if (program.Type == ELF::ProgramType::Dynamic) {
                auto* entry = reinterpret_cast<ELF::DynamicEntry*>(bytes + program.Offset);
                const auto tag = entry->Tag;
                entry->Tag = ELF::DynamicTag::Needed;
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Unexpected driver dependency accepted.");
                entry->Tag = tag;
            }
        }

        // Locate the admitted RELA file range through the dynamic table and LOAD.
        Uint64 rela_address{}, relocation_offset{};
        bool found{};
        for (Uint32 i = 0; i < parsed.FileHeader->ProgramHeaderCount; ++i) {
            const auto& program = parsed.Programs[i];
            if (program.Type != ELF::ProgramType::Dynamic) continue;
            const auto* entries = reinterpret_cast<const ELF::DynamicEntry*>(image.Data + program.Offset);
            for (Uint64 j = 0; j < program.FileSize / sizeof(ELF::DynamicEntry); ++j)
                if (entries[j].Tag == ELF::DynamicTag::Rela) rela_address = entries[j].Value;
        }
        for (Uint32 i = 0; i < parsed.FileHeader->ProgramHeaderCount; ++i) {
            const auto& program = parsed.Programs[i];
            if (program.Type != ELF::ProgramType::Load || rela_address < program.VirtualAddress) continue;
            const Uint64 delta = rela_address - program.VirtualAddress;
            if (!ELF::ContainsRange(delta, sizeof(ELF::Rela), program.FileSize)) continue;
            relocation_offset = program.Offset + delta;
            found = true;
            break;
        }
        Require(found, "Driver relocation not found");
        auto* relocation = reinterpret_cast<ELF::Rela*>(bytes + relocation_offset);
        relocation->Information = static_cast<Uint64>(ELF::Amd64Relocation::Absolute64);
        Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Unsupported driver relocation accepted.");
        Require(memory.Heap.Free(storage) == KernelHeapError::Success, "Driver admission probe release failed.");

        const auto reserved = memory.KernelAddresses.Statistics().ReservedPages;
        const auto mapped = memory.KernelPageMap.Statistics().MappedPages;
        const auto tables = memory.KernelPageMap.Statistics().TablePages;
        // The first attempt may grow the allocator's reusable metadata pools.
        Require(Load(memory, image, &RejectLog) == LoadResult::EntryRejected, "Driver rejection probe failed.");
        Require(!IsLoaded() && !m_Backing.IsValid() && !m_Reservation.IsValid() &&
            memory.KernelAddresses.Statistics().ReservedPages == reserved &&
            memory.KernelPageMap.Statistics().MappedPages == mapped &&
            memory.KernelPageMap.Statistics().TablePages == tables, "Rejected driver retained mappings.");
        const auto allocated = memory.Physical.Statistics().AllocatedPages;
        Require(Load(memory, image, &RejectLog) == LoadResult::EntryRejected, "Driver rejection probe failed.");
        Require(!IsLoaded() && !m_Backing.IsValid() && !m_Reservation.IsValid() &&
            memory.KernelAddresses.Statistics().ReservedPages == reserved &&
            memory.KernelPageMap.Statistics().MappedPages == mapped &&
            memory.KernelPageMap.Statistics().TablePages == tables &&
            memory.Physical.Statistics().AllocatedPages == allocated, "Rejected driver leaked resources.");
    }
}

namespace Zos::Kernel::Tests::Integration {
    void VerifyDriverAdmission(Memory::State& memory, const ::Zos::Boot::BootPackage& package) noexcept {
        if (package.Count() != 4) Diagnostics::Fatal("DriverTests", "Unexpected Full boot module count");
        for (Uint32 i = 0; i < package.Count(); ++i) {
            // The deliberately unused fixture must not be entered, even by
            // the admission regression. Its descriptor is inspected by Prepare.
            if (Drivers::EqualDriverName(package.Name(i), "Unused.sys")) continue;
            const auto image = package.Image(i);
            Drivers::DriverImage temporary{};
            temporary.VerifyAdmission(memory, {image.Data, image.Size});
        }
    }
}
