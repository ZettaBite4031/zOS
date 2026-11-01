#pragma once

#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::Processes {
    class Process;
}

namespace Zos::Kernel::Memory {
    enum class UserCopyError : Uint32 {
        Success,
        InvalidDependency,
        InvalidRange,
        NotMapped,
        AccessDenied,
        DirectMapUnavailable,
    };

    [[nodiscard]] UserCopyError ValidateUserWrite(const Processes::Process& process, VirtualAddress destination, Uint64 size) noexcept;

    [[nodiscard]] UserCopyError CopyToUser(const Processes::Process& process, VirtualAddress destination, const void* source, Uint64 size) noexcept;

    [[nodiscard]] const char* Describe(UserCopyError error) noexcept;
}
