#pragma once

#include <Kernel/Memory/KernelHeap.hpp>
#include <Kernel/Memory/PhysicalMemory.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/Object.hpp>

namespace Zos::Kernel::Memory {
    class UserMappings;

    inline constexpr Objects::AccessMask SectionMapRead{ 1ULL << 0 };
    inline constexpr Objects::AccessMask SectionMapWrite{ 1ULL << 1 };
    inline constexpr Objects::AccessMask SectionMapExecute{ 1ULL << 2 };
    inline constexpr Objects::AccessMask SectionQuery{ 1ULL << 3 };

    enum class SectionError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        InvalidSize,
        InvalidAccess,
        MetadataAllocationFailed,
        PhysicalAllocationFailed,
        DirectMapUnavailable,
        ObjectInitializationFailed,
        RollbackFailed,
    };

    class Section final : public Objects::Object {
    public:
        inline constexpr static Objects::ObjectType ObjectKind{ Objects::ObjectType::Section };

        constexpr Section() noexcept = default;

        Section(const Section&) = delete;
        Section& operator=(const Section&) = delete;

        [[nodiscard]] SectionError Initialize(PhysicalMemoryManager& physical_memory, KernelHeap& heap, Uint64 page_count, PageAccess maximum_access, CachePolicy cache = CachePolicy::WriteBack) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 PageCount() const noexcept { return m_PageCount; }

        [[nodiscard]] PhysicalAddress Page(Uint64 index) const noexcept;

        [[nodiscard]] PageAccess MaximumAccess() const noexcept { return m_MaximumAccess; }
        [[nodiscard]] CachePolicy Cache() const noexcept { return m_Cache; }
        [[nodiscard]] Uint64 MappingCount() const noexcept { return m_MappingCount; }

        [[nodiscard]] bool CanMap(PageAccess requested) const noexcept;

        [[nodiscard]] bool Validate() const noexcept;
        [[nodiscard]] static const char* Describe(SectionError error) noexcept;

    private:
        friend class UserMappings;

        static bool ValidAccess(PageAccess access) noexcept;

        void AddMapping() noexcept;
        [[nodiscard]] bool RemoveMapping() noexcept;

        void DestroyBacking() noexcept;
        PhysicalMemoryManager* m_Physical{};
        KernelHeap* m_Heap{};
        PhysicalAllocation* m_Pages{};
        Uint64 m_PageCount{};
        Uint64 m_MappingCount{};

        PageAccess m_MaximumAccess{ PageAccess::None };
        CachePolicy m_Cache{ CachePolicy::WriteBack };

        bool m_Initialized{};
    };
}
