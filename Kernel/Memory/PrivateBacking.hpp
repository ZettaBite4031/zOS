#pragma once

#include <Kernel/Architecture/AMD64/Paging.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Memory/PhysicalMemory.hpp>

namespace Zos::Kernel::Memory {
    // Private image owners must remove their translations before returning
    // physical ownership. A partially constructed image can have holes.
    inline void ReleasePrivateBacking(Architecture::AMD64::PageMap& map,
        PhysicalMemoryManager& physical, VirtualSpan span, PhysicalAllocation& backing,
        bool complete) noexcept {
        if (map.IsActive() || (backing.IsValid() && backing.PageCount() != span.PageCount))
            Diagnostics::Fatal("Memory", "invalid private backing teardown");
        for (Uint64 i = 0; i < span.PageCount; ++i) {
            const auto address = span.Base + i * PageSize;
            const auto translated = map.Translate(address);
            if (!translated.Mapped) {
                if (complete) Diagnostics::Fatal("Memory", "missing private backing translation");
                continue;
            }
            if (!backing.IsValid() || translated.Physical != backing.Base() + i * PageSize ||
                !HasAccess(translated.Options.Access, PageAccess::User) ||
                map.UnmapPage(address) != Architecture::AMD64::MappingError::Success)
                Diagnostics::Fatal("Memory", "cannot withdraw private backing translation");
        }
        if (backing.IsValid() && physical.Release(backing) != PhysicalAllocationError::Success)
            Diagnostics::Fatal("Memory", "private backing release failed");
    }
}
