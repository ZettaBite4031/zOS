#include <Kernel/Modules/ModuleManager.hpp>

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/ELF.hpp>
#include <Kernel/Executables/UserExecutableLoader.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Runtime/New.hpp>

namespace Zos::Kernel::Modules {
    namespace {
        using namespace Memory;
        using namespace Executables;

        inline constexpr Uint64 MaximumDynamicEntries{ 1024 };
        inline constexpr Uint64 MaximumDynamicSymbols{ 4096 };
        inline constexpr Uint32 KnownProgramFlags{ ELF::ProgramFlag::Read | ELF::ProgramFlag::Write | ELF::ProgramFlag::Execute };

        struct ImageLayout final {
            const Uint8* Bytes{};
            Uint64 Size{};
            const ELF::Header* Header{};
            const ELF::ProgramHeader* Programs{};
            const ELF::DynamicEntry* Dynamic{};
            Uint64 DynamicCount{};
            bool HasDynamic{};
        };

        struct DynamicInfo final {
            const ELF::Symbol* Symbols{};
            const char* Strings{};
            const ELF::Rela* Relocations{};
            const ELF::Rela* JumpRelocations{};
            const Uint32* Hash{};
            Uint64 StringBytes{};
            Uint64 SymbolCount{};
            Uint64 RelocationCount{};
            Uint64 JumpRelocationCount{};
            Uint64 Needed[MaximumModuleDependencies]{};
            Uint64 NeededCount{};
            Uint64 Soname{};
            Uint64 Init{};
            Uint64 Fini{};
            Uint64 InitArray{};
            Uint64 InitArrayBytes{};
            Uint64 FiniArray{};
            Uint64 FiniArrayBytes{};
            bool HasSoname{};
        };

        struct SegmentPlan final {
            Uint64 Virtual{};
            Uint64 Offset{};
            Uint64 FileSize{};
            Uint64 MemorySize{};
            Uint64 PageCount{};
            MappingOptions Mapping{};
        };

        [[nodiscard]] constexpr bool RangeInside(Uint64 offset, Uint64 size, Uint64 total) noexcept {
            return offset <= total && size <= total - offset;
        }

        [[nodiscard]] constexpr bool IsPowerOfTwo(Uint64 value) noexcept {
            return value != 0 && (value & (value - 1)) == 0;
        }

        [[nodiscard]] constexpr bool AlignUp(Uint64 value, Uint64 alignment, Uint64& result) noexcept {
            if (!IsPowerOfTwo(alignment)) return false;
            const Uint64 mask = alignment - 1;
            if (value > MaximumValue - mask) return false;
            result = (value + mask) & ~mask;
            return true;
        }

        [[nodiscard]] constexpr bool AddSigned(Uint64 base, long long addend, Uint64& result) noexcept {
            if (addend >= 0) {
                const Uint64 value = static_cast<Uint64>(addend);
                if (value > MaximumValue - base) return false;
                result = base + value;
                return true;
            }
            const Uint64 magnitude = static_cast<Uint64>(-(addend + 1)) + 1;
            if (magnitude > base) return false;
            result = base - magnitude;
            return true;
        }

        [[nodiscard]] bool Equal(const char* left, const char* right, Uint64 limit) noexcept {
            if (left == nullptr || right == nullptr) return false;
            for (Uint64 index = 0; index < limit; index++) {
                if (left[index] != right[index]) return false;
                if (left[index] == '\0') return true;
            }
            return false;
        }

        [[nodiscard]] bool SameFamily(const char* left, const char* right) noexcept {
            if (left == nullptr || right == nullptr) return false;
            for (Uint64 i = 0; i < ABI::MaximumZdlNameBytes; i++) {
                const char left_value = left[i];
                const char right_value = right[i];
                if ((left_value == '@' || left_value == '\0') && (right_value == '@' || right_value == '\0')) return true;
                if (left_value != right_value || left_value == '\0') return false;
            }
            return false;
        }

        [[nodiscard]] bool CopyName(char* destination, Uint64 capacity, const char* source) noexcept {
            if (destination == nullptr || source == nullptr || capacity == 0) return false;
            for (Uint64 index = 0; index < capacity; index++) {
                destination[index] = source[index];
                if (source[index] == '\0') return index != 0;
            }
            destination[capacity - 1] = '\0';
            return false;
        }

        [[nodiscard]] const void* FilePointer(const ImageLayout& image, Uint64 virtual_address, Uint64 bytes) noexcept {
            for (Uint64 i = 0; i < image.Header->ProgramHeaderCount; i++) {
                const ELF::ProgramHeader& program = image.Programs[i];
                if (program.Type != ELF::ProgramType::Load || virtual_address < program.VirtualAddress) continue;

                const Uint64 relative = virtual_address - program.VirtualAddress;
                if (!RangeInside(relative, bytes, program.FileSize) || relative > MaximumValue - program.Offset || !RangeInside(program.Offset + relative, bytes, image.Size)) continue;
                return image.Bytes + program.Offset + relative;
            }
            return nullptr;
        }

        [[nodiscard]] const char* StringAt(const DynamicInfo& dynamic, Uint64 offset, Uint64 limit) noexcept {
            if (dynamic.Strings == nullptr || offset >= dynamic.StringBytes) return nullptr;
            const char* value = dynamic.Strings + offset;
            const Uint64 available = dynamic.StringBytes - offset;
            const Uint64 bound = available < limit ? available : limit;
            for (Uint64 index = 0; index < bound; index++) {
                if (value[index] == '\0') return index == 0 ? nullptr : value;
            }
            return nullptr;
        }

        [[nodiscard]] ModuleLoadError ParseImage(const ExecutableImageView& view, ELF::FileType type, ImageLayout& output) noexcept {
            const Uint64 maximum_bytes = type == ELF::FileType::Dynamic ? MaximumModuleFileBytes : MaximumStaticUserFileBytes;
            if (!view.IsValid() || view.Size < sizeof(ELF::Header) || view.Size > maximum_bytes) return ModuleLoadError::InvalidImage;

            const auto* header = reinterpret_cast<const ELF::Header*>(view.Data);
            if (header->Identification[0] != ELF::Magic0 || header->Identification[1] != ELF::Magic1 ||
                header->Identification[2] != ELF::Magic2 || header->Identification[3] != ELF::Magic3 ||
                header->Identification[4] != ELF::Class64 || header->Identification[5] != ELF::LittleEndian ||
                header->Identification[6] != ELF::CurrentVersion || header->Version != ELF::CurrentVersion ||
                header->HeaderSize != sizeof(ELF::Header) || header->Type != type)
                return ModuleLoadError::UnsupportedFormat;

            if (header->MachineValue != ELF::Machine::AMD64)
                return ModuleLoadError::UnsupportedMachine;

            if (header->ProgramHeaderEntrySize != sizeof(ELF::ProgramHeader) || header->ProgramHeaderCount == 0 || header->ProgramHeaderCount > 64 ||
                !RangeInside(header->ProgramHeaderOffset, static_cast<Uint64>(header->ProgramHeaderCount) * sizeof(ELF::ProgramHeader), view.Size))
                return ModuleLoadError::InvalidImage;

            output.Bytes = view.Data;
            output.Size = view.Size;
            output.Header = header;
            output.Programs = reinterpret_cast<const ELF::ProgramHeader*>(view.Data + header->ProgramHeaderOffset);

            for (Uint64 i = 0; i < header->ProgramHeaderCount; i++) {
                const ELF::ProgramHeader& program = output.Programs[i];
                if (program.Type == ELF::ProgramType::Interpreter || program.Type == ELF::ProgramType::Tls)
                    return ModuleLoadError::UnsupportedProgramHeader;

                if (program.Type == ELF::ProgramType::Dynamic) {
                    if (output.HasDynamic || program.FileSize == 0 || (program.FileSize % sizeof(ELF::DynamicEntry)) != 0 ||
                        !RangeInside(program.Offset, program.FileSize, view.Size)) return ModuleLoadError::InvalidDynamicTable;

                    output.Dynamic = reinterpret_cast<const ELF::DynamicEntry*>(view.Data + program.Offset);
                    output.DynamicCount = program.FileSize / sizeof(ELF::DynamicEntry);
                    output.HasDynamic = true;
                }
            }

            if (output.DynamicCount > MaximumDynamicEntries)
                return ModuleLoadError::ResourceLimitExceeded;

            if (type == ELF::FileType::Dynamic && !output.HasDynamic)
                return ModuleLoadError::InvalidDynamicTable;

            return ModuleLoadError::Success;
        }

        [[nodiscard]] ModuleLoadError ParseDynamic(const ImageLayout& image, DynamicInfo& output) noexcept {
            if (!image.HasDynamic) return ModuleLoadError::Success;

            Uint64 symbol_table{};
            Uint64 string_table{};
            Uint64 hash_table{};
            Uint64 relocation_table{};
            Uint64 relocation_bytes{};
            Uint64 jump_table{};
            Uint64 jump_bytes{};
            Uint64 symbol_entry_bytes{};
            Uint64 relocation_entry_bytes{};
            Uint64 plt_relocation_type{};
            bool terminated{};

            for (Uint64 index = 0; index < image.DynamicCount; index++) {
                const ELF::DynamicEntry& entry = image.Dynamic[index];
                if (entry.Tag == ELF::DynamicTag::Null) {
                    terminated = true;
                    break;
                }

                switch (entry.Tag) {
                case ELF::DynamicTag::Needed:
                    if (output.NeededCount >= MaximumModuleDependencies) return ModuleLoadError::ResourceLimitExceeded;
                    output.Needed[output.NeededCount++] = entry.Value;
                    break;
                case ELF::DynamicTag::Hash: hash_table = entry.Value; break;
                case ELF::DynamicTag::StringTable: string_table = entry.Value; break;
                case ELF::DynamicTag::SymbolTable: symbol_table = entry.Value; break;
                case ELF::DynamicTag::Rela: relocation_table = entry.Value; break;
                case ELF::DynamicTag::RelaSize: relocation_bytes = entry.Value; break;
                case ELF::DynamicTag::RelaEntrySize: relocation_entry_bytes = entry.Value; break;
                case ELF::DynamicTag::StringTableSize: output.StringBytes = entry.Value; break;
                case ELF::DynamicTag::SymbolEntrySize: symbol_entry_bytes = entry.Value; break;
                case ELF::DynamicTag::Soname: output.Soname = entry.Value; output.HasSoname = true; break;
                case ELF::DynamicTag::Init: output.Init = entry.Value; break;
                case ELF::DynamicTag::Fini: output.Fini = entry.Value; break;
                case ELF::DynamicTag::JumpRelocations: jump_table = entry.Value; break;
                case ELF::DynamicTag::PltRelocationSize: jump_bytes = entry.Value; break;
                case ELF::DynamicTag::PltRelocationType: plt_relocation_type = entry.Value; break;
                case ELF::DynamicTag::InitArray: output.InitArray = entry.Value; break;
                case ELF::DynamicTag::InitArraySize: output.InitArrayBytes = entry.Value; break;
                case ELF::DynamicTag::FiniArray: output.FiniArray = entry.Value; break;
                case ELF::DynamicTag::FiniArraySize: output.FiniArrayBytes = entry.Value; break;
                case ELF::DynamicTag::Rel:
                case ELF::DynamicTag::RelSize:
                case ELF::DynamicTag::RelEntrySize:
                case ELF::DynamicTag::TextRel:
                    return ModuleLoadError::UnsupportedRelocation;
                case ELF::DynamicTag::Flags:
                    if ((entry.Value & ELF::DynamicFlagTextRel) != 0) return ModuleLoadError::UnsupportedRelocation;
                    break;
                default: break;
                }
            }

            if (!terminated || string_table == 0 || symbol_table == 0 || hash_table == 0 ||
                output.StringBytes == 0 || symbol_entry_bytes != sizeof(ELF::Symbol))
                return ModuleLoadError::InvalidDynamicTable;

            output.Strings = static_cast<const char*>(FilePointer(image, string_table, output.StringBytes));
            output.Hash = static_cast<const Uint32*>(FilePointer(image, hash_table, 2 * sizeof(Uint32)));
            if (output.Strings == nullptr || output.Hash == nullptr)
                return ModuleLoadError::InvalidDynamicTable;

            output.SymbolCount = output.Hash[1];
            if (output.SymbolCount == 0 || output.SymbolCount > MaximumDynamicSymbols)
                return ModuleLoadError::ResourceLimitExceeded;

            output.Symbols = static_cast<const ELF::Symbol*>(FilePointer(image, symbol_table, output.SymbolCount * sizeof(ELF::Symbol)));
            if (output.Symbols == nullptr)
                return ModuleLoadError::InvalidDynamicTable;

            if ((relocation_bytes != 0 || relocation_table != 0) &&
                (relocation_table == 0 || relocation_entry_bytes != sizeof(ELF::Rela) || (relocation_bytes % sizeof(ELF::Rela)) != 0))
                return ModuleLoadError::InvalidDynamicTable;

            output.RelocationCount = relocation_bytes / sizeof(ELF::Rela);
            if (output.RelocationCount != 0)
                output.Relocations = static_cast<const ELF::Rela*>(FilePointer(image, relocation_table, relocation_bytes));

            if ((jump_bytes != 0 || jump_table != 0) &&
                (jump_table == 0 || plt_relocation_type != static_cast<Uint64>(ELF::DynamicTag::Rela) || (jump_bytes % sizeof(ELF::Rela)) != 0))
                return ModuleLoadError::InvalidDynamicTable;

            output.JumpRelocationCount = jump_bytes / sizeof(ELF::Rela);
            if (output.JumpRelocationCount != 0)
                output.JumpRelocations = static_cast<const ELF::Rela*>(FilePointer(image, jump_table, jump_bytes));

            if ((output.RelocationCount != 0 && output.Relocations == nullptr) ||
                (output.JumpRelocationCount != 0 && output.JumpRelocations == nullptr) ||
                output.RelocationCount + output.JumpRelocationCount > MaximumModuleRelocations ||
                (output.InitArrayBytes % sizeof(ABI::ModuleInitializer)) != 0 ||
                (output.FiniArrayBytes % sizeof(ABI::ModuleInitializer)) != 0 ||
                (output.InitArrayBytes != 0 && output.InitArray == 0) ||
                (output.FiniArrayBytes != 0 && output.FiniArray == 0))
                return ModuleLoadError::InvalidDynamicTable;

            for (Uint64 index = 0; index < output.NeededCount; index++)
                if (StringAt(output, output.Needed[index], ABI::MaximumZdlNameBytes) == nullptr)
                    return ModuleLoadError::InvalidDynamicTable;

            if (output.HasSoname && StringAt(output, output.Soname, ABI::MaximumZdlNameBytes) == nullptr)
                return ModuleLoadError::InvalidDynamicTable;

            return ModuleLoadError::Success;
        }

        [[nodiscard]] ModuleLoadError PlanSegments(const ImageLayout& image, SegmentPlan* plans, Uint64& count, Uint64& minimum, Uint64& maximum, Uint64& pages) noexcept {
            minimum = MaximumValue;
            maximum = 0;
            for (Uint64 i = 0; i < image.Header->ProgramHeaderCount; i++) {
                const ELF::ProgramHeader& program = image.Programs[i];
                if (program.Type != ELF::ProgramType::Load || program.MemorySize == 0) continue;

                if (count >= MaximumModuleSegments || program.FileSize > program.MemorySize ||
                    !RangeInside(program.Offset, program.FileSize, image.Size) ||
                    !VirtualAddress(program.VirtualAddress).IsPageAligned() || (program.Offset & (PageSize - 1)) != 0 ||
                    (program.Flags & ~KnownProgramFlags) != 0 || (program.Flags & ELF::ProgramFlag::Read) == 0 ||
                    ((program.Flags & ELF::ProgramFlag::Write) != 0 && (program.Flags & ELF::ProgramFlag::Execute) != 0))
                    return ModuleLoadError::InvalidImage;

                if (program.Alignment > 1 && (!IsPowerOfTwo(program.Alignment) || program.Alignment < PageSize ||
                    (program.VirtualAddress % program.Alignment) != (program.Offset % program.Alignment)))
                    return ModuleLoadError::InvalidImage;

                Uint64 end{};
                if (program.MemorySize > MaximumValue - program.VirtualAddress ||
                    !AlignUp(program.VirtualAddress + program.MemorySize, PageSize, end))
                    return ModuleLoadError::InvalidImage;

                const Uint64 segment_pages = (end - program.VirtualAddress) / PageSize;
                if (segment_pages == 0 || segment_pages > MaximumModulePages - pages)
                    return ModuleLoadError::ResourceLimitExceeded;

                for (Uint64 previous = 0; previous < count; previous++) {
                    const Uint64 previous_end = plans[previous].Virtual + plans[previous].PageCount * PageSize;
                    if (program.VirtualAddress < previous_end && plans[previous].Virtual < end)
                        return ModuleLoadError::InvalidImage;
                }

                PageAccess access = PageAccess::Read | PageAccess::User;
                if ((program.Flags & ELF::ProgramFlag::Write) != 0) access |= PageAccess::Write;
                if ((program.Flags & ELF::ProgramFlag::Execute) != 0) access |= PageAccess::Execute;

                plans[count++] = {
                    .Virtual = program.VirtualAddress,
                    .Offset = program.Offset,
                    .FileSize = program.FileSize,
                    .MemorySize = program.MemorySize,
                    .PageCount = segment_pages,
                    .Mapping = { .Access = access, .Cache = CachePolicy::WriteBack },
                };
                pages += segment_pages;

                if (program.VirtualAddress < minimum) minimum = program.VirtualAddress;
                if (end > maximum) maximum = end;
            }

            return count == 0 ? ModuleLoadError::InvalidImage : ModuleLoadError::Success;
        }

        [[nodiscard]] Uint8* ModulePointer(LoadedModule& module, Uint64 address, Uint64 bytes, bool writable) noexcept {
            for (Uint64 index = 0; index < module.SegmentCount; index++) {
                LoadedModuleSegment& segment = module.Segments[index];
                const Uint64 start = segment.Virtual.Base.Value();
                if (address < start || !RangeInside(address - start, bytes, segment.MemorySize) ||
                    (writable && !HasAccess(segment.Mapping.Access, PageAccess::Write))) continue;

                const VirtualAddress direct = Layout::DirectMapAddress(segment.Backing.Base());
                if (direct.IsNull()) return nullptr;

                return reinterpret_cast<Uint8*>(direct.Value() + address - start);
            }

            return nullptr;
        }

        [[nodiscard]] Uint8* ExecutablePointer(Processes::Process& process, Uint64 address, Uint64 bytes, bool writable) noexcept {
            if (bytes == 0 || (address & (PageSize - 1)) > PageSize - bytes) return nullptr;

            const auto translation = process.AddressSpace()->Translate(VirtualAddress(address));
            if (!translation.Mapped || !HasAccess(translation.Options.Access, PageAccess::Read) ||
                (writable && !HasAccess(translation.Options.Access, PageAccess::Write)) ||
                !HasAccess(translation.Options.Access, PageAccess::User)) return nullptr;

            const VirtualAddress direct = Layout::DirectMapAddress(translation.Physical);
            return direct.IsNull() ? nullptr : reinterpret_cast<Uint8*>(direct.Value());
        }

        [[nodiscard]] bool ExecutableAddress(const LoadedModule& module, Uint64 address) noexcept {
            for (Uint64 index = 0; index < module.SegmentCount; index++) {
                const LoadedModuleSegment& segment = module.Segments[index];
                const Uint64 start = segment.Virtual.Base.Value();

                if (HasAccess(segment.Mapping.Access, PageAccess::Execute) && address >= start && address - start < segment.MemorySize)
                    return true;
            }

            return false;
        }

        [[nodiscard]] const ModuleExport* FindExport(const LoadedModule& module, const char* name) noexcept {
            for (Uint64 index = 0; index < module.ExportCount; index++)
                if (Equal(module.Exports[index].Name, name, MaximumModuleSymbolNameBytes)) return &module.Exports[index];

            return nullptr;
        }

        [[nodiscard]] ModuleLoadError ResolveSymbol(const DynamicInfo& dynamic, const ELF::Symbol& symbol, Uint64 load_bias,
            const LoadedModule* modules, const Uint16* dependencies, Uint64 dependency_count, Uint64& result) noexcept {
            if (symbol.SectionIndex != ELF::UndefinedSection) {
                if (symbol.Value > MaximumValue - load_bias) return ModuleLoadError::InvalidRelocation;
                result = load_bias + symbol.Value;
                return ModuleLoadError::Success;
            }

            const char* name = StringAt(dynamic, symbol.Name, MaximumModuleSymbolNameBytes);
            if (name == nullptr) return ModuleLoadError::InvalidDynamicTable;

            bool found{};
            Uint64 address{};
            for (Uint64 index = 0; index < dependency_count; index++) {
                const LoadedModule& dependency = modules[dependencies[index]];
                const ModuleExport* candidate = FindExport(dependency, name);
                if (candidate == nullptr) continue;
                if (found && address != candidate->Address.Value()) return ModuleLoadError::AmbiguousSymbol;
                address = candidate->Address.Value();
                found = true;
            }

            if (!found) {
                if (ELF::Binding(symbol.Information) == ELF::SymbolBinding::Weak) {
                    result = 0;
                    return ModuleLoadError::Success;
                }
                return ModuleLoadError::SymbolNotFound;
            }

            result = address;
            return ModuleLoadError::Success;
        }

        template<typename Pointer>
        [[nodiscard]] ModuleLoadError ApplyRelocations(const ELF::Rela* relocations, Uint64 count, const DynamicInfo& dynamic, Uint64 load_bias, const LoadedModule* modules, const Uint16* dependencies, Uint64 dependency_count, Pointer pointer) noexcept {
            for (Uint64 index = 0; index < count; index++) {
                const ELF::Rela& relocation = relocations[index];
                const auto type = static_cast<ELF::Amd64Relocation>(ELF::RelocationType(relocation.Information));
                const Uint32 symbol_index = ELF::RelocationSymbol(relocation.Information);

                if (type == ELF::Amd64Relocation::None) continue;
                if (relocation.Offset > MaximumValue - load_bias) return ModuleLoadError::InvalidRelocation;

                const Uint64 target_address = load_bias + relocation.Offset;
                if ((target_address & (alignof(Uint64) - 1)) != 0) return ModuleLoadError::InvalidRelocation;

                auto* target = reinterpret_cast<Uint64*>(pointer(target_address, sizeof(Uint64), true));
                if (target == nullptr) return ModuleLoadError::InvalidRelocation;

                Uint64 value{};
                if (type == ELF::Amd64Relocation::Relative) {
                    if (symbol_index != 0) return ModuleLoadError::InvalidRelocation;
                    if (!AddSigned(load_bias, relocation.Addend, value)) return ModuleLoadError::InvalidRelocation;
                } else if (type == ELF::Amd64Relocation::Absolute64 || type == ELF::Amd64Relocation::GlobDat ||
                    type == ELF::Amd64Relocation::JumpSlot) {
                    if (symbol_index >= dynamic.SymbolCount) return ModuleLoadError::InvalidRelocation;

                    const ModuleLoadError resolve_error = ResolveSymbol(dynamic, dynamic.Symbols[symbol_index], load_bias, modules, dependencies, dependency_count, value);
                    if (resolve_error != ModuleLoadError::Success) return resolve_error;
                    if (type == ELF::Amd64Relocation::Absolute64 && !AddSigned(value, relocation.Addend, value))
                        return ModuleLoadError::InvalidRelocation;
                } else {
                    return ModuleLoadError::UnsupportedRelocation;
                }
                if (value != 0 && (value >= 0x0000800000000000ULL || !Architecture::AMD64::PageMap::IsCanonical(VirtualAddress(value))))
                    return ModuleLoadError::InvalidRelocation;

                *target = value;
            }

            return ModuleLoadError::Success;
        }

        [[nodiscard]] ModuleLoadError ReadDescriptor(const ImageLayout& image, const DynamicInfo& dynamic,
            ABI::ZdlDescriptor& descriptor) noexcept {
            for (Uint64 index = 0; index < dynamic.SymbolCount; index++) {
                const ELF::Symbol& symbol = dynamic.Symbols[index];
                const char* name = StringAt(dynamic, symbol.Name, MaximumModuleSymbolNameBytes);
                if (name == nullptr || !Equal(name, "__zos_zdl_descriptor", MaximumModuleSymbolNameBytes)) continue;
                if (symbol.SectionIndex == ELF::UndefinedSection || symbol.Size != sizeof(ABI::ZdlDescriptor))
                    return ModuleLoadError::InvalidMetadata;

                const auto* source = static_cast<const ABI::ZdlDescriptor*>(FilePointer(image, symbol.Value, sizeof(descriptor)));
                if (source == nullptr) return ModuleLoadError::InvalidMetadata;

                descriptor = *source;
                return ModuleLoadError::Success;
            }

            return ModuleLoadError::InvalidMetadata;
        }
    }

    ModuleLoadError ModuleManager::Initialize(Processes::Process& process, PhysicalMemoryManager& physical_memory, KernelHeap& heap) noexcept {
        if (IsInitialized()) return ModuleLoadError::AlreadyInitialized;
        if (!process.OwnsAddressSpace() || process.AddressSpace() == nullptr || !physical_memory.IsInitialized() ||
            !physical_memory.IsMetadataAccessPromoted() || !heap.IsInitialized()) return ModuleLoadError::InvalidDependency;
        if (m_Addresses.InitializeRuntime(Layout::UserModuleSpan(), heap) != VirtualAllocationError::Success)
            return ModuleLoadError::AddressReservationFailed;

        m_Process = &process;
        m_PhysicalMemory = &physical_memory;
        return ModuleLoadError::Success;
    }

    ModuleLoadError ModuleManager::LoadDependency(const char* name, const ModuleRepository& repository, Uint64 depth, Uint16& output_index) noexcept {
        if (depth > MaximumModuleDepth) return ModuleLoadError::DependencyDepthExceeded;

        for (Uint64 index = 0; index < m_ModuleCount; index++) {
            LoadedModule& existing = m_Modules[index];
            if (Equal(existing.Name, name, ABI::MaximumZdlNameBytes)) {
                if (existing.State == ModuleState::Loading) return ModuleLoadError::DependencyCycle;
                if (existing.State != ModuleState::Loaded) return ModuleLoadError::InvalidDependency;

                output_index = static_cast<Uint16>(index);
                return ModuleLoadError::Success;
            }

            if (SameFamily(existing.Name, name)) return ModuleLoadError::VersionConflict;
        }

        if (m_ModuleCount >= MaximumProcessModules) return ModuleLoadError::ResourceLimitExceeded;
        const ModuleImage* source = repository.Find(name);
        if (source == nullptr || !source->Image.IsValid()) return ModuleLoadError::DependencyNotFound;

        ImageLayout image{};
        ModuleLoadError error = ParseImage(source->Image, ELF::FileType::Dynamic, image);
        if (error != ModuleLoadError::Success) return error;

        DynamicInfo dynamic{};
        error = ParseDynamic(image, dynamic);
        if (error != ModuleLoadError::Success) return error;
        if (!dynamic.HasSoname || !Equal(StringAt(dynamic, dynamic.Soname, ABI::MaximumZdlNameBytes), name, ABI::MaximumZdlNameBytes))
            return ModuleLoadError::NameMismatch;

        ABI::ZdlDescriptor descriptor{};
        error = ReadDescriptor(image, dynamic, descriptor);
        if (error != ModuleLoadError::Success) return error;

        if (descriptor.Magic != ABI::ZdlDescriptorMagic || descriptor.FormatVersion != ABI::ZdlFormatVersion ||
            descriptor.Kind != ABI::ModuleKind::UserDynamicLibrary || descriptor.AbiMajor != ABI::ZdlAbiMajor ||
            descriptor.AbiMinor > ABI::ZdlAbiMinor || descriptor.RequiredFeatures != 0)
            return ModuleLoadError::InvalidMetadata;

        for (Uint64 index = 0; index < 4; index++)
            if (descriptor.Reserved[index] != 0) return ModuleLoadError::InvalidMetadata;

        if (!Equal(descriptor.Name, name, ABI::MaximumZdlNameBytes) ||
            descriptor.Version.Major != source->Version.Major || descriptor.Version.Minor != source->Version.Minor ||
            descriptor.Version.Patch != source->Version.Patch || descriptor.Version.Reserved != 0 || source->Version.Reserved != 0)
            return ModuleLoadError::NameMismatch;

        SegmentPlan plans[MaximumModuleSegments]{};
        Uint64 plan_count{};
        Uint64 minimum{};
        Uint64 maximum{};
        Uint64 pages{};
        error = PlanSegments(image, plans, plan_count, minimum, maximum, pages);
        if (error != ModuleLoadError::Success) return error;

        if (pages > MaximumModulePages || pages > MaximumProcessModulePages - m_ModulePages)
            return ModuleLoadError::ResourceLimitExceeded;

        const Uint64 record_index = m_ModuleCount++;
        LoadedModule& module = m_Modules[record_index];
        module.State = ModuleState::Loading;
        if (!CopyName(module.Name, ABI::MaximumZdlNameBytes, name)) return ModuleLoadError::InvalidMetadata;
        module.Version = descriptor.Version;

        const Uint64 reservation_pages = (maximum - minimum) / PageSize;
        if (reservation_pages == 0 || reservation_pages > MaximumModulePages)
            return ModuleLoadError::ResourceLimitExceeded;

        if (m_Addresses.Reserve(reservation_pages, module.Reservation) != VirtualAllocationError::Success)
            return ModuleLoadError::AddressReservationFailed;

        if (module.Reservation.Base().Value() < minimum)
            return ModuleLoadError::AddressReservationFailed;

        module.LoadBias = VirtualAddress(module.Reservation.Base().Value() - minimum);
        for (Uint64 index = 0; index < plan_count; index++) {
            const SegmentPlan& plan = plans[index];
            LoadedModuleSegment& segment = module.Segments[module.SegmentCount++];
            segment.Virtual = VirtualSpan{ VirtualAddress(module.LoadBias.Value() + plan.Virtual), plan.PageCount };
            segment.Mapping = plan.Mapping;
            segment.FileSize = plan.FileSize;
            segment.MemorySize = plan.MemorySize;
            if (m_PhysicalMemory->AllocateContiguous(plan.PageCount, segment.Backing) != PhysicalAllocationError::Success)
                return ModuleLoadError::AllocationFailed;

            const VirtualAddress direct = Layout::DirectMapAddress(segment.Backing.Base());
            if (direct.IsNull()) return ModuleLoadError::DirectMapUnavailable;

            auto* destination = reinterpret_cast<Uint8*>(direct.Value());
            for (Uint64 byte = 0; byte < segment.Backing.SizeBytes(); byte++) destination[byte] = 0;
            for (Uint64 byte = 0; byte < plan.FileSize; byte++) destination[byte] = image.Bytes[plan.Offset + byte];
        }

        for (Uint64 index = 0; index < dynamic.SymbolCount; index++) {
            const ELF::Symbol& symbol = dynamic.Symbols[index];
            if (symbol.SectionIndex == ELF::UndefinedSection ||
                (ELF::Binding(symbol.Information) != ELF::SymbolBinding::Global && ELF::Binding(symbol.Information) != ELF::SymbolBinding::Weak) ||
                (ELF::Type(symbol.Information) != ELF::SymbolType::Function && ELF::Type(symbol.Information) != ELF::SymbolType::Object)) continue;

            const char* symbol_name = StringAt(dynamic, symbol.Name, MaximumModuleSymbolNameBytes);
            if (symbol_name == nullptr) return ModuleLoadError::InvalidDynamicTable;
            if (module.ExportCount >= MaximumModuleExports) return ModuleLoadError::ResourceLimitExceeded;

            ModuleExport& export_symbol = module.Exports[module.ExportCount++];
            if (!CopyName(export_symbol.Name, MaximumModuleSymbolNameBytes, symbol_name)) return ModuleLoadError::InvalidDynamicTable;
            if (symbol.Value > MaximumValue - module.LoadBias.Value()) return ModuleLoadError::InvalidDynamicTable;

            export_symbol.Address = VirtualAddress(module.LoadBias.Value() + symbol.Value);
            if (ModulePointer(module, export_symbol.Address.Value(), symbol.Size == 0 ? 1 : symbol.Size, false) == nullptr)
                return ModuleLoadError::InvalidDynamicTable;
        }

        for (Uint64 index = 0; index < dynamic.NeededCount; index++) {
            Uint16 dependency{};
            error = LoadDependency(StringAt(dynamic, dynamic.Needed[index], ABI::MaximumZdlNameBytes), repository, depth + 1, dependency);
            if (error != ModuleLoadError::Success) return error;

            module.Dependencies[module.DependencyCount++] = dependency;
        }

        auto module_pointer = [&](Uint64 address, Uint64 bytes, bool writable) noexcept -> Uint8* {
            return ModulePointer(module, address, bytes, writable);
        };

        error = ApplyRelocations(dynamic.Relocations, dynamic.RelocationCount, dynamic, module.LoadBias.Value(),
            m_Modules, module.Dependencies, module.DependencyCount, module_pointer);

        if (error == ModuleLoadError::Success)
            error = ApplyRelocations(dynamic.JumpRelocations, dynamic.JumpRelocationCount, dynamic, module.LoadBias.Value(),
                m_Modules, module.Dependencies, module.DependencyCount, module_pointer);

        if (error != ModuleLoadError::Success) return error;

        for (Uint64 index = 0; index < module.SegmentCount; index++) {
            LoadedModuleSegment& segment = module.Segments[index];
            if (m_Process->AddressSpace()->MapRange(segment.Virtual.Base, segment.Backing.Base(), segment.Virtual.PageCount,
                segment.Mapping) != Architecture::AMD64::MappingError::Success)
                return ModuleLoadError::MappingFailed;
        }

        auto append_initializer = [&](Uint64 address) noexcept -> bool {
            if (address == 0) return true;
            if (m_InitializerCount >= ABI::MaximumModuleInitializers || !ExecutableAddress(module, address)) return false;
            m_Initializers[m_InitializerCount++] = reinterpret_cast<ABI::ModuleInitializer>(address);
            return true;
        };

        auto append_finalizer = [&](Uint64 address) noexcept -> bool {
            if (address == 0) return true;
            if (m_FinalizerCount >= ABI::MaximumModuleInitializers || !ExecutableAddress(module, address)) return false;
            m_Finalizers[m_FinalizerCount++] = reinterpret_cast<ABI::ModuleInitializer>(address);
            return true;
        };

        Uint64 init_address{};
        Uint64 fini_address{};
        if ((dynamic.Init != 0 && (dynamic.Init > MaximumValue - module.LoadBias.Value() ||
                (init_address = module.LoadBias.Value() + dynamic.Init) == 0)) ||
            (dynamic.Fini != 0 && (dynamic.Fini > MaximumValue - module.LoadBias.Value() ||
                (fini_address = module.LoadBias.Value() + dynamic.Fini) == 0)))
            return ModuleLoadError::InvalidDynamicTable;

        if (!append_initializer(init_address) || !append_finalizer(fini_address))
            return ModuleLoadError::ResourceLimitExceeded;

        if (dynamic.InitArrayBytes / sizeof(Uint64) > ABI::MaximumModuleInitializers - m_InitializerCount ||
            dynamic.FiniArrayBytes / sizeof(Uint64) > ABI::MaximumModuleInitializers - m_FinalizerCount)
            return ModuleLoadError::ResourceLimitExceeded;

        if (dynamic.InitArrayBytes != 0) {
            if (dynamic.InitArray > MaximumValue - module.LoadBias.Value()) return ModuleLoadError::InvalidDynamicTable;
            auto* entries = reinterpret_cast<const Uint64*>(ModulePointer(module, module.LoadBias.Value() + dynamic.InitArray, dynamic.InitArrayBytes, false));
            if (entries == nullptr) return ModuleLoadError::InvalidDynamicTable;
            for (Uint64 index = 0; index < dynamic.InitArrayBytes / sizeof(Uint64); index++)
                if (!append_initializer(entries[index])) return ModuleLoadError::InvalidDynamicTable;
        }

        if (dynamic.FiniArrayBytes != 0) {
            if (dynamic.FiniArray > MaximumValue - module.LoadBias.Value()) return ModuleLoadError::InvalidDynamicTable;
            auto* entries = reinterpret_cast<const Uint64*>(ModulePointer(module, module.LoadBias.Value() + dynamic.FiniArray, dynamic.FiniArrayBytes, false));
            if (entries == nullptr) return ModuleLoadError::InvalidDynamicTable;
            for (Uint64 index = 0; index < dynamic.FiniArrayBytes / sizeof(Uint64); index++)
                if (!append_finalizer(entries[index])) return ModuleLoadError::InvalidDynamicTable;
        }

        module.State = ModuleState::Loaded;
        m_ModulePages += pages;
        output_index = static_cast<Uint16>(record_index);
        return ModuleLoadError::Success;
    }

    ModuleLoadError ModuleManager::BuildRuntimeBootstrap() noexcept {
        if (m_InitializerCount == 0 && m_FinalizerCount == 0) return ModuleLoadError::Success;
        if (m_Addresses.Reserve(1, m_BootstrapReservation) != VirtualAllocationError::Success)
            return ModuleLoadError::BootstrapFailed;

        if (m_PhysicalMemory->AllocatePage(m_BootstrapBacking) != PhysicalAllocationError::Success)
            return ModuleLoadError::BootstrapFailed;

        const VirtualAddress direct = Layout::DirectMapAddress(m_BootstrapBacking.Base());
        if (direct.IsNull()) return ModuleLoadError::DirectMapUnavailable;

        auto* bytes = reinterpret_cast<Uint8*>(direct.Value());
        for (Uint64 index = 0; index < PageSize; index++) bytes[index] = 0;

        auto* bootstrap = new (bytes) ABI::ModuleRuntimeBootstrap{};
        bootstrap->InitializerCount = m_InitializerCount;
        bootstrap->FinalizerCount = m_FinalizerCount;

        for (Uint64 index = 0; index < m_InitializerCount; index++)
            bootstrap->Initializers[index] = m_Initializers[index];

        for (Uint64 index = 0; index < m_FinalizerCount; index++)
            bootstrap->Finalizers[index] = m_Finalizers[index];

        const MappingOptions mapping{
            .Access = PageAccess::Read | PageAccess::User,
            .Cache = CachePolicy::WriteBack,
        };

        if (m_Process->AddressSpace()->MapPage(m_BootstrapReservation.Base(), m_BootstrapBacking.Base(), mapping) !=
            Architecture::AMD64::MappingError::Success)
            return ModuleLoadError::MappingFailed;

        m_RuntimeBootstrap = m_BootstrapReservation.Base();
        return ModuleLoadError::Success;
    }

    ModuleLoadError ModuleManager::RollbackTo(Uint64 first_module) noexcept {
        bool success = true;
        bool bootstrap_unmapped = true;
        if (!m_RuntimeBootstrap.IsNull() && m_Process->AddressSpace()->IsMapped(m_RuntimeBootstrap) &&
            m_Process->AddressSpace()->UnmapPage(m_RuntimeBootstrap) != Architecture::AMD64::MappingError::Success) {
            success = false;
            bootstrap_unmapped = false;
        }

        if (m_BootstrapBacking.IsValid() && bootstrap_unmapped &&
            m_PhysicalMemory->Release(m_BootstrapBacking) != PhysicalAllocationError::Success)
            success = false;

        if (m_BootstrapReservation.IsValid() && bootstrap_unmapped &&
            m_Addresses.Release(m_BootstrapReservation) != VirtualAllocationError::Success)
            success = false;

        if (bootstrap_unmapped) m_RuntimeBootstrap = {};

        while (m_ModuleCount > first_module) {
            LoadedModule& module = m_Modules[m_ModuleCount - 1];
            for (Uint64 index = module.SegmentCount; index != 0; index--) {
                LoadedModuleSegment& segment = module.Segments[index - 1];
                bool unmapped = true;
                for (Uint64 page = 0; page < segment.Virtual.PageCount; page++) {
                    const VirtualAddress address = segment.Virtual.Base + page * PageSize;
                    if (m_Process->AddressSpace()->IsMapped(address) &&
                        m_Process->AddressSpace()->UnmapPage(address) != Architecture::AMD64::MappingError::Success) {
                        success = false;
                        unmapped = false;
                    }
                }

                if (segment.Backing.IsValid() && unmapped &&
                    m_PhysicalMemory->Release(segment.Backing) != PhysicalAllocationError::Success)
                    success = false;

                segment.Virtual = {};
                segment.Mapping = {};
                segment.FileSize = 0;
                segment.MemorySize = 0;
            }

            if (module.Reservation.IsValid() && m_Addresses.Release(module.Reservation) != VirtualAllocationError::Success)
                success = false;

            for (Uint64 index = 0; index < ABI::MaximumZdlNameBytes; index++)
                module.Name[index] = '\0';

            for (Uint64 index = 0; index < MaximumModuleExports; index++)
                module.Exports[index] = {};

            for (Uint64 index = 0; index < MaximumModuleDependencies; index++)
                module.Dependencies[index] = 0;

            module.Version = {};
            module.LoadBias = {};
            module.SegmentCount = 0;
            module.ExportCount = 0;
            module.DependencyCount = 0;
            module.State = ModuleState::Empty;
            m_ModuleCount--;
        }

        m_ModulePages = 0;
        for (Uint64 index = 0; index < m_ModuleCount; index++)
            for (Uint64 segment = 0; segment < m_Modules[index].SegmentCount; segment++)
                m_ModulePages += m_Modules[index].Segments[segment].Virtual.PageCount;

        m_InitializerCount = 0;
        m_FinalizerCount = 0;
        m_Linked = false;
        return success ? ModuleLoadError::Success : ModuleLoadError::RollbackFailed;
    }

    ModuleLoadError ModuleManager::LinkExecutable(const ExecutableImageView& executable, const ModuleRepository& repository) noexcept {
        if (!IsInitialized() || !executable.IsValid() || m_Process->State() != Processes::ProcessState::Active)
            return ModuleLoadError::InvalidDependency;

        if (m_Linked) return ModuleLoadError::AlreadyInitialized;

        ImageLayout image{};
        ModuleLoadError error = ParseImage(executable, ELF::FileType::Executable, image);
        if (error != ModuleLoadError::Success) return error;

        if (!image.HasDynamic) {
            m_Linked = true;
            return ModuleLoadError::Success;
        }

        DynamicInfo dynamic{};
        error = ParseDynamic(image, dynamic);
        if (error != ModuleLoadError::Success) return error;

        const Uint64 first_module = m_ModuleCount;
        Uint16 dependencies[MaximumModuleDependencies]{};
        Uint64 dependency_count{};
        for (Uint64 index = 0; index < dynamic.NeededCount; index++) {
            error = LoadDependency(StringAt(dynamic, dynamic.Needed[index], ABI::MaximumZdlNameBytes), repository, 1,
                dependencies[dependency_count]);
            if (error != ModuleLoadError::Success) {
                const ModuleLoadError rollback = RollbackTo(first_module);
                return rollback == ModuleLoadError::Success ? error : rollback;
            }
            dependency_count++;
        }

        auto executable_pointer = [&](Uint64 address, Uint64 bytes, bool writable) noexcept -> Uint8* {
            return ExecutablePointer(*m_Process, address, bytes, writable);
        };

        error = ApplyRelocations(dynamic.Relocations, dynamic.RelocationCount, dynamic, 0, m_Modules,
            dependencies, dependency_count, executable_pointer);

        if (error == ModuleLoadError::Success)
            error = ApplyRelocations(dynamic.JumpRelocations, dynamic.JumpRelocationCount, dynamic, 0, m_Modules,
                dependencies, dependency_count, executable_pointer);

        if (error == ModuleLoadError::Success) error = BuildRuntimeBootstrap();
        if (error != ModuleLoadError::Success) {
            const ModuleLoadError rollback = RollbackTo(first_module);
            return rollback == ModuleLoadError::Success ? error : rollback;
        }

        m_Linked = true;
        Diagnostics::Write("[zOS/ZDL] Linked executable module graph. Modules: ");
        Diagnostics::WriteDecimal(m_ModuleCount);
        Diagnostics::Write("\n");
        return ModuleLoadError::Success;
    }

    const char* ModuleManager::Describe(ModuleLoadError error) noexcept {
        switch (error) {
        case ModuleLoadError::Success: return "success";
        case ModuleLoadError::AlreadyInitialized: return "module manager is already initialized or linked";
        case ModuleLoadError::InvalidDependency: return "module loader dependency is invalid";
        case ModuleLoadError::InvalidImage: return "module image is malformed or outside its byte budget";
        case ModuleLoadError::UnsupportedFormat: return "module image uses an unsupported ELF format";
        case ModuleLoadError::UnsupportedMachine: return "module image does not target AMD64";
        case ModuleLoadError::UnsupportedProgramHeader: return "module image requests an unsupported program header";
        case ModuleLoadError::InvalidDynamicTable: return "module dynamic table is malformed or incomplete";
        case ModuleLoadError::InvalidMetadata: return "ZDL metadata is missing, malformed, or incompatible";
        case ModuleLoadError::NameMismatch: return "ZDL identity does not match the requested repository entry";
        case ModuleLoadError::VersionConflict: return "module graph requests incompatible versions of one module family";
        case ModuleLoadError::DependencyNotFound: return "module dependency is absent from the selected repository";
        case ModuleLoadError::DependencyCycle: return "module dependency graph contains a cycle";
        case ModuleLoadError::DependencyDepthExceeded: return "module dependency graph exceeds its depth budget";
        case ModuleLoadError::ResourceLimitExceeded: return "module graph exceeds a bounded resource limit";
        case ModuleLoadError::AddressReservationFailed: return "module address reservation failed";
        case ModuleLoadError::AllocationFailed: return "module physical allocation failed";
        case ModuleLoadError::DirectMapUnavailable: return "module backing is outside the kernel direct map";
        case ModuleLoadError::MappingFailed: return "module final mapping failed";
        case ModuleLoadError::UnsupportedRelocation: return "module uses an unsupported AMD64 relocation";
        case ModuleLoadError::InvalidRelocation: return "module relocation target or symbol index is invalid";
        case ModuleLoadError::SymbolNotFound: return "required module symbol was not exported by a declared dependency";
        case ModuleLoadError::AmbiguousSymbol: return "multiple declared dependencies export different definitions of one symbol";
        case ModuleLoadError::BootstrapFailed: return "module runtime bootstrap construction failed";
        case ModuleLoadError::RollbackFailed: return "module load failed and rollback could not restore clean ownership";
        default: return "unknown module load error";
        }
    }
}
