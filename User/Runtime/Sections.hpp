#pragma once

#include <ABI/Memory.hpp>
#include <User/Runtime/Handles.hpp>

namespace Zos::User::Runtime {
    [[nodiscard]] void* MapSection(Handle section, unsigned long long section_page_offset, unsigned long long page_count, ABI::MemoryProtection protection) noexcept;
    [[nodiscard]] bool UnmapView(void* base) noexcept;
}
