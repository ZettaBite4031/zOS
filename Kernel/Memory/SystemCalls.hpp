#pragma once

#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::SystemCalls {
    struct Context;
}

namespace Zos::Kernel::Memory::SystemCalls {
    [[nodiscard]] Uint64 MapSection(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 section_page_offset, Uint64 page_count, Uint64 raw_protection) noexcept;

    [[nodiscard]] Uint64 UnmapView(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_base) noexcept;
}
