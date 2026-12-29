#pragma once

#include <Kernel/Memory/BootstrapMetadata.hpp>
#include <Kernel/Memory/Layout.hpp>

namespace Zos::Kernel::Architecture::AMD64 {
    enum class PageMapInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        PhysicalAllocationFailed,
        VirtualAllocationFailed,
        MetadataAllocationFailed,
        PhysicalAddressUnsupported,
    };

    enum class PageMapActivationError : Uint32 {
        Success,
        NotInitialized,
        AlreadyActive,
        InterruptsEnabled,
        ExecuteDisableUnsupported,
        UnsupportedPagingMode,
        DirectMapUnavailable,
        ProtectionEnableFailed,
        RootTableMismatch,
    };

    enum class PageMapMetadataPromotionError : Uint32 {
        Success,
        NotInitialized,
        AlreadyPromoted,
        InvalidDependency,
        CorruptState,
        AllocationFailed,
        ValidationFailed,
        RollbackFailed,
    };

    enum class PageMapKernelMappingInstallError : Uint32 {
        Success,
        NotInitialized,
        InvalidSource,
        DestinationNotEmpty,
        UnsupportedLargePage,
        MappingFailed,
        ValidationFailed,
    };

    enum class PageMapSwitchError : Uint32 {
        Success,
        NotInitialized,
        InvalidState,
        InterruptsEnabled,
        RootTableMismatch,
    };

    enum class MappingError : Uint32 {
        Success,
        NotInitialized,
        InvalidVirtualAddress,
        InvalidPhysicalAddress,
        InvalidPermissions,
        AlreadyMapped,
        NotMapped,
        PhysicalAllocationFailed,
        VirtualAllocationFailed,
        MetadataAllocationFailed,
        UnsupportedLargePage,
        CorruptPageTable,
    };

    struct TranslationResult final {
        bool Mapped{};
        Memory::PhysicalAddress Physical{};
        Memory::MappingOptions Options{};
    };

    struct PageMapStatistics final {
        Uint64 TablePages{};
        Uint64 MappedPages{};
    };

    class PageMap final {
    public:
        constexpr PageMap() noexcept = default;
        PageMap(const PageMap&) = delete;
        PageMap& operator=(const PageMap&) = delete;

        [[nodiscard]] PageMapInitializationError Initialize(Memory::PhysicalMemoryManager& physical_memory, Memory::BootstrapMetadataArena& metadata) noexcept;
        [[nodiscard]] PageMapInitializationError InitializeRuntime(Memory::PhysicalMemoryManager& physical_memory) noexcept;
        // Destroy only inactive runtime roots, after all user leaves are removed.
        [[nodiscard]] bool DestroyRuntime() noexcept;
        [[nodiscard]] PageMapKernelMappingInstallError InstallKernelMappingsFrom(const PageMap& kernel_page_map) noexcept;

        [[nodiscard]] PageMapSwitchError SwitchTo() noexcept;
        [[nodiscard]] PageMapActivationError Activate() noexcept;
        [[nodiscard]] PageMapMetadataPromotionError PromoteMetadata() noexcept;

        [[nodiscard]] MappingError MapPage(Memory::VirtualAddress virt_addr, Memory::PhysicalAddress phys_addr, Memory::MappingOptions options) noexcept;
        [[nodiscard]] MappingError MapRange(Memory::VirtualAddress virt_addr, Memory::PhysicalAddress phys_addr, Uint64 page_count, Memory::MappingOptions options) noexcept;
        [[nodiscard]] MappingError SetDirectMapWritable(Memory::PhysicalAddress phys_addr, bool writable) noexcept;
        [[nodiscard]] MappingError UnmapPage(Memory::VirtualAddress virt_addr) noexcept;

        [[nodiscard]] TranslationResult Translate(Memory::VirtualAddress virt_addr) const noexcept;
        [[nodiscard]] bool IsMapped(Memory::VirtualAddress virt_addr) const noexcept;
        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return !m_RootTable.IsNull(); }
        [[nodiscard]] bool IsActive() const noexcept { return IsInitialized() && CurrentRootTable() == m_RootTable; }
        [[nodiscard]] bool IsMetadataPromoted() const noexcept { return m_MetadataPromoted; }
        [[nodiscard]] Memory::PhysicalAddress RootTable() const noexcept { return m_RootTable; }
        [[nodiscard]] const PageMapStatistics& Statistics() const noexcept { return m_Statistics; }
        [[nodiscard]] Uint64 TablePageCount() const noexcept { return m_Statistics.TablePages; }

        [[nodiscard]] Memory::PhysicalAddress TablePage(Uint64 index) const noexcept;
        [[nodiscard]] static Memory::PhysicalAddress CurrentRootTable() noexcept;
        [[nodiscard]] static bool IsCanonical(Memory::VirtualAddress address) noexcept;

        [[nodiscard]] static const char* Describe(PageMapInitializationError error) noexcept;
        [[nodiscard]] static const char* Describe(PageMapActivationError error) noexcept;
        [[nodiscard]] static const char* Describe(PageMapMetadataPromotionError error) noexcept;
        [[nodiscard]] static const char* Describe(PageMapKernelMappingInstallError error) noexcept;
        [[nodiscard]] static const char* Describe(PageMapSwitchError error) noexcept;
        [[nodiscard]] static const char* Describe(MappingError error) noexcept;

    private:
        using Entry = Uint64;

        [[nodiscard]] static Memory::VirtualAddress ComposeVirtualAddress(Uint64 pml4, Uint64 pdpt, Uint64 pd, Uint64 pt) noexcept;

        [[nodiscard]] bool OwnsOrSharesTable(Memory::PhysicalAddress address) const noexcept;

        inline static constexpr Uint64 EntriesPerTable{ 512 };
        inline static constexpr Uint64 AddressMask{ 0x000FFFFFFFFFF000ULL };
        inline static constexpr Uint64 MinimumMappableVirtualAddress{ 64 * 1024 };

        static_assert(sizeof(Entry) * EntriesPerTable == Memory::PageSize);

        enum EntryFlag : Uint64 {
            Present = 1ULL << 0,
            Writable = 1ULL << 1,
            User = 1ULL << 2,
            PageWriteThrough = 1ULL << 3,
            PageCacheDisable = 1ULL << 4,
            Accessed = 1ULL << 5,
            Dirty = 1ULL << 6,
            LargePage = 1ULL << 7,
            Global = 1ULL << 8,
            NoExecute = 1ULL << 63,
        };

        struct TableRecord final {
            Memory::PhysicalAddress Address{};
            Memory::PhysicalAllocation Ownership{};
            TableRecord* Previous{};
            TableRecord* Next{};
            TableRecord* NextFree{};
        };

        struct MetadataPage final {
            Memory::PhysicalAllocation Ownership{};
            MetadataPage* Next{};
            Uint64 UsedRecords{};
        };

        struct MetadataPool final {
            MetadataPage* Head{};
            MetadataPage* Tail{};
        };

        inline static constexpr Uint64 MetadataRecordsOffset{ (sizeof(MetadataPage) + alignof(TableRecord) - 1) & ~(static_cast<Uint64>(alignof(TableRecord)) - 1) };
        inline static constexpr Uint64 MetadataRecordsPerPage{ (Memory::PageSize - MetadataRecordsOffset) / sizeof(TableRecord) };

        static_assert(MetadataRecordsOffset < Memory::PageSize);
        static_assert(MetadataRecordsPerPage != 0);

        struct TableResolution final {
            Entry* ParentEntry{};
            Entry OriginalEntry{};
            Memory::PhysicalAddress Address{};
            bool Created{};
            bool Modified{};
        };

        [[nodiscard]] static Uint64 Pml4Index(Memory::VirtualAddress address) noexcept;
        [[nodiscard]] static Uint64 PdptIndex(Memory::VirtualAddress address) noexcept;
        [[nodiscard]] static Uint64 PdIndex(Memory::VirtualAddress address) noexcept;
        [[nodiscard]] static Uint64 PtIndex(Memory::VirtualAddress address) noexcept;
        [[nodiscard]] static Uint64 PageOffset(Memory::VirtualAddress address) noexcept;
        [[nodiscard]] static bool ValidOptions(Memory::MappingOptions options) noexcept;
        [[nodiscard]] static Uint64 LeafFlags(Memory::MappingOptions options) noexcept;
        [[nodiscard]] static Memory::MappingOptions DecodeOptions(Entry entry) noexcept;
        [[nodiscard]] static Memory::PhysicalAddress EntryAddress(Entry entry) noexcept;
        [[nodiscard]] static bool TableIsEmpty(const Entry* table) noexcept;
        static void InvalidatePage(Memory::VirtualAddress address) noexcept;

        [[nodiscard]] static bool MoveOwnership(Memory::PhysicalAllocation& destination, Memory::PhysicalAllocation& source) noexcept;
        [[nodiscard]] static TableRecord* MetadataRecordAt(MetadataPage& page, Uint64 index) noexcept;
        [[nodiscard]] static const TableRecord* MetadataRecordAt(const MetadataPage& page, Uint64 index) noexcept;
        [[nodiscard]] bool AllocateMetadataPage(MetadataPool& pool) noexcept;
        [[nodiscard]] TableRecord* AllocatePermanentTableRecord(MetadataPool& pool) noexcept;
        [[nodiscard]] bool DestroyMetadataPool(MetadataPool& pool) noexcept;
        [[nodiscard]] bool PermanentMetadataContains(const TableRecord* record) const noexcept;

        [[nodiscard]] Entry* TablePointer(Memory::PhysicalAddress address) const noexcept;
        [[nodiscard]] PageMapInitializationError AllocateTable(Memory::PhysicalAddress& output) noexcept;
        [[nodiscard]] MappingError AllocateTableForMapping(Memory::PhysicalAddress& output) noexcept;
        [[nodiscard]] TableRecord* AcquireTableRecord() noexcept;
        [[nodiscard]] TableRecord* FindTableRecord(Memory::PhysicalAddress address) noexcept;
        [[nodiscard]] const TableRecord* FindTableRecord(Memory::PhysicalAddress address) const noexcept;
        [[nodiscard]] bool ReleaseTable(Memory::PhysicalAddress address) noexcept;
        [[nodiscard]] MappingError ResolveNextTable(Entry* table, Uint64 index, bool user_mapping, TableResolution& output) noexcept;
        [[nodiscard]] const Entry* ResolveExistingNextTable(const Entry* table, Uint64 index, MappingError& error) const noexcept;
        [[nodiscard]] Entry* ResolveExistingNextTable(Entry* table, Uint64 index, MappingError& error) noexcept;
        [[nodiscard]] bool RollbackResolution(TableResolution& resolution) noexcept;
        void RecycleTableRecord(TableRecord& record) noexcept;

        bool m_RuntimeOwned{};
        Uint64 m_UserMappings{};
        mutable Uint64 m_SharingCount{};
        bool m_DirectMapAccess{};
        bool m_MetadataPromoted{};
        Memory::PhysicalMemoryManager* m_PhysicalMemory{};
        Memory::BootstrapMetadataArena* m_BootstrapMetadata{};
        const PageMap* m_KernelPageMap{};
        Memory::PhysicalAddress m_RootTable{};
        TableRecord* m_TableRecords{};
        TableRecord* m_RecycledTableRecords{};
        MetadataPool m_PermanentMetadata{};
        PageMapStatistics m_Statistics{};
    };
}
