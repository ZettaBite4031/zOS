#pragma once

#include <ABI/Memory.hpp>

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Memory/KernelHeap.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Memory/VirtualAddressAllocator.hpp>
#include <Kernel/Objects/Object.hpp>

namespace Zos::Kernel::Memory {
    enum class UserMappingError : Uint32 {
        Success,
        AlreadyInitialized,
        NotInitialized,
        InvalidDependency,
        InvalidSectionRange,
        InvalidProtection,
        OutputAlreadyMapped,
        MetadataAllocationFailed,
        VirtualReservationFailed,
        ReferenceFailed,
        MappingFailed,
        ViewNotFound,
        CorruptView,
        VirtualReleaseFailed,
        MetadataReleaseFailed,
        RollbackFailed,
        LimitExceeded,
    };

    class UserMappings final {
    public:
        inline static constexpr Uint64 MaximumViews{ ABI::MaximumSectionViews };
        inline static constexpr Uint64 MaximumMappedPages{ ABI::MaximumSectionMappedPages };

        constexpr UserMappings() noexcept = default;

        UserMappings(const UserMappings&) = delete;
        UserMappings& operator=(const UserMappings&) = delete;

        [[nodiscard]] UserMappingError Initialize(Architecture::AMD64::PageMap& page_map, KernelHeap& heap) noexcept;

        [[nodiscard]] UserMappingError MapSection(Section& section, Uint64 section_page_offset, Uint64 page_count, PageAccess protection, VirtualAddress& output) noexcept;

        [[nodiscard]] UserMappingError MapSection(Objects::ObjectReference<Section>& reference, Uint64 section_page_offset, Uint64 page_count, PageAccess protection, VirtualAddress& output) noexcept;

        [[nodiscard]] UserMappingError UnmapView(VirtualAddress base) noexcept;

        [[nodiscard]] bool Destroy() noexcept;
        [[nodiscard]] UserMappingError UnmapAll() noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 ViewCount() const noexcept { return m_ViewCount; }
        [[nodiscard]] Uint64 MappedPageCount() const noexcept { return m_MappedPages; }
        [[nodiscard]] const VirtualAddressAllocator& Addresses() const noexcept { return m_Addresses; }

        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] static const char* Describe(UserMappingError error) noexcept;

    private:
        struct View final {
            Objects::ObjectReference<Section> SectionReference{};
            VirtualReservation Reservation{};

            Uint64 SectionPageOffset{};
            Uint64 PageCount{};
            PageAccess Protection{ PageAccess::None };

            View* Previous{};
            View* Next{};
        };

        [[nodiscard]] View* AllocateView() noexcept;
        [[nodiscard]] bool FreeView(View& view) noexcept;

        [[nodiscard]] View* FindView(VirtualAddress base) noexcept;
        [[nodiscard]] const View* FindView(VirtualAddress base) const noexcept;

        [[nodiscard]] bool ViewMatchesPageMap(const View& view) const noexcept;

        [[nodiscard]] bool RestorePages(const View& view, Uint64 page_count) noexcept;

        void InsertView(View& view) noexcept;
        void RemoveView(View& view) noexcept;

        Architecture::AMD64::PageMap* m_PageMap{};
        KernelHeap* m_Heap{};

        VirtualAddressAllocator m_Addresses{};

        View* m_ViewHead{};
        View* m_ViewTail{};
        Uint64 m_ViewCount{};
        Uint64 m_MappedPages{};

        bool m_Initialized{};
    };
}
