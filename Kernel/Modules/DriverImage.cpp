#include <Kernel/Modules/DriverImage.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/ELF.hpp>
#include <Kernel/Executables/ImageValidation.hpp>
#include <Kernel/Devices/Interfaces.hpp>

namespace Zos::Kernel::Modules {
    namespace {
        using namespace Memory;
        using namespace Executables;
        using Architecture::AMD64::MappingError;

        inline constexpr Uint64 MaximumImageBytes{ 256 * PageSize };
        inline constexpr Uint64 MaximumRelocations{ 256 };
        inline constexpr PageAccess DirectAccess{ PageAccess::Read | PageAccess::Write | PageAccess::Global };

        struct DriverLayout final {
            ExecutableImageView Image{};
            const ELF::ProgramHeader* Programs{};
            Uint64 ProgramCount{};
            Uint64 Entry{};
            Uint64 PageCount{};
            const ELF::Rela* Relocations{};
            Uint64 RelocationCount{};
            const ABI::DriverDescriptor* Descriptor{};
        };

        [[nodiscard]] const ELF::ProgramHeader* FindSegment(const DriverLayout& layout, Uint64 address, Uint64 size, Uint32 flags, bool file_backed = false) noexcept {
            for (Uint64 i = 0; i < layout.ProgramCount; i++) {
                const auto& program = layout.Programs[i];
                if (program.Type != ELF::ProgramType::Load || program.Flags != flags || address < program.VirtualAddress) continue;
                if (RangeInside(address - program.VirtualAddress, size, file_backed ? program.FileSize : program.MemorySize)) return &program;
            }
            return nullptr;
        }

        [[nodiscard]] const Uint8* FileAddress(const DriverLayout& layout, Uint64 address, Uint64 size, Uint32 flags) noexcept {
            const auto* segment = FindSegment(layout, address, size, flags, true);
            if (segment == nullptr) return nullptr;
            return layout.Image.Data + segment->Offset + (address - segment->VirtualAddress);
        }

        [[nodiscard]] bool ValidateDescriptor(DriverLayout& layout, const ELF::ProgramHeader& program) noexcept {
            if (program.Flags != ELF::Read || program.FileSize != sizeof(ABI::DriverDescriptor) || program.MemorySize != program.FileSize) return false;
            const auto* bytes = FileAddress(layout, program.VirtualAddress, program.FileSize, ELF::Read);
            if (bytes == nullptr || bytes != layout.Image.Data + program.Offset || reinterpret_cast<Uint64>(bytes) % alignof(ABI::DriverDescriptor) != 0) return false;
            const auto& descriptor = *reinterpret_cast<const ABI::DriverDescriptor*>(bytes);
            if (descriptor.Magic != ABI::DriverMagic || descriptor.Size != sizeof(descriptor) ||
                descriptor.AbiVersion != ABI::DriverAbiVersion) return false;
            for (const auto byte : descriptor.Reserved) if (byte != 0) return false;

            const auto valid_name = [](const char* name, bool optional) noexcept {
                bool terminated{};
                for (Uint64 i = 0; i < 32; i++) {
                    const char value = name[i];
                    if (value == 0) { terminated = true; continue; }
                    if (terminated || !((value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
                        (value >= '0' && value <= '9') || value == '_' || value == '-' || value == '.')) return false;
                }
                return terminated && (optional || name[0] != 0) && name[0] != '.';
            };
            if (!valid_name(descriptor.Name, false) || !valid_name(descriptor.Dependency, true)) return false;
            switch (descriptor.Match) {
            case ABI::DriverMatch::None:
                if (descriptor.VendorId != 0 || descriptor.DeviceId != 0 || descriptor.Class != 0 ||
                    descriptor.Subclass != 0 || descriptor.ProgrammingInterface != 0) return false;
                break;
            case ABI::DriverMatch::PciId:
                if (descriptor.VendorId == 0 || descriptor.VendorId == 0xFFFF || descriptor.Class != 0 ||
                    descriptor.Subclass != 0 || descriptor.ProgrammingInterface != 0) return false;
                break;
            case ABI::DriverMatch::PciClass:
                if (descriptor.VendorId != 0 || descriptor.DeviceId != 0) return false;
                break;
            default: return false;
            }
            layout.Descriptor = &descriptor;
            return true;
        }

        [[nodiscard]] bool ValidateDynamic(DriverLayout& layout, const ELF::ProgramHeader& program) noexcept {
            if (program.Flags != (ELF::Read | ELF::Write) || program.MemorySize != program.FileSize || program.FileSize == 0 || program.FileSize % sizeof(ELF::DynamicEntry) != 0 || program.FileSize > PageSize) return false;
            const auto* bytes = FileAddress(layout, program.VirtualAddress, program.FileSize, ELF::Read | ELF::Write);
            if (bytes == nullptr || bytes != layout.Image.Data + program.Offset ||
                reinterpret_cast<Uint64>(bytes) % alignof(ELF::DynamicEntry) != 0) return false;

            const auto* entries = reinterpret_cast<const ELF::DynamicEntry*>(bytes);
            Uint64 rela{}, size{}, entry_size{};
            bool terminated{}, has_rela{}, has_size{}, has_entry_size{};
            for (Uint64 i = 0; i < program.FileSize / sizeof(ELF::DynamicEntry); i++) {
                const auto& entry = entries[i];
                if (entry.Tag == ELF::DynamicTag::Null) {
                    terminated = true;
                    break;
                }
                switch (entry.Tag) {
                case ELF::DynamicTag::Rela:
                    if (has_rela) return false;
                    has_rela = true;
                    rela = entry.Value;
                    break;
                case ELF::DynamicTag::RelaSize:
                    if (has_size) return false;
                    has_size = true;
                    size = entry.Value;
                    break;
                case ELF::DynamicTag::RelaEntrySize:
                    if (has_entry_size) return false;
                    has_entry_size = true;
                    entry_size = entry.Value;
                    break;
                case ELF::DynamicTag::Hash:
                case ELF::DynamicTag::StringTable:
                case ELF::DynamicTag::SymbolTable:
                case ELF::DynamicTag::StringTableSize:
                case ELF::DynamicTag::SymbolEntrySize:
                case ELF::DynamicTag::Symbolic:
                case ELF::DynamicTag::BindNow:
                    break;
                case ELF::DynamicTag::Flags:
                    if ((entry.Value & ~Uint64{ 10 }) != 0) return false;
                    break;
                case ELF::DynamicTag::Flags1:
                    if ((entry.Value & ~Uint64{ 1 }) != 0) return false;
                    break;
                case ELF::DynamicTag::RelaCount:
                    if (entry.Value > MaximumRelocations) return false;
                    break;
                default: return false;
                }
            }

            if (!terminated || !has_rela || !has_size || !has_entry_size || entry_size != sizeof(ELF::Rela) ||
                size == 0 || size % entry_size != 0 || size / entry_size > MaximumRelocations) return false;
            layout.Relocations = reinterpret_cast<const ELF::Rela*>(FileAddress(layout, rela, size, ELF::Read));
            if (layout.Relocations == nullptr || reinterpret_cast<Uint64>(layout.Relocations) % alignof(ELF::Rela) != 0) return false;            
            layout.RelocationCount = size / entry_size;

            for (Uint64 i = 0; i < layout.RelocationCount; i++) {
                const auto& relocation = layout.Relocations[i];
                if (ELF::RelocationType(relocation.Information) != static_cast<Uint32>(ELF::Amd64Relocation::Relative) ||
                    ELF::RelocationSymbol(relocation.Information) != 0 || relocation.Offset % sizeof(Uint64) != 0 || 
                    FindSegment(layout, relocation.Offset, sizeof(Uint64), ELF::Read | ELF::Write) == nullptr ||
                    relocation.Addend < 0) return false;
                const Uint64 addend = static_cast<Uint64>(relocation.Addend);
                if (FindSegment(layout, addend, 1, ELF::Read) == nullptr &&
                    FindSegment(layout, addend, 1, ELF::Read | ELF::Execute) == nullptr &&
                    FindSegment(layout, addend, 1, ELF::Read | ELF::Write) == nullptr) return false;
                for (Uint64 previous = 0; previous < i; previous++) {
                    if (layout.Relocations[previous].Offset == relocation.Offset) return false;
                }
            }

            return true;
        }

        [[nodiscard]] bool Inspect(ExecutableImageView image, DriverLayout& layout) noexcept {
            if (!image.IsValid() || image.Size < sizeof(ELF::Header) || image.Size > 4 * MaximumImageBytes ||
                reinterpret_cast<Uint64>(image.Data) % alignof(ELF::Header) != 0) return false;            
            const auto& header = *reinterpret_cast<const ELF::Header*>(image.Data);
            const auto* id = header.Identification;
            if (id[0] != ELF::Magic0 || id[1] != ELF::Magic1 || id[2] != ELF::Magic2 || id[3] != ELF::Magic3 ||
                id[4] != ELF::Class64 || id[5] != ELF::LittleEndian || id[6] != ELF::CurrentVersion ||
                header.Type != ELF::FileType::Dynamic || header.MachineValue != ELF::Machine::AMD64 ||
                header.Version != ELF::CurrentVersion || header.HeaderSize != sizeof(ELF::Header) ||
                header.ProgramHeaderEntrySize != sizeof(ELF::ProgramHeader) || header.ProgramHeaderCount == 0 ||
                header.ProgramHeaderCount > 16 || header.ProgramHeaderOffset % alignof(ELF::ProgramHeader) != 0 ||
                !RangeInside(header.ProgramHeaderOffset, header.ProgramHeaderCount * sizeof(ELF::ProgramHeader), image.Size)) return false;

            layout.Image = image;
            layout.Programs = reinterpret_cast<const ELF::ProgramHeader*>(image.Data + header.ProgramHeaderOffset);
            layout.ProgramCount = header.ProgramHeaderCount;
            layout.Entry = header.Entry;
            const ELF::ProgramHeader* descriptor{};
            const ELF::ProgramHeader* dynamic{};
            Uint64 extent{};
            bool has_text{};
            for (Uint64 i = 0; i < layout.ProgramCount; i++) {
                const auto& program = layout.Programs[i];
                if (!RangeInside(program.Offset, program.FileSize, image.Size)) return false;
                if (program.Type == static_cast<ELF::ProgramType>(ABI::DriverDescriptorProgramType)) {
                    if (descriptor != nullptr) return false;
                    descriptor = &program;
                    continue;
                }
                if (program.Type == ELF::ProgramType::Dynamic) {
                    if (dynamic != nullptr) return false;
                    dynamic = &program;
                    continue;
                }
                if (program.Type != ELF::ProgramType::Load) return false;
                if (program.Flags != ELF::Read && program.Flags != (ELF::Read | ELF::Write) && program.Flags != (ELF::Read | ELF::Execute)) return false;
                if (program.MemorySize == 0 || program.FileSize > program.MemorySize || program.Alignment != PageSize || program.VirtualAddress % PageSize != 0 ||
                    program.Offset % PageSize != 0 || !RangeInside(program.VirtualAddress, program.MemorySize, MaximumImageBytes)) return false;
                
                Uint64 end{};
                if (!AlignUp(program.VirtualAddress + program.MemorySize, PageSize, end) || program.VirtualAddress < extent) return false;
                extent = end;
                if (program.Flags == (ELF::Read | ELF::Execute)) has_text = true;
            }

            layout.PageCount = extent / PageSize;
            return has_text && descriptor != nullptr && dynamic != nullptr && 
                FindSegment(layout, header.Entry, 1, ELF::Read | ELF::Execute, true) != nullptr &&
                ValidateDescriptor(layout, *descriptor) && ValidateDynamic(layout, *dynamic);
        }

        bool Log(const char* msg) noexcept {
            if (msg == nullptr) return false;
            Diagnostics::Write(msg);
            return true;
        }
        
#if ZOS_INTEGRATION_TESTS
        bool RejectLog(const char*) noexcept { return false; }
#endif

        void Require(bool condition, const char* reason) noexcept {
            if (!condition) Diagnostics::Fatal("Drivers", reason);
        }
    }

    void DriverImage::Rollback(Memory::State& memory) noexcept {
        const Uint64 pages = m_Reservation.PageCount();
        for (Uint64 i = 0; i < pages; i++) {
            if (!m_Mapped[i]) continue;
            Require(memory.KernelPageMap.UnmapPage(m_Reservation.Base() + i * PageSize) == MappingError::Success, "Driver unmap rollback failed.");
            m_Mapped[i] = false;
        }

        for (Uint64 i = 0; i < pages; i++) {
            if (!m_Protected[i]) continue;
            Require(memory.KernelPageMap.SetDirectMapWritable(m_Backing.Base() + i * PageSize, true) == MappingError::Success, "Driver direct-map rollback failed.");
            const auto restored = memory.KernelPageMap.Translate(Layout::DirectMapAddress(m_Backing.Base() + i * PageSize));
            Require(restored.Mapped && restored.Options.Access == DirectAccess, "Driver direct-map rollback permissions invalid.");
            m_Protected[i] = false;
        }

        if (m_Backing.IsValid())
            Require(memory.Physical.Release(m_Backing) == PhysicalAllocationError::Success, "Driver backing rollback failed.");
        if (m_Reservation.IsValid())
            Require(memory.KernelAddresses.Release(m_Reservation) == VirtualAllocationError::Success, "Driver reservation rollback failed.");

        m_Context = {};
        m_ExecutableCount = 0;
    }

    DriverImage::LoadResult DriverImage::Load(Memory::State& memory, ExecutableImageView image, ABI::DriverLog log) noexcept {
        Require(!IsLoaded() && !m_Reservation.IsValid() && !m_Backing.IsValid() && memory.KernelPageMap.IsActive(), "Invalid driver load state.");
        DriverLayout layout{};
        if (!Inspect(image, layout)) return LoadResult::InvalidImage;
        if (memory.KernelAddresses.Reserve(layout.PageCount, m_Reservation) != VirtualAllocationError::Success)
            return LoadResult::AllocationFailed;

        const auto fail = [&](LoadResult result) noexcept {
            Rollback(memory);
            return result;
        };

        PhysicalAllocationConstraints constraints{};
        constraints.MaximumAddress = PhysicalAddress(Layout::DirectMapSize - 1);
        if (memory.Physical.AllocateContiguous(layout.PageCount, m_Backing, constraints) != PhysicalAllocationError::Success)
            return fail(LoadResult::AllocationFailed);

        for (Uint64 i = 0; i < layout.PageCount; i++) {
            const PhysicalAddress physical = m_Backing.Base() + i * PageSize;
            const auto mapping = memory.KernelPageMap.Translate(Layout::DirectMapAddress(physical));
            Require(mapping.Mapped && mapping.Physical == physical && mapping.Options.Access == DirectAccess &&
                mapping.Options.Cache == CachePolicy::WriteBack, "Unexpected driver backing alias.");
        }

        const Uint64 base = m_Reservation.Base().Value();
        auto* backing = reinterpret_cast<Uint8*>(Layout::DirectMapAddress(m_Backing.Base()).Value());
        for (Uint64 i = 0; i < m_Backing.SizeBytes(); i++) backing[i] = 0;
        for (Uint64 i = 0; i < layout.ProgramCount; i++) {
            const auto& program = layout.Programs[i];
            if (program.Type != ELF::ProgramType::Load) continue;
            for (Uint64 offset = 0; offset < program.FileSize; offset++) 
                backing[program.VirtualAddress + offset] = image.Data[program.Offset + offset];
        }
        for (Uint64 i = 0; i < layout.RelocationCount; i++) {
            const auto& relocation = layout.Relocations[i];
            *reinterpret_cast<Uint64*>(backing + relocation.Offset) = base + static_cast<Uint64>(relocation.Addend);
        }

        for (Uint64 i = 0; i < layout.ProgramCount; i++) {
            const auto& program = layout.Programs[i];
            if (program.Type != ELF::ProgramType::Load) continue;
            MappingOptions options{ .Access = PageAccess::Read | PageAccess::Global };
            if ((program.Flags & ELF::Write) != 0) options.Access |= PageAccess::Write;
            if ((program.Flags & ELF::Execute) != 0) options.Access |= PageAccess::Execute;

            for (Uint64 offset = 0; offset < program.MemorySize; offset += PageSize) {
                const Uint64 rva = program.VirtualAddress + offset;
                const Uint64 page = rva / PageSize;
                const auto physical = m_Backing.Base() + rva;
                if ((program.Flags & ELF::Write) == 0) {
                    if (memory.KernelPageMap.SetDirectMapWritable(physical, false) != MappingError::Success)
                        return fail(LoadResult::MappingFailed);
                    m_Protected[page] = true;
                }
                if (memory.KernelPageMap.MapPage(m_Reservation.Base() + rva, physical, options) != MappingError::Success)
                    return fail(LoadResult::MappingFailed);
                m_Mapped[page] = true;

                const auto mapped = memory.KernelPageMap.Translate(m_Reservation.Base() + rva);
                const auto direct = memory.KernelPageMap.Translate(Layout::DirectMapAddress(physical));
                const PageAccess alias_access = m_Protected[page] ? PageAccess::Read | PageAccess::Global : DirectAccess;
                
                Require(mapped.Mapped && mapped.Physical == physical && mapped.Options.Access == options.Access &&
                    direct.Mapped && direct.Physical == physical && direct.Options.Access == alias_access, "Driver mapping permissions invalid.");
            }
        }

        m_Context = { .Log = log };
        ABI::DriverInterface interface{};
        const auto entry = reinterpret_cast<ABI::DriverEntry>(base + layout.Entry);
        if (entry(&m_Context, &interface) != ABI::DriverStatus::Success) return fail(LoadResult::EntryRejected);
        const auto executable = [&](Uint64 address) noexcept {
            return address >= base && FindSegment(layout, address - base, 1, ELF::Read | ELF::Execute, true) != nullptr;
        };
        const bool binds = layout.Descriptor->Match != ABI::DriverMatch::None;
        if (interface.Size != sizeof(interface) || interface.AbiVersion != ABI::DriverAbiVersion ||
            !executable(reinterpret_cast<Uint64>(interface.Probe)) ||
            (binds && (!executable(reinterpret_cast<Uint64>(interface.AddDevice)) ||
                !executable(reinterpret_cast<Uint64>(interface.ProbeDevice)) ||
                (interface.DescribeDevice != nullptr && !executable(reinterpret_cast<Uint64>(interface.DescribeDevice))))) ||
            (!binds && (interface.AddDevice != nullptr || interface.ProbeDevice != nullptr || interface.DescribeDevice != nullptr)))
            return fail(LoadResult::InvalidInterface);
        for (Uint64 i = 0; i < layout.ProgramCount; i++) {
            const auto& program = layout.Programs[i];
            if (program.Type == ELF::ProgramType::Load && program.Flags == (ELF::Read | ELF::Execute) && program.FileSize != 0)
                m_ExecutableRanges[m_ExecutableCount++] = { base + program.VirtualAddress, program.FileSize };
        }
        m_Interface = interface;
        return LoadResult::Success;
    }

    const ABI::DriverDescriptor* DriverImage::InspectDescriptor(Executables::ExecutableImageView image) noexcept {
        DriverLayout layout{};
        return Inspect(image, layout) ? layout.Descriptor : nullptr;
    }

    bool DriverImage::AddDevice(const ABI::PciDeviceInformation& information, const ABI::DeviceResources& resources, unsigned long long& context) const noexcept {
        return IsLoaded() && m_Interface.AddDevice != nullptr &&
            m_Interface.AddDevice(&information, &resources, &context) == ABI::DriverStatus::Success;
    }

    bool DriverImage::ProbeDevice(const ABI::PciDeviceInformation& information, unsigned long long context) const noexcept {
        return IsLoaded() && m_Interface.ProbeDevice != nullptr && m_Interface.ProbeDevice(&information, context);
    }

    bool DriverImage::IsExecutable(Uint64 address) const noexcept {
        for (Uint32 i = 0; i < m_ExecutableCount; i++) {
            const auto& range = m_ExecutableRanges[i];
            if (address >= range.Base && address - range.Base < range.Length) return true;
        }
        return false;
    }

    bool DriverImage::DescribeDevice(const ABI::PciDeviceInformation& information, unsigned long long context, ABI::DeviceInterfaceSet& interfaces) const noexcept {
        interfaces = {};
        if (!IsLoaded() || m_Interface.AddDevice == nullptr) return false;
        if (m_Interface.DescribeDevice == nullptr) return true;

        ABI::DeviceInterfaceSet proposed{};
        if (!m_Interface.DescribeDevice(&information, context, &proposed) ||
            !Devices::ValidateInterfaces(proposed, [this](ABI::DeviceDiagnosticQuery query) noexcept {
                return IsExecutable(reinterpret_cast<Uint64>(query));
            })) return false;

        interfaces = proposed;
        return true;
    }

    bool DriverImage::VerifyLoadedProbe() const noexcept {
        return IsLoaded() && m_Interface.Probe() == ABI::DriverProbeValue;
    }

    void DriverImage::Initialize(Memory::State& memory, ExecutableImageView image) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        Require(memory.KernelPageMap.IsActive() && !IsLoaded(), "Invalid driver initialization state.");
#if ZOS_INTEGRATION_TESTS
        Require(image.IsValid() && image.Size >= sizeof(ELF::Header), "Missing boot driver image.");
        Require(Load(memory, { image.Data, sizeof(ELF::Header) - 1}, &Log) == LoadResult::InvalidImage, "Truncated driver accepted");
        DriverLayout layout{};
        Require(Inspect(image, layout), "Boot driver admission failed.");
        void* storage{};
        Require(memory.Heap.Allocate(image.Size, storage) == KernelHeapError::Success, "Driver admission probe allocation failed.");
        auto* bytes = static_cast<Uint8*>(storage);
        for (Uint64 i = 0; i < image.Size; i++) bytes[i] = image.Data[i];
        const ExecutableImageView copy{ bytes, image.Size };
        auto* header = reinterpret_cast<ELF::Header*>(bytes);
        auto* programs = reinterpret_cast<ELF::ProgramHeader*>(bytes + header->ProgramHeaderOffset);
        for (Uint64 i = 0; i < layout.ProgramCount; i++) {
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
            }
            if (program.Type == ELF::ProgramType::Dynamic) {
                auto* entry = reinterpret_cast<ELF::DynamicEntry*>(bytes + program.Offset);
                const auto tag = entry->Tag;
                entry->Tag = ELF::DynamicTag::Needed;
                Require(Load(memory, copy, &Log) == LoadResult::InvalidImage, "Unexpected driver dependency accepted.");
                entry->Tag = tag;
            }
        }

        const Uint64 relocation_offset = reinterpret_cast<const Uint8*>(layout.Relocations) - image.Data;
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
#endif
        Require(Load(memory, image, &Log) == LoadResult::Success, "Boot driver load failed.");
        Require(m_Interface.Probe() == ABI::DriverProbeValue, "Relocated driver callback failed.");
#if ZOS_INTEGRATION_TESTS
        Diagnostics::Write("[zOS/Step28] Native driver entry, relocation, permissions, and rollback verified.\n");
#endif
    }
}
