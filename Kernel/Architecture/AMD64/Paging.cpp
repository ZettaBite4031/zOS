#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Architecture/AMD64/CPU.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

#include <Kernel/Runtime/New.hpp>

extern "C" void* memset(void* dst, int v, unsigned long long n) noexcept;

namespace Zos::Kernel::Architecture::AMD64 {
    using namespace Memory;

    inline constexpr Uint64 MaximumValue{ ~Uint64{ 0 } };

    inline constexpr Uint32 ExtendedCpuidBase { 0x80000000u };
    inline constexpr Uint32 ExtendedFeaturesLeaf { 0x80000001u };
    inline constexpr Uint32 NxFeatureBit{ 1u << 20 };
    inline constexpr Uint32 EferMsr{ 0xC0000080u };
    inline constexpr Uint64 EferNxe{ 1ULL << 11 };
    inline constexpr Uint64 Cr0WriteProtect{ 1ULL << 16 };
    inline constexpr Uint64 Cr4PageGlobalEnable{ 1ULL << 7 };
    inline constexpr Uint64 Cr4FiveLevelPaging{ 1ULL << 12 };

    bool SupportsExecuteDisable() noexcept {
        const CpuidResult extended_information = Cpuid(ExtendedCpuidBase);
        if (extended_information.Eax < ExtendedFeaturesLeaf) return false;

        const CpuidResult features = Cpuid(ExtendedFeaturesLeaf);
        return (features.Edx & NxFeatureBit) != 0;
    }

    Uint64 ReadCr0() noexcept {
        Uint64 value{};
        __asm__ volatile(
            "mov %%cr0, %0"
            : "=r"(value)
        );
        return value;
    }

    void WriteCr0(Uint64 value) noexcept {
        __asm__ volatile(
            "mov %0, %%cr0"
            :
            : "r"(value)
            : "memory"
        );
    }

    Uint64 ReadCr3() noexcept {
        Uint64 value{};
        __asm__ volatile(
            "mov %%cr3, %0"
            : "=r"(value)
        );
        return value;
    }

    void WriteCr3(Uint64 value) noexcept {
        __asm__ volatile(
            "mov %0, %%cr3"
            :
            : "r"(value)
            : "memory"
        );
    }

    Uint64 ReadCr4() noexcept {
        Uint64 value{};
        __asm__ volatile(
            "mov %%cr4, %0"
            : "=r"(value)
        );
        return value;
    }

    void WriteCr4(Uint64 value) noexcept {
        __asm__ volatile(
            "mov %0, %%cr4"
            :
            : "r"(value)
            : "memory"
        );
    }

    Uint64 ReadRflags() noexcept {
        Uint64 value{};
        __asm__ volatile(
            "pushfq\n\t"
            "popq %0"
            : "=r"(value)
        );
        return value;
    }

    Uint64 PageMap::Pml4Index(VirtualAddress address) noexcept {
        return (address.Value() >> 39) & 0x1FF;
    }

    Uint64 PageMap::PdptIndex(VirtualAddress address) noexcept {
        return (address.Value() >> 30) & 0x1FF;
    }

    Uint64 PageMap::PdIndex(VirtualAddress address) noexcept {
        return (address.Value() >> 21) & 0x1FF;
    }

    Uint64 PageMap::PtIndex(VirtualAddress address) noexcept {
        return (address.Value() >> 12) & 0x1FF;
    }

    Uint64 PageMap::PageOffset(VirtualAddress address) noexcept {
        return address.Value() & (PageSize - 1);
    }

    PhysicalAddress PageMap::TablePage(Uint64 index) const noexcept {
        ScopedInterruptDisable guard{};
        const TableRecord* record = m_TableRecords;

        for (Uint64 current = 0; record != nullptr && current < index; current++)
            record = record->Next;

        return record != nullptr ? record->Address : PhysicalAddress{};
    }

    PhysicalAddress PageMap::CurrentRootTable() noexcept {
        return PhysicalAddress(ReadCr3() & AddressMask);
    }

    bool PageMap::IsCanonical(VirtualAddress address) noexcept {
        const Uint64 value = address.Value();
        const Uint64 upper = value >> 48;
        const bool sign = ((value >> 47) & 1) != 0;
        return sign ? upper == 0xFFFF : upper == 0;
    }

    bool PageMap::ValidOptions(MappingOptions options) noexcept {
        if (!HasAccess(options.Access, PageAccess::Read)) return false;
        if (HasAccess(options.Access, PageAccess::Write) && HasAccess(options.Access, PageAccess::Execute)) return false;
        if (HasAccess(options.Access, PageAccess::User) && HasAccess(options.Access, PageAccess::Global)) return false;
        return options.Cache == CachePolicy::WriteBack || options.Cache == CachePolicy::Uncached;
    }

    Uint64 PageMap::LeafFlags(MappingOptions options) noexcept {
        Uint64 flags = Present;

        if (HasAccess(options.Access, PageAccess::Write)) flags |= Writable;
        if (HasAccess(options.Access, PageAccess::User)) flags |= User;
        if (HasAccess(options.Access, PageAccess::Global)) flags |= Global;
        if (!HasAccess(options.Access, PageAccess::Execute)) flags |= NoExecute;
        if (options.Cache == CachePolicy::Uncached) flags |= PageWriteThrough | PageCacheDisable;

        return flags;
    }

    MappingOptions PageMap::DecodeOptions(Entry entry) noexcept {
        MappingOptions options{};
        options.Access = PageAccess::Read;

        if ((entry & Writable) != 0) options.Access |= PageAccess::Write;
        if ((entry & NoExecute) == 0) options.Access |= PageAccess::Execute;
        if ((entry & User) != 0) options.Access |= PageAccess::User;
        if ((entry & Global) != 0) options.Access |= PageAccess::Global;

        options.Cache = ((entry & (PageWriteThrough | PageCacheDisable)) != 0)
            ? CachePolicy::Uncached : CachePolicy::WriteBack;

        return options;
    }

    PhysicalAddress PageMap::EntryAddress(Entry entry) noexcept {
        return PhysicalAddress(entry & AddressMask);
    }

    bool PageMap::TableIsEmpty(const Entry* table) noexcept {
        for (Uint64 i = 0; i < EntriesPerTable; i++)
            if ((table[i] & Present) != 0) return false;
        return true;
    }

    void PageMap::InvalidatePage(VirtualAddress address) noexcept {
        const Uint64 value = address.Value();

        __asm__ volatile(
            "invlpg (%0)"
            :
            : "r"(value)
            : "memory"
        );
    }

    PageMap::Entry* PageMap::TablePointer(PhysicalAddress address) const noexcept {
        if (address.IsNull() || !address.IsPageAligned()) return nullptr;
        if (!m_DirectMapAccess) return reinterpret_cast<Entry*>(address.Value());
        if (!Layout::IsDirectMappable(address)) return nullptr;
        return reinterpret_cast<Entry*>(Layout::DirectMapAddress(address).Value());
    }

    VirtualAddress PageMap::ComposeVirtualAddress(Uint64 pml4, Uint64 pdpt, Uint64 pd, Uint64 pt) noexcept {
        Uint64 value = (pml4 << 39) | (pdpt << 30) | (pd << 21) | (pt << 12);
        if ((pml4 & 0x100ULL) != 0) value |= 0xFFFF000000000000ULL;
        return VirtualAddress(value);
    }

    bool PageMap::OwnsOrSharesTable(PhysicalAddress address) const noexcept {
        if (FindTableRecord(address) != nullptr) return true;
        return m_KernelPageMap != nullptr && m_KernelPageMap != this &&
            m_KernelPageMap->FindTableRecord(address) != nullptr;
    }

    bool PageMap::MoveOwnership(PhysicalAllocation& destination, PhysicalAllocation& source) noexcept {
        if (destination.IsValid() || !source.IsValid()) return false;
        destination.~PhysicalAllocation();
        new (&destination) PhysicalAllocation(static_cast<PhysicalAllocation&&>(source));
        return destination.IsValid() && !source.IsValid();
    }

    PageMap::TableRecord* PageMap::MetadataRecordAt(MetadataPage& page, Uint64 index) noexcept {
        if (index >= MetadataRecordsPerPage) return nullptr;
        auto* storage = reinterpret_cast<Uint8*>(&page) + MetadataRecordsOffset;
        return reinterpret_cast<TableRecord*>(storage) + index;
    }

    const PageMap::TableRecord* PageMap::MetadataRecordAt(const MetadataPage& page, Uint64 index) noexcept {
        if (index >= MetadataRecordsPerPage) return nullptr;
        const auto* storage = reinterpret_cast<const Uint8*>(&page) + MetadataRecordsOffset;
        return reinterpret_cast<const TableRecord*>(storage) + index;
    }

    bool PageMap::AllocateMetadataPage(MetadataPool& pool) noexcept {
        if (!m_DirectMapAccess  || m_PhysicalMemory == nullptr || !m_PhysicalMemory->IsInitialized() || !m_PhysicalMemory->IsMetadataAccessPromoted()) return false;

        PhysicalAllocation allocation{};
        if (m_PhysicalMemory->AllocatePage(allocation) != PhysicalAllocationError::Success) return false;

        if (!Layout::IsDirectMappable(allocation.Base())) {
            (void)m_PhysicalMemory->Release(allocation);
            return false;
        }

        const VirtualAddress direct = Layout::DirectMapAddress(allocation.Base());
        if (direct.IsNull()) {
            (void)m_PhysicalMemory->Release(allocation);
            return false;
        }

        auto* page = reinterpret_cast<MetadataPage*>(direct.Value());
        memset(static_cast<void*>(page), 0, PageSize);
        new (page) MetadataPage{};

        if (!MoveOwnership(page->Ownership, allocation)) {
            if (allocation.IsValid()) (void)m_PhysicalMemory->Release(allocation);
            return false;
        }

        if (pool.Tail != nullptr) pool.Tail->Next = page;
        else pool.Head = page;
        pool.Tail = page;
        return true;
    }

    PageMap::TableRecord* PageMap::AllocatePermanentTableRecord(MetadataPool& pool) noexcept {
        MetadataPage* page = pool.Tail;
        if (page == nullptr || page->UsedRecords >= MetadataRecordsPerPage) {
            if (!AllocateMetadataPage(pool)) return nullptr;
            page = pool.Tail;
        }

        if (page == nullptr || page->UsedRecords >= MetadataRecordsPerPage) return nullptr;
        TableRecord* record = MetadataRecordAt(*page, page->UsedRecords);
        if (record == nullptr) return nullptr;

        new (record) TableRecord{};
        page->UsedRecords++;
        return record;
    }

    bool PageMap::DestroyMetadataPool(MetadataPool& pool) noexcept {
        for (MetadataPage* page = pool.Head; page != nullptr; page = page->Next) {
            if (page->UsedRecords > MetadataRecordsPerPage) return false;
            for (Uint64 i = 0; i < page->UsedRecords; i++) {
                TableRecord* record = MetadataRecordAt(*page, i);
                if (record == nullptr || record->Ownership.IsValid()) return false;
            }
        }

        MetadataPage* page = pool.Head;
        while (page != nullptr) {
            MetadataPage* next = page->Next;
            if (!page->Ownership.IsValid() || page->Ownership.PageCount() != 1) return false;

            PhysicalAllocation ownership(static_cast<PhysicalAllocation&&>(page->Ownership));
            if (m_PhysicalMemory->Release(ownership) != PhysicalAllocationError::Success) return false;
            page = next;
        }

        pool = {};
        return true;
    }

    bool PageMap::PermanentMetadataContains(const TableRecord* record) const noexcept {
        if (record == nullptr) return false;
        for (const MetadataPage* page = m_PermanentMetadata.Head; page != nullptr; page = page->Next) {
            if (page->UsedRecords > MetadataRecordsPerPage) return false;
            for (Uint64 i = 0; i < page->UsedRecords; i++)
                if (MetadataRecordAt(*page, i) == record) return true;
        }
        return false;
    }

    PageMap::TableRecord* PageMap::FindTableRecord(PhysicalAddress address) noexcept {
        for (TableRecord* record = m_TableRecords; record != nullptr; record = record->Next)
            if (record->Address == address) return record;
        return nullptr;
    }

    const PageMap::TableRecord* PageMap::FindTableRecord(PhysicalAddress address) const noexcept {
        for (const TableRecord* record = m_TableRecords; record != nullptr; record = record->Next)
            if (record->Address == address) return record;
        return nullptr;
    }

    PageMapInitializationError PageMap::AllocateTable(PhysicalAddress& output) noexcept {
        PhysicalAllocation allocation{};
        const PhysicalAllocationError allocation_error = m_PhysicalMemory->AllocatePage(allocation);
        if (allocation_error != PhysicalAllocationError::Success) return PageMapInitializationError::PhysicalAllocationFailed;

        if ((allocation.Base().Value() & ~AddressMask) != 0) {
            (void)m_PhysicalMemory->Release(allocation);
            return PageMapInitializationError::PhysicalAddressUnsupported;
        }

        Entry* table = TablePointer(allocation.Base());
        if (table == nullptr) {
            (void)m_PhysicalMemory->Release(allocation);
            return PageMapInitializationError::PhysicalAddressUnsupported;
        }

        memset(table, 0, PageSize);
        TableRecord* record = AcquireTableRecord();
        if (record == nullptr) {
            (void)m_PhysicalMemory->Release(allocation);
            return PageMapInitializationError::MetadataAllocationFailed;
        }

        if (record->Ownership.IsValid()) {
            (void)m_PhysicalMemory->Release(allocation);
            return PageMapInitializationError::MetadataAllocationFailed;
        }

        const PhysicalAddress address = allocation.Base();
        if (!MoveOwnership(record->Ownership, allocation)) {
            RecycleTableRecord(*record);
            if (allocation.IsValid()) (void)m_PhysicalMemory->Release(allocation);
            return PageMapInitializationError::MetadataAllocationFailed;
        }

        record->Address = address;
        record->Previous = nullptr;
        record->Next = m_TableRecords;
        record->NextFree = nullptr;
        if (m_TableRecords != nullptr) m_TableRecords->Previous = record;
        m_TableRecords = record;

        output = address;
        m_Statistics.TablePages++;
        return PageMapInitializationError::Success;
    }

    MappingError PageMap::AllocateTableForMapping(PhysicalAddress& output) noexcept {
        const PageMapInitializationError error = AllocateTable(output);
        switch (error) {
        case PageMapInitializationError::Success: return MappingError::Success;
        case PageMapInitializationError::PhysicalAllocationFailed: return MappingError::PhysicalAllocationFailed;
        case PageMapInitializationError::MetadataAllocationFailed: return MappingError::MetadataAllocationFailed;
        default: return MappingError::CorruptPageTable;
        }
    }

    PageMap::TableRecord* PageMap::AcquireTableRecord() noexcept {
        if (m_RecycledTableRecords != nullptr) {
            TableRecord* record = m_RecycledTableRecords;
            if (record->Ownership.IsValid()) return nullptr;

            m_RecycledTableRecords = record->NextFree;
            record->Address = {};
            record->Previous = nullptr;
            record->Next = nullptr;
            record->NextFree = nullptr;
            return record;
        }

        if (m_MetadataPromoted) return AllocatePermanentTableRecord(m_PermanentMetadata);
        if (m_BootstrapMetadata == nullptr || !m_BootstrapMetadata->IsInitialized()) return nullptr;

        void* storage = m_BootstrapMetadata->Allocate(sizeof(TableRecord), alignof(TableRecord));
        if (storage == nullptr) return nullptr;
        return new (storage) TableRecord{};
    }

    bool PageMap::ReleaseTable(PhysicalAddress address) noexcept {
        if (address == m_RootTable) return false;

        TableRecord* record = FindTableRecord(address);
        if (record == nullptr || record->Address != address || !record->Ownership.IsValid() || record->Ownership.Base() != address || record->Ownership.PageCount() != 1)
            return false;

        if (m_PhysicalMemory->Release(record->Ownership) != PhysicalAllocationError::Success) return false;

        if (record->Previous != nullptr) record->Previous->Next = record->Next;
        else m_TableRecords = record->Next;
        if (record->Next != nullptr) record->Next->Previous = record->Previous;

        RecycleTableRecord(*record);
        if (m_Statistics.TablePages != 0) m_Statistics.TablePages--;
        return true;
    }

    PageMapInitializationError PageMap::Initialize(PhysicalMemoryManager& physical_memory, BootstrapMetadataArena& metadata) noexcept {
        ScopedInterruptDisable guard{};

        if (IsInitialized()) return PageMapInitializationError::AlreadyInitialized;
        if (!physical_memory.IsInitialized() || !metadata.IsInitialized()) return PageMapInitializationError::InvalidDependency;

        m_PhysicalMemory = &physical_memory;
        m_BootstrapMetadata = &metadata;
        m_MetadataPromoted = false;
        m_PermanentMetadata = {};
        m_KernelPageMap = nullptr;
        m_DirectMapAccess = false;

        PhysicalAddress root{};
        const PageMapInitializationError error = AllocateTable(root);
        if (error != PageMapInitializationError::Success) {
            m_PhysicalMemory = nullptr;
            m_BootstrapMetadata = nullptr;
            return error;
        }

        m_RootTable = root;
        return PageMapInitializationError::Success;
    }

    PageMapInitializationError PageMap::InitializeRuntime(PhysicalMemoryManager& physical_memory) noexcept {
        ScopedInterruptDisable guard{};

        if (IsInitialized()) return PageMapInitializationError::AlreadyInitialized;
        if (!physical_memory.IsInitialized() || !physical_memory.IsMetadataAccessPromoted())
            return PageMapInitializationError::InvalidDependency;

        m_PhysicalMemory = &physical_memory;
        m_BootstrapMetadata = nullptr;
        m_KernelPageMap = nullptr;

        m_MetadataPromoted = true;
        m_DirectMapAccess = true;
        m_PermanentMetadata = {};

        PhysicalAddress root{};
        const PageMapInitializationError error = AllocateTable(root);
        if (error != PageMapInitializationError::Success) {
            if (m_PermanentMetadata.Head != nullptr && !DestroyMetadataPool(m_PermanentMetadata))
                Diagnostics::Fatal("Paging", "runtime metadata rollback failed");

            m_PhysicalMemory = nullptr;
            m_MetadataPromoted = false;
            m_DirectMapAccess = false;
            m_TableRecords = nullptr;
            m_RecycledTableRecords = nullptr;
            return error;
        }

        m_RootTable = root;
        m_RuntimeOwned = true;

        if (!Validate()) Diagnostics::Fatal("Paging", "new runtime root failed validation");
        return PageMapInitializationError::Success;
    }

    bool PageMap::DestroyRuntime() noexcept {
        ScopedInterruptDisable guard{};
        if (!m_RuntimeOwned || !IsInitialized() || IsActive() || m_SharingCount != 0 ||
            m_UserMappings != 0 || !m_MetadataPromoted || !Validate()) return false;
        // Only the allocation records owned by this root are released.
        // Shared upper-half branches and mapped leaf backing belong elsewhere.
        const PageMap* kernel = m_KernelPageMap;
        if (kernel != nullptr && kernel->m_SharingCount == 0) return false;
        m_RootTable = {};
        while (m_TableRecords != nullptr)
            if (!ReleaseTable(m_TableRecords->Address))
                Diagnostics::Fatal("Paging", "runtime table release failed");
        if (!DestroyMetadataPool(m_PermanentMetadata))
            Diagnostics::Fatal("Paging", "runtime metadata release failed");
        if (kernel != nullptr) --kernel->m_SharingCount;
        m_KernelPageMap = nullptr;
        m_RecycledTableRecords = nullptr;
        m_PhysicalMemory = nullptr;
        m_Statistics = {};
        m_RuntimeOwned = false;
        m_MetadataPromoted = false;
        m_DirectMapAccess = false;
        return true;
    }

    PageMapKernelMappingInstallError PageMap::InstallKernelMappingsFrom(const PageMap& kernel_page_map) noexcept {
        ScopedInterruptDisable guard{};

        if (!IsInitialized() || !m_MetadataPromoted || !m_DirectMapAccess)
            return PageMapKernelMappingInstallError::NotInitialized;

        if (!m_RuntimeOwned || &kernel_page_map == this || kernel_page_map.m_RuntimeOwned ||
            kernel_page_map.m_SharingCount == MaximumValue || !kernel_page_map.IsInitialized() ||
            !kernel_page_map.IsMetadataPromoted() || !kernel_page_map.m_DirectMapAccess)
            return PageMapKernelMappingInstallError::InvalidSource;

        if (m_Statistics.TablePages != 1 || m_Statistics.MappedPages != 0 || m_KernelPageMap != nullptr)
            return PageMapKernelMappingInstallError::DestinationNotEmpty;

        Entry* destination_root = TablePointer(m_RootTable);
        const Entry* source_root = kernel_page_map.TablePointer(kernel_page_map.m_RootTable);
        if (destination_root == nullptr || source_root == nullptr)
            return PageMapKernelMappingInstallError::InvalidSource;

        /*
         * The upper half contains the permanent direct map, kernel dynamic
         * mappings, stacks, MMIO, and other kernel-owned virtual regions.
         *
         * Share those PML4 branches so later kernel mappings inside an existing
         * branch become visible to every process automatically.
         */
        m_KernelPageMap = &kernel_page_map;
        ++kernel_page_map.m_SharingCount;
        for (Uint64 index = 256; index < EntriesPerTable; index++)
            destination_root[index] = source_root[index];

        /*
         * The current kernel image is still linked low. Lower-half kernel leaves
         * therefore cannot share their page-table branches with user mappings.
         * Reproduce only non-user leaves into this process's private hierarchy.
         */
        for (Uint64 pml4 = 0; pml4 < 256; pml4++) {
            if ((source_root[pml4] & Present) == 0) continue;
            if ((source_root[pml4] & LargePage) != 0)
                return PageMapKernelMappingInstallError::UnsupportedLargePage;

            MappingError walk_error = MappingError::Success;
            const Entry* pdpt = kernel_page_map.ResolveExistingNextTable(source_root, pml4, walk_error);
            if (pdpt == nullptr)
                return PageMapKernelMappingInstallError::InvalidSource;

            for (Uint64 pdpt_index = 0; pdpt_index < EntriesPerTable; pdpt_index++) {
                if ((pdpt[pdpt_index] & Present) == 0) continue;
                if ((pdpt[pdpt_index] & LargePage) != 0)
                    return PageMapKernelMappingInstallError::UnsupportedLargePage;

                const Entry* pd = kernel_page_map.ResolveExistingNextTable(pdpt, pdpt_index, walk_error);
                if (pd == nullptr)
                    return PageMapKernelMappingInstallError::InvalidSource;

                for (Uint64 pd_index = 0; pd_index < EntriesPerTable; pd_index++) {
                    if ((pd[pd_index] & Present) == 0) continue;
                    if ((pd[pd_index] & LargePage) != 0)
                        return PageMapKernelMappingInstallError::UnsupportedLargePage;

                    const Entry* pt = kernel_page_map.ResolveExistingNextTable(pd, pd_index, walk_error);
                    if (pt == nullptr)
                        return PageMapKernelMappingInstallError::InvalidSource;

                    for (Uint64 pt_index = 0; pt_index < EntriesPerTable; pt_index++) {
                        const Entry leaf = pt[pt_index];
                        if ((leaf & Present) == 0) continue;
                        if ((leaf & LargePage) != 0)
                            return PageMapKernelMappingInstallError::UnsupportedLargePage;

                        if ((leaf & User) != 0) continue;
                        const VirtualAddress virtual_address = ComposeVirtualAddress(pml4, pdpt_index, pd_index, pt_index);
                        const MappingError map_error = MapPage(virtual_address, EntryAddress(leaf), DecodeOptions(leaf));
                        if (map_error != MappingError::Success)
                            return PageMapKernelMappingInstallError::MappingFailed;
                    }
                }
            }
        }

        if (!Validate())
            return PageMapKernelMappingInstallError::ValidationFailed;
        return PageMapKernelMappingInstallError::Success;
    }

    PageMapSwitchError PageMap::SwitchTo() noexcept {
        if (!IsInitialized()) return PageMapSwitchError::NotInitialized;
        if (!m_MetadataPromoted || !m_DirectMapAccess) return PageMapSwitchError::InvalidState;
        if ((ReadRflags() & RflagsInterruptEnable) != 0) return PageMapSwitchError::InterruptsEnabled;
        if (IsActive()) return PageMapSwitchError::Success;

        WriteCr3(m_RootTable.Value());
        if (CurrentRootTable() != m_RootTable)
            return PageMapSwitchError::RootTableMismatch;
        return PageMapSwitchError::Success;
    }

    PageMapActivationError PageMap::Activate() noexcept {
        if (!IsInitialized()) return PageMapActivationError::NotInitialized;
        if (IsActive()) return PageMapActivationError::AlreadyActive;
        if (!SupportsExecuteDisable()) return PageMapActivationError::ExecuteDisableUnsupported;
        if ((ReadRflags() & RflagsInterruptEnable) != 0) return PageMapActivationError::InterruptsEnabled;

        /*
         * Once CR3 changes, PageMap accesses its own
         * tables through the direct physical map.
         *
         * Verify every owned table has that alias
         * before making the transition
         */
        for (Uint64 i = 0; i < TablePageCount(); i++) {
            const PhysicalAddress physical = TablePage(i);
            if (!Layout::IsDirectMappable(physical)) return PageMapActivationError::DirectMapUnavailable;

            const VirtualAddress direct = Layout::DirectMapAddress(physical);
            const TranslationResult translation = Translate(direct);
            if (!translation.Mapped || translation.Physical != physical)
                return PageMapActivationError::DirectMapUnavailable;
        }

        /*
         * The metadata arena also changes its
         * physical-pointer conversion after CR3.
         */
        for (Uint64 i = 0; i < m_BootstrapMetadata->BackingPageCount(); i++) {
            const PhysicalAddress physical = m_BootstrapMetadata->BackingPage(i);
            if (!Layout::IsDirectMappable(physical)) return PageMapActivationError::DirectMapUnavailable;

            const TranslationResult translation = Translate(Layout::DirectMapAddress(physical));
            if (!translation.Mapped || translation.Physical != physical)
                return PageMapActivationError::DirectMapUnavailable;
        }

        Uint64 efer = ReadMsr(EferMsr);
        efer |= EferNxe;
        WriteMsr(EferMsr, efer);

        if ((ReadMsr(EferMsr) & EferNxe) == 0)
            return PageMapActivationError::ProtectionEnableFailed;

        Uint64 cr0 = ReadCr0();
        cr0 |= Cr0WriteProtect;
        WriteCr0(cr0);

        if ((ReadCr0() & Cr0WriteProtect) == 0)
            return PageMapActivationError::ProtectionEnableFailed;

        /*
         * A CR3 reload does not necessarily evict
         * global translations when PGE is enabled.
         *
         * Temporarily clearing PGE ensures firmware
         * global translations cannot survive into
         * the new address space.
         */
        const Uint64 original_cr4 = ReadCr4();
        const bool pge_enabled = (original_cr4 & Cr4PageGlobalEnable) != 0;
        if ((original_cr4 & Cr4FiveLevelPaging) != 0) return PageMapActivationError::UnsupportedPagingMode;
        if (pge_enabled) WriteCr4(original_cr4 & ~Cr4PageGlobalEnable);
        WriteCr3(m_RootTable.Value());
        if (pge_enabled) WriteCr4(original_cr4);

        /*
         * Everything after this point executes using
         * zOS-owned tables.
         */
        m_DirectMapAccess = true;

        m_BootstrapMetadata->EnableDirectMapAccess();

        if (CurrentRootTable() != m_RootTable)
            return PageMapActivationError::RootTableMismatch;
        return PageMapActivationError::Success;
    }

    PageMapMetadataPromotionError PageMap::PromoteMetadata() noexcept {
        ScopedInterruptDisable guard{};

        if (!IsInitialized()) return PageMapMetadataPromotionError::NotInitialized;
        if (m_MetadataPromoted) return PageMapMetadataPromotionError::AlreadyPromoted;
        if (!m_DirectMapAccess || m_PhysicalMemory == nullptr || !m_PhysicalMemory->IsInitialized() || !m_PhysicalMemory->IsMetadataAccessPromoted() ||
            m_BootstrapMetadata == nullptr || !m_BootstrapMetadata->IsInitialized())
            return PageMapMetadataPromotionError::InvalidDependency;
        if (!Validate()) return PageMapMetadataPromotionError::CorruptState;

        MetadataPool candidate_pool{};
        TableRecord* candidate_head = nullptr;
        TableRecord* candidate_tail = nullptr;

        for (const TableRecord* old = m_TableRecords; old != nullptr; old = old->Next) {
            TableRecord* candidate = AllocatePermanentTableRecord(candidate_pool);
            if (candidate == nullptr) {
                if (!DestroyMetadataPool(candidate_pool)) return PageMapMetadataPromotionError::RollbackFailed;
                return PageMapMetadataPromotionError::AllocationFailed;
            }

            candidate->Address = old->Address;
            candidate->Previous = candidate_tail;
            candidate->Next = nullptr;
            candidate->NextFree = nullptr;
            if (candidate_tail != nullptr) candidate_tail->Next = candidate;
            else candidate_head = candidate;
            candidate_tail = candidate;
        }

        const TableRecord* old_probe = m_TableRecords;
        const TableRecord* candidate_probe = candidate_head;
        while (old_probe != nullptr && candidate_probe != nullptr) {
            if (!old_probe->Ownership.IsValid() || old_probe->Ownership.Base() != old_probe->Address || old_probe->Ownership.PageCount() != 1 || candidate_probe->Ownership.IsValid()) {
                if (!DestroyMetadataPool(candidate_pool)) return PageMapMetadataPromotionError::RollbackFailed;
                return PageMapMetadataPromotionError::CorruptState;
            }
            old_probe = old_probe->Next;
            candidate_probe = candidate_probe->Next;
        }

        if (old_probe != nullptr || candidate_probe != nullptr) {
            if (!DestroyMetadataPool(candidate_pool)) return PageMapMetadataPromotionError::RollbackFailed;
            return PageMapMetadataPromotionError::CorruptState;
        }

        TableRecord* old = m_TableRecords;
        TableRecord* candidate = candidate_head;
        while (old != nullptr) {
            if (!MoveOwnership(candidate->Ownership, old->Ownership)) return PageMapMetadataPromotionError::CorruptState;
            old = old->Next;
            candidate = candidate->Next;
        }

        m_TableRecords = candidate_head;
        m_RecycledTableRecords = nullptr;
        m_PermanentMetadata = candidate_pool;
        candidate_pool = {};
        m_BootstrapMetadata = nullptr;
        m_MetadataPromoted = true;

        if (!Validate()) return PageMapMetadataPromotionError::ValidationFailed;
        return PageMapMetadataPromotionError::Success;
    }

    MappingError PageMap::ResolveNextTable(Entry* table, Uint64 index, bool user_mapping, TableResolution& output) noexcept {
        output = {};
        Entry& entry = table[index];
        output.ParentEntry = &entry;
        output.OriginalEntry = entry;

        if ((entry & Present) != 0) {
            if ((entry & LargePage) != 0) return MappingError::UnsupportedLargePage;

            const PhysicalAddress address = EntryAddress(entry);
            if (address.IsNull() || !address.IsPageAligned() || FindTableRecord(address) == nullptr)
                return MappingError::CorruptPageTable;

            if (user_mapping && (entry & User) == 0) {
                entry |= User;
                output.Modified = true;
            }

            // Intermediate writable permission may be broader than the leaf;
            // the leaf still provides the effective per-page write restriction.
            if ((entry & Writable) == 0) {
                entry |= Writable;
                output.Modified = true;
            }

            output.Address = address;
            return MappingError::Success;
        }

        PhysicalAddress new_table{};
        const MappingError allocation_error = AllocateTableForMapping(new_table);
        if (allocation_error != MappingError::Success) return allocation_error;

        Uint64 flags = Present | Writable;
        if (user_mapping) flags |= User;

        entry = (new_table.Value() & AddressMask) | flags;
        output.Address = new_table;
        output.Created = true;
        output.Modified = true;
        return MappingError::Success;
    }

    const PageMap::Entry* PageMap::ResolveExistingNextTable(const Entry* table, Uint64 index, MappingError& error) const noexcept {
        const Entry entry = table[index];
        if ((entry & Present) == 0) {
            error = MappingError::NotMapped;
            return nullptr;
        }

        if ((entry & LargePage) != 0) {
            error = MappingError::UnsupportedLargePage;
            return nullptr;
        }

        const PhysicalAddress address = EntryAddress(entry);
        if (address.IsNull() || !address.IsPageAligned() || !OwnsOrSharesTable(address)) {
            error = MappingError::CorruptPageTable;
            return nullptr;
        }

        const Entry* next = TablePointer(address);
        if (next == nullptr) {
            error = MappingError::CorruptPageTable;
            return nullptr;
        }

        error = MappingError::Success;
        return next;
    }

    PageMap::Entry* PageMap::ResolveExistingNextTable(Entry* table, Uint64 index, MappingError& error) noexcept {
        const Entry entry = table[index];

        if ((entry & Present) == 0) {
            error = MappingError::NotMapped;
            return nullptr;
        }

        if ((entry & LargePage) != 0) {
            error = MappingError::UnsupportedLargePage;
            return nullptr;
        }

        const PhysicalAddress address = EntryAddress(entry);
        if (address.IsNull() || !address.IsPageAligned() || !OwnsOrSharesTable(address)) {
            error = MappingError::CorruptPageTable;
            return nullptr;
        }

        Entry* next = TablePointer(address);
        if (next == nullptr) {
            error = MappingError::CorruptPageTable;
            return nullptr;
        }

        error = MappingError::Success;
        return next;
    }

    bool PageMap::RollbackResolution(TableResolution& resolution) noexcept {
        if (!resolution.Created && !resolution.Modified) return true;
        if (resolution.ParentEntry == nullptr) return false;
        if (resolution.Created) {
            if (resolution.Address.IsNull()) return false;
            *resolution.ParentEntry = resolution.OriginalEntry;
            const bool released = ReleaseTable(resolution.Address);
            resolution = {};
            return released;
        }
        *resolution.ParentEntry = resolution.OriginalEntry;
        resolution = {};
        return true;
    }

    void PageMap::RecycleTableRecord(TableRecord& record) noexcept {
        record.Address = {};
        record.Previous = nullptr;
        record.Next = nullptr;
        record.NextFree = m_RecycledTableRecords;
        m_RecycledTableRecords = &record;
    }

    MappingError PageMap::MapPage(VirtualAddress virt_addr, PhysicalAddress phys_addr, MappingOptions options) noexcept {
        ScopedInterruptDisable guard{};

        if (!IsInitialized()) return MappingError::NotInitialized;
        if (!IsCanonical(virt_addr) || !virt_addr.IsPageAligned() || virt_addr.Value() < MinimumMappableVirtualAddress)
            return MappingError::InvalidVirtualAddress;
        if (!phys_addr.IsPageAligned() || (phys_addr.Value() & ~AddressMask) != 0)
            return MappingError::InvalidPhysicalAddress;
        if (!ValidOptions(options)) return MappingError::InvalidPermissions;
        if (m_KernelPageMap != nullptr && Pml4Index(virt_addr) >= 256)
            return MappingError::InvalidVirtualAddress;

        Entry* pml4 = TablePointer(m_RootTable);
        if (pml4 == nullptr) return MappingError::CorruptPageTable;

        const bool user_mapping = HasAccess(options.Access, PageAccess::User);
        // Published roots share the existing upper-half PDPTs. A new upper
        // branch would not be visible through their private PML4s.
        if (m_SharingCount != 0 && Pml4Index(virt_addr) >= 256 &&
            ((pml4[Pml4Index(virt_addr)] & Present) == 0 || user_mapping))
            return MappingError::InvalidVirtualAddress;
        TableResolution pdpt_resolution{};
        TableResolution pd_resolution{};
        TableResolution pt_resolution{};

        MappingError error = ResolveNextTable(pml4, Pml4Index(virt_addr), user_mapping, pdpt_resolution);
        if (error != MappingError::Success) return error;

        Entry* pdpt = TablePointer(pdpt_resolution.Address);
        error = ResolveNextTable(pdpt, PdptIndex(virt_addr), user_mapping, pd_resolution);
        if (error != MappingError::Success) {
            if (!RollbackResolution(pdpt_resolution))
                return MappingError::CorruptPageTable;
            return error;
        }

        Entry* pd = TablePointer(pd_resolution.Address);
        error = ResolveNextTable(pd, PdIndex(virt_addr), user_mapping, pt_resolution);
        if (error != MappingError::Success) {
            if (!RollbackResolution(pd_resolution) || !RollbackResolution(pdpt_resolution))
                return MappingError::CorruptPageTable;
            return error;
        }

        Entry* pt = TablePointer(pt_resolution.Address);
        Entry& leaf = pt[PtIndex(virt_addr)];
        if ((leaf & Present) != 0) {
            // Existing paths should not have created new intermediate tables for
            // an already-present leaf, but retain transactional rollback anyway.
            if (!RollbackResolution(pt_resolution) || !RollbackResolution(pd_resolution) || !RollbackResolution(pdpt_resolution))
                return MappingError::CorruptPageTable;
            return MappingError::AlreadyMapped;
        }

        leaf = (phys_addr.Value() & AddressMask) | LeafFlags(options);
        m_Statistics.MappedPages++;
        if (user_mapping) ++m_UserMappings;
        if (IsActive()) InvalidatePage(virt_addr);
        return MappingError::Success;
    }

    MappingError PageMap::MapRange(VirtualAddress virt_addr, PhysicalAddress phys_addr, Uint64 page_count, MappingOptions options) noexcept {
        ScopedInterruptDisable guard{};

        if (page_count == 0 || page_count > MaximumValue / PageSize) return MappingError::InvalidVirtualAddress;

        const Uint64 size = page_count * PageSize;
        if (virt_addr.Value() > MaximumValue - (size - PageSize) || phys_addr.Value() > MaximumValue - (size - PageSize))
            return MappingError::InvalidVirtualAddress;

        Uint64 mapped_pages = 0;
        for (; mapped_pages < page_count; mapped_pages++) {
            const Uint64 offset = mapped_pages * PageSize;
            const MappingError error = MapPage(virt_addr + offset, phys_addr + offset, options);
            if (error == MappingError::Success) continue;
            while (mapped_pages != 0) {
                mapped_pages--;
                const MappingError rollback = UnmapPage(virt_addr + mapped_pages * PageSize);
                if (rollback != MappingError::Success) return MappingError::CorruptPageTable;
            }
            return error;
        }
        return MappingError::Success;
    }

    MappingError PageMap::SetDirectMapWritable(PhysicalAddress phys_addr, bool writable) noexcept {
        ScopedInterruptDisable guard{};

        if (!IsInitialized()) return MappingError::NotInitialized;
        if (m_KernelPageMap != nullptr || !IsActive()) return MappingError::InvalidPermissions;
        if (!phys_addr.IsPageAligned() || !Layout::IsDirectMappable(phys_addr)) return MappingError::InvalidPhysicalAddress;

        const VirtualAddress virt_addr = Layout::DirectMapAddress(phys_addr);
        MappingError error = MappingError::Success;
        Entry* pml4 = TablePointer(m_RootTable);
        if (pml4 == nullptr) return MappingError::CorruptPageTable;
        Entry* pdpt = ResolveExistingNextTable(pml4, Pml4Index(virt_addr), error);
        if (pdpt == nullptr) return error;
        Entry* pd = ResolveExistingNextTable(pdpt, PdptIndex(virt_addr), error);
        if (pd == nullptr) return error;
        Entry* pt = ResolveExistingNextTable(pd, PdIndex(virt_addr), error);
        if (pt == nullptr) return error;

        Entry& leaf = pt[PtIndex(virt_addr)];
        if ((leaf & Present) == 0) return MappingError::NotMapped;
        if (EntryAddress(leaf) != phys_addr || (leaf & (User | PageWriteThrough | PageCacheDisable)) != 0 ||
            (leaf & (Global | NoExecute)) != (Global | NoExecute)) return MappingError::InvalidPermissions;

        if (writable) leaf |= Writable;
        else leaf &= ~Writable;
        InvalidatePage(virt_addr);
        return MappingError::Success;
    }

    MappingError PageMap::UnmapPage(VirtualAddress virt_addr) noexcept {
        ScopedInterruptDisable guard{};

        if (!IsInitialized()) return MappingError::NotInitialized;
        if (!IsCanonical(virt_addr) || !virt_addr.IsPageAligned()) return MappingError::InvalidVirtualAddress;
        if (m_KernelPageMap != nullptr && Pml4Index(virt_addr) >= 256)
            return MappingError::InvalidVirtualAddress;

        Entry* pml4 = TablePointer(m_RootTable);
        if (pml4 == nullptr) return MappingError::CorruptPageTable;

        Entry& pml4_entry = pml4[Pml4Index(virt_addr)];
        if ((pml4_entry & Present) == 0) return MappingError::NotMapped;
        if ((pml4_entry & LargePage) != 0) return MappingError::UnsupportedLargePage;

        const PhysicalAddress pdpt_address = EntryAddress(pml4_entry);
        MappingError error = MappingError::Success;
        Entry* pdpt = ResolveExistingNextTable(pml4, Pml4Index(virt_addr), error);
        if (pdpt == nullptr) return error;

        Entry& pdpt_entry = pdpt[PdptIndex(virt_addr)];
        if ((pdpt_entry & Present) == 0) return MappingError::NotMapped;
        if ((pdpt_entry & LargePage) != 0) return MappingError::UnsupportedLargePage;

        const PhysicalAddress pd_address = EntryAddress(pdpt_entry);
        Entry* pd = ResolveExistingNextTable(pdpt, PdptIndex(virt_addr), error);
        if (pd == nullptr) return error;

        Entry& pd_entry = pd[PdIndex(virt_addr)];
        if ((pd_entry & Present) == 0) return MappingError::NotMapped;
        if ((pd_entry & LargePage) != 0) return MappingError::UnsupportedLargePage;

        const PhysicalAddress pt_address = EntryAddress(pd_entry);
        Entry* pt = ResolveExistingNextTable(pd, PdIndex(virt_addr), error);
        if (pt == nullptr) return error;

        Entry& leaf = pt[PtIndex(virt_addr)];
        if ((leaf & Present) == 0) return MappingError::NotMapped;

        if ((leaf & User) != 0) {
            if (m_UserMappings == 0) return MappingError::CorruptPageTable;
            --m_UserMappings;
        }
        leaf = 0;
        if (IsActive()) InvalidatePage(virt_addr);
        if (m_Statistics.MappedPages != 0) m_Statistics.MappedPages--;
        if (TableIsEmpty(pt)) {
            pd_entry = 0;
            if (!ReleaseTable(pt_address)) return MappingError::CorruptPageTable;
            if (TableIsEmpty(pd)) {
                pdpt_entry = 0;
                if (!ReleaseTable(pd_address)) return MappingError::CorruptPageTable;
                if (TableIsEmpty(pdpt) && !(m_SharingCount != 0 && Pml4Index(virt_addr) >= 256)) {
                    pml4_entry = 0;
                    if (!ReleaseTable(pdpt_address)) return MappingError::CorruptPageTable;
                }
            }
        }

        return MappingError::Success;
    }

    TranslationResult PageMap::Translate(VirtualAddress virt_addr) const noexcept {
        ScopedInterruptDisable guard{};

        TranslationResult result{};
        if (!IsInitialized() || !IsCanonical(virt_addr)) return result;

        MappingError error = MappingError::Success;
        const Entry* pml4 = TablePointer(m_RootTable);
        const Entry* pdpt = ResolveExistingNextTable(pml4, Pml4Index(virt_addr), error);
        if (pdpt == nullptr) return result;

        const Entry* pd = ResolveExistingNextTable(pdpt, PdptIndex(virt_addr), error);
        if (pd == nullptr) return result;

        const Entry* pt = ResolveExistingNextTable(pd, PdIndex(virt_addr), error);
        if (pt == nullptr) return result;

        const Entry leaf = pt[PtIndex(virt_addr)];
        if ((leaf & Present) == 0 || (leaf & LargePage) != 0) return result;

        const Uint64 physical_base = EntryAddress(leaf).Value();
        const Uint64 offset = PageOffset(virt_addr);

        result.Mapped = true;
        result.Physical = PhysicalAddress(physical_base + offset);
        result.Options = DecodeOptions(leaf);

        // Hardware applies U/S and R/W at every level, and NX at any level.
        // User-copy validation must observe effective permissions too.
        const Entry conjunction = pml4[Pml4Index(virt_addr)] & pdpt[PdptIndex(virt_addr)] & pd[PdIndex(virt_addr)] & leaf;
        const Entry disjunction = pml4[Pml4Index(virt_addr)] | pdpt[PdptIndex(virt_addr)] | pd[PdIndex(virt_addr)] | leaf;
        Uint32 access = static_cast<Uint32>(result.Options.Access);

        if ((conjunction & Writable) == 0) access &= ~static_cast<Uint32>(PageAccess::Write);
        if ((conjunction & User) == 0) access &= ~static_cast<Uint32>(PageAccess::User);
        if ((disjunction & NoExecute) != 0) access &= ~static_cast<Uint32>(PageAccess::Execute);

        result.Options.Access = static_cast<PageAccess>(access);
        return result;
    }

    bool PageMap::IsMapped(VirtualAddress virt_addr) const noexcept {
        return Translate(virt_addr).Mapped;
    }

}
