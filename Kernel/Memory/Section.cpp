#include <Kernel/Memory/Section.hpp>

#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Runtime/New.hpp>

namespace Zos::Kernel::Memory {
    namespace {
        [[nodiscard]] constexpr Uint32 AccessBits(PageAccess access) noexcept {
            return static_cast<Uint32>(access);
        }

        inline constexpr Uint32 KnownSectionAccess{
            AccessBits(PageAccess::Read) |
            AccessBits(PageAccess::Write) |
            AccessBits(PageAccess::Execute)
        };
    }

    bool Section::ValidAccess(PageAccess access) noexcept {
        const Uint32 raw = AccessBits(access);
        if ((raw & ~KnownSectionAccess) != 0) return false;
        if (!HasAccess(access, PageAccess::Read)) return false;
        if (HasAccess(access, PageAccess::Write) &&
            HasAccess(access, PageAccess::Execute))
            return false;

        return true;
    }

    SectionError Section::Initialize(PhysicalMemoryManager& physical_memory, KernelHeap& heap, Uint64 page_count, PageAccess maximum_access, CachePolicy cache) noexcept {
        if (LifecycleState() != Objects::ObjectState::Uninitialized || m_Initialized || m_Pages != nullptr) return SectionError::AlreadyInitialized;
        if (!physical_memory.IsInitialized() || !physical_memory.IsMetadataAccessPromoted() ||
            !heap.IsInitialized()) return SectionError::InvalidDependency;

        if (page_count == 0 || page_count > MaximumValue / sizeof(PhysicalAllocation))
            return SectionError::InvalidSize;

        if (!ValidAccess(maximum_access))
            return SectionError::InvalidAccess;

        void* storage{};
        if (heap.Allocate(page_count * sizeof(PhysicalAllocation), storage, alignof(PhysicalAllocation)) != KernelHeapError::Success)
            return SectionError::MetadataAllocationFailed;

        auto* pages = static_cast<PhysicalAllocation*>(storage);
        Uint64 constructed{};
        auto rollback = [&]() noexcept -> bool {
            bool success = true;
            while (constructed != 0) {
                constructed--;
                if (pages[constructed].IsValid() && physical_memory.Release(pages[constructed]) != PhysicalAllocationError::Success)
                    success = false;
                pages[constructed].~PhysicalAllocation();
            }
            if (heap.Free(storage) != KernelHeapError::Success) success = false;
            return success;
        };

        for (Uint64 i = 0; i < page_count; i++) {
            PhysicalAllocation allocation{};
            if (physical_memory.AllocatePage(allocation) != PhysicalAllocationError::Success)
                return rollback() ? SectionError::PhysicalAllocationFailed : SectionError::RollbackFailed;

            const VirtualAddress direct = Layout::DirectMapAddress(allocation.Base());
            if (direct.IsNull()) {
                const bool released = physical_memory.Release(allocation) == PhysicalAllocationError::Success;
                const bool rolled_back = rollback();
                return released && rolled_back ? SectionError::DirectMapUnavailable : SectionError::RollbackFailed;
            }

            auto* bytes = reinterpret_cast<Uint8*>(direct.Value());
            for (Uint64 byte = 0; byte < PageSize; byte++) bytes[byte] = 0;
            new (&pages[i]) PhysicalAllocation(static_cast<PhysicalAllocation&&>(allocation));
            constructed++;
        }

        if (!InitializeObject(ObjectKind, [](Objects::Object& base) noexcept {
            static_cast<Section&>(base).DestroyBacking();
        }))
            return rollback() ? SectionError::ObjectInitializationFailed : SectionError::RollbackFailed;

        m_Physical = &physical_memory;
        m_Heap = &heap;
        m_Pages = pages;
        m_PageCount = page_count;
        m_MappingCount = 0;

        m_MaximumAccess = maximum_access;
        m_Cache = cache;

        m_Initialized = true;
        return SectionError::Success;
    }

    void Section::DestroyBacking() noexcept {
        if (!m_Initialized || m_MappingCount != 0 || m_Physical == nullptr ||
            m_Heap == nullptr || m_Pages == nullptr)
            Diagnostics::Fatal("Section", "destruction with live mapping or invalid ownership");
        for (Uint64 i = 0; i < m_PageCount; ++i) {
            if (m_Physical->Release(m_Pages[i]) != PhysicalAllocationError::Success)
                Diagnostics::Fatal("Section", "physical backing release failed");
            m_Pages[i].~PhysicalAllocation();
        }
        if (m_Heap->Free(m_Pages) != KernelHeapError::Success)
            Diagnostics::Fatal("Section", "metadata release failed");
        m_Pages = nullptr;
        m_PageCount = 0;
        m_Physical = nullptr;
        m_Heap = nullptr;
        m_MaximumAccess = PageAccess::None;
        m_Initialized = false;
    }

    PhysicalAddress Section::Page(Uint64 i) const noexcept {
        if (!m_Initialized || m_Pages == nullptr || i >= m_PageCount) return {};
        return m_Pages[i].Base();
    }

    bool Section::CanMap(PageAccess requested) const noexcept {
        if (!m_Initialized || !ValidAccess(requested)) return false;
        const Uint32 requested_bits = AccessBits(requested);
        const Uint32 maximum_bits = AccessBits(m_MaximumAccess);
        return (requested_bits & ~maximum_bits) == 0;
    }

    void Section::AddMapping() noexcept {
        m_MappingCount++;
    }

    bool Section::RemoveMapping() noexcept {
        if (m_MappingCount == 0) return false;
        m_MappingCount--;
        return true;
    }

    bool Section::Validate() const noexcept {
        if (!m_Initialized || !IsObjectInitialized() || Type() != ObjectKind ||
            m_Pages == nullptr || m_PageCount == 0 || !ValidAccess(m_MaximumAccess))
            return false;

        for (Uint64 i = 0; i < m_PageCount; i++)
            if (!m_Pages[i].IsValid() || m_Pages[i].PageCount() != 1 || m_Pages[i].Base().IsNull())
                return false;

        return true;
    }

    const char* Section::Describe(SectionError error) noexcept {
        switch (error) {
        case SectionError::Success: return "success";
        case SectionError::AlreadyInitialized: return "section is already initialized";
        case SectionError::InvalidDependency: return "section initialization dependency is invalid";
        case SectionError::InvalidSize: return "section size is invalid";
        case SectionError::InvalidAccess: return "section maximum access is invalid";
        case SectionError::MetadataAllocationFailed: return "failed to allocate section page metadata";
        case SectionError::PhysicalAllocationFailed: return "failed to allocate section physical backing";
        case SectionError::DirectMapUnavailable: return "section backing is outside the kernel direct map";
        case SectionError::ObjectInitializationFailed: return "failed to initialize section object identity";
        case SectionError::RollbackFailed: return "failed to roll back section initialization";
        default: return "unknown section error";
        }
    }
}
