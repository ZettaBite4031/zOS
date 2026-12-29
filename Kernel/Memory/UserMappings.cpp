#include <Kernel/Memory/UserMappings.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Runtime/New.hpp>
#include <Kernel/Architecture/AMD64/Instructions.hpp>

namespace Zos::Kernel::Memory {
    namespace {
        [[nodiscard]] constexpr PageAccess UserProtection(PageAccess protection) noexcept {
            return protection | PageAccess::User;
        }

        [[nodiscard]] MappingOptions MappingFor(const Section& section, PageAccess protection) noexcept {
            return MappingOptions{
                .Access = UserProtection(protection),
                .Cache = section.Cache(),
            };
        }
    }

    UserMappingError UserMappings::Initialize(Architecture::AMD64::PageMap& page_map, KernelHeap& heap) noexcept {
        if (m_Initialized) return UserMappingError::AlreadyInitialized;
        if (!page_map.IsInitialized() || !heap.IsInitialized())
            return UserMappingError::InvalidDependency;

        const VirtualAllocationError address_error = m_Addresses.InitializeRuntime(Layout::UserDynamicSpan(), heap);
        if (address_error != VirtualAllocationError::Success)
            return UserMappingError::VirtualReservationFailed;

        m_PageMap = &page_map;
        m_Heap = &heap;

        m_ViewHead = nullptr;
        m_ViewTail = nullptr;
        m_ViewCount = 0;
        m_MappedPages = 0;

        m_Initialized = true;
        return UserMappingError::Success;
    }

    UserMappings::View* UserMappings::AllocateView() noexcept {
        if (m_Heap == nullptr) return nullptr;

        void* storage{};
        if (m_Heap->Allocate(sizeof(View), storage, alignof(View)) != KernelHeapError::Success)
            return nullptr;
        return new (storage) View{};
    }

    bool UserMappings::FreeView(View& view) noexcept {
        if (m_Heap == nullptr) return false;
        view.~View();
        return m_Heap->Free(&view) == KernelHeapError::Success;
    }

    void UserMappings::InsertView(View& view) noexcept {
        view.Previous = m_ViewTail;
        view.Next = nullptr;
        if (m_ViewTail != nullptr) m_ViewTail->Next = &view;
        else m_ViewHead = &view;
        m_ViewTail = &view;
        m_ViewCount++;
        m_MappedPages += view.PageCount;
    }

    void UserMappings::RemoveView(View& view) noexcept {
        if (view.Previous != nullptr) view.Previous->Next = view.Next;
        else m_ViewHead = view.Next;
        if (view.Next != nullptr) view.Next->Previous = view.Previous;
        else m_ViewTail = view.Previous;
        view.Previous = nullptr;
        view.Next = nullptr;
        if (m_ViewCount != 0) m_ViewCount--;
        m_MappedPages -= view.PageCount;
    }

    UserMappings::View* UserMappings::FindView(VirtualAddress base) noexcept {
        for (View* view = m_ViewHead; view != nullptr; view = view->Next)
            if (view->Reservation.IsValid() && view->Reservation.Base() == base)
                return view;
        return nullptr;
    }

    const UserMappings::View* UserMappings::FindView(VirtualAddress base) const noexcept {
        for (const View* view = m_ViewHead; view != nullptr; view = view->Next)
            if (view->Reservation.IsValid() && view->Reservation.Base() == base)
                return view;
        return nullptr;
    }

    bool UserMappings::RestorePages(const View& view, Uint64 page_count) noexcept {
        if (m_PageMap == nullptr || !view.SectionReference ||
            !view.Reservation.IsValid() || page_count > view.PageCount)
            return false;

        const Section& section = *view.SectionReference;
        const MappingOptions options = MappingFor(section, view.Protection);
        for (Uint64 page = 0; page < page_count; page++)
            if (m_PageMap->MapPage(view.Reservation.Base() + page * PageSize, section.Page(view.SectionPageOffset + page), options) != Architecture::AMD64::MappingError::Success)
                return false;
        return true;
    }

    bool UserMappings::ViewMatchesPageMap(const View& view) const noexcept {
        if (m_PageMap == nullptr || !view.SectionReference ||
            !view.Reservation.IsValid() || view.PageCount == 0)
            return false;

        const Section& section = *view.SectionReference;
        if (!section.IsInitialized() || !section.CanMap(view.Protection) ||
            view.SectionPageOffset > section.PageCount() || view.PageCount > section.PageCount() - view.SectionPageOffset)
            return false;

        const PageAccess expected_access = UserProtection(view.Protection);
        for (Uint64 page = 0; page < view.PageCount; page++) {
            const auto translation = m_PageMap->Translate(view.Reservation.Base() + page * PageSize);
            if (!translation.Mapped || translation.Physical != section.Page(view.SectionPageOffset + page) ||
                translation.Options.Access != expected_access || translation.Options.Cache != section.Cache())
                return false;
        }

        return true;
    }

    UserMappingError UserMappings::MapSection(Section& section, Uint64 section_page_offset, Uint64 page_count, PageAccess protection, VirtualAddress& output) noexcept {
        Objects::ObjectReference<Section> reference{};
        if (!Objects::ObjectReference<Section>::Acquire(section, reference)) return UserMappingError::ReferenceFailed;
        return MapSection(reference, section_page_offset, page_count, protection, output);
    }

    UserMappingError UserMappings::MapSection(Objects::ObjectReference<Section>& reference, Uint64 section_page_offset, Uint64 page_count, PageAccess protection, VirtualAddress& output) noexcept {
        if (!reference) return UserMappingError::ReferenceFailed;
        Section& section = *reference;
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized || m_PageMap == nullptr || m_Heap == nullptr)
            return UserMappingError::NotInitialized;

        if (!output.IsNull())
            return UserMappingError::OutputAlreadyMapped;

        if (!section.IsInitialized() || section_page_offset > section.PageCount() ||
            page_count == 0 || page_count > section.PageCount() - section_page_offset)
            return UserMappingError::InvalidSectionRange;

        if (!section.CanMap(protection))
            return UserMappingError::InvalidProtection;

        // Bound user-controlled kernel metadata, page-table growth, and work.
        // Refuse before allocating or retaining a section reference.
        if (m_ViewCount >= MaximumViews || m_MappedPages > MaximumMappedPages || page_count > MaximumMappedPages - m_MappedPages)
            return UserMappingError::LimitExceeded;

        View* view = AllocateView();
        if (view == nullptr)
            return UserMappingError::MetadataAllocationFailed;

        if (!reference.Clone(view->SectionReference)) {
            (void)FreeView(*view);
            return UserMappingError::ReferenceFailed;
        }

        const VirtualAllocationConstraints constraints{
            .Alignment = PageSize,
            .Preference = VirtualAllocationPreference::LowAddresses,
        };

        if (m_Addresses.Reserve(page_count, view->Reservation, constraints) != VirtualAllocationError::Success) {
            view->SectionReference.Reset();
            return FreeView(*view) ? UserMappingError::VirtualReservationFailed : UserMappingError::MetadataReleaseFailed;
        }

        view->SectionPageOffset = section_page_offset;
        view->PageCount = page_count;
        view->Protection = protection;

        const MappingOptions options = MappingFor(section, protection);
        Uint64 mapped_pages{};
        for (; mapped_pages < page_count; mapped_pages++) {
            const auto error = m_PageMap->MapPage(view->Reservation.Base() + mapped_pages * PageSize, section.Page(section_page_offset + mapped_pages), options);
            if (error == Architecture::AMD64::MappingError::Success) continue;
            bool rollback_success = true;
            while (mapped_pages != 0) {
                --mapped_pages;
                if (m_PageMap->UnmapPage(view->Reservation.Base() + mapped_pages * PageSize) != Architecture::AMD64::MappingError::Success)
                    rollback_success = false;
            }
            if (m_Addresses.Release(view->Reservation) != VirtualAllocationError::Success)
                rollback_success = false;

            // Do not drop the backing reference if an installed PTE could
            // still point at it. This invariant failure cannot be recovered.
            if (!rollback_success) Diagnostics::Fatal("Section", "failed to roll back live mapping");
            view->SectionReference.Reset();
            if (!FreeView(*view)) rollback_success = false;

            return rollback_success ? UserMappingError::MappingFailed : UserMappingError::RollbackFailed;
        }

        section.AddMapping();
        InsertView(*view);

        output = view->Reservation.Base();
        return UserMappingError::Success;
    }

    UserMappingError UserMappings::UnmapView(VirtualAddress base) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized || m_PageMap == nullptr || m_Heap == nullptr)
            return UserMappingError::NotInitialized;

        if (base.IsNull())
            return UserMappingError::ViewNotFound;

        View* view = FindView(base);
        if (view == nullptr)
            return UserMappingError::ViewNotFound;

        if (m_ViewCount == 0 || view->PageCount > m_MappedPages || !ViewMatchesPageMap(*view))
            return UserMappingError::CorruptView;

        Uint64 unmapped_pages{};
        for (; unmapped_pages < view->PageCount; unmapped_pages++) {
            if (m_PageMap->UnmapPage(base + unmapped_pages * PageSize) == Architecture::AMD64::MappingError::Success)
                continue;
            return RestorePages(*view, unmapped_pages) ? UserMappingError::MappingFailed : UserMappingError::RollbackFailed;
        }

        if (m_Addresses.Release(view->Reservation) != VirtualAllocationError::Success)
            return RestorePages(*view, view->PageCount) ? UserMappingError::VirtualReleaseFailed : UserMappingError::RollbackFailed;

        Section& section = *view->SectionReference;

        RemoveView(*view);
        if (!section.RemoveMapping())
            return UserMappingError::CorruptView;

        view->SectionReference.Reset();
        if (!FreeView(*view))
            return UserMappingError::MetadataReleaseFailed;

        return UserMappingError::Success;
    }

    bool UserMappings::Destroy() noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || m_PageMap == nullptr || m_PageMap->IsActive() ||
            m_ViewCount != 0 || m_MappedPages != 0 || m_ViewHead != nullptr ||
            m_ViewTail != nullptr || !m_Addresses.DestroyRuntime()) return false;
        m_PageMap = nullptr;
        m_Heap = nullptr;
        m_Initialized = false;
        return true;
    }

    UserMappingError UserMappings::UnmapAll() noexcept {
        if (!m_Initialized) return UserMappingError::NotInitialized;
        while (m_ViewHead != nullptr) {
            if (!m_ViewHead->Reservation.IsValid())
                return UserMappingError::CorruptView;
            const VirtualAddress base = m_ViewHead->Reservation.Base();
            const UserMappingError error = UnmapView(base);
            if (error != UserMappingError::Success) return error;
        }
        return UserMappingError::Success;
    }

    bool UserMappings::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};

        if (!m_Initialized || m_PageMap == nullptr || m_Heap == nullptr || !m_PageMap->IsInitialized() ||
            !m_Heap->IsInitialized() || !m_Addresses.Validate()) return false;

        Uint64 count{};
        const View* previous{};
        for (const View* view = m_ViewHead; view != nullptr; view = view->Next) {
            ++count;
            if (view->Previous != previous || !ViewMatchesPageMap(*view))
                return false;
            previous = view;
        }

        if (previous != m_ViewTail || count != m_ViewCount)
            return false;
        return true;
    }

    const char* UserMappings::Describe(UserMappingError error) noexcept {
        switch (error) {
        case UserMappingError::Success: return "success";
        case UserMappingError::AlreadyInitialized: return "user mapping state is already initialized";
        case UserMappingError::NotInitialized: return "user mapping state is not initialized";
        case UserMappingError::InvalidDependency: return "user mapping dependency is invalid";
        case UserMappingError::InvalidSectionRange: return "section mapping range is invalid";
        case UserMappingError::InvalidProtection: return "section mapping protection is invalid";
        case UserMappingError::OutputAlreadyMapped: return "mapping output already contains an address";
        case UserMappingError::MetadataAllocationFailed: return "failed to allocate user view metadata";
        case UserMappingError::VirtualReservationFailed: return "failed to reserve user virtual address space";
        case UserMappingError::ReferenceFailed: return "failed to retain section object lifetime";
        case UserMappingError::MappingFailed: return "failed to update the process page map";
        case UserMappingError::ViewNotFound: return "mapped view was not found";
        case UserMappingError::CorruptView: return "mapped view state is corrupt";
        case UserMappingError::VirtualReleaseFailed: return "failed to release mapped-view address space";
        case UserMappingError::MetadataReleaseFailed: return "failed to release mapped-view metadata";
        case UserMappingError::RollbackFailed: return "failed to roll back mapping initialization";
        case UserMappingError::LimitExceeded: return "process section-view or mapped-page limit reached";
        default: return "unknown user mapping error";
        }
    }
}
