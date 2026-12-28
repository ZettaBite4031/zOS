#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel {
    [[noreturn]] void SwitchToPermanentKernelStack(Zos::Kernel::Uint64 stack_top, void(*continuation)(void*) noexcept, void* context) noexcept;
}
