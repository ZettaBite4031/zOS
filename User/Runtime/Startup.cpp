#include <User/Runtime/Process.hpp>

#include <ABI/ModuleRuntime.hpp>

extern "C" {
    using StartupFunction = void(*)();

    extern StartupFunction __init_array_start[];
    extern StartupFunction __init_array_end[];
    extern StartupFunction __fini_array_start[];
    extern StartupFunction __fini_array_end[];

    [[noreturn]] void ZosUserRuntimeEntry(const Zos::ABI::ModuleRuntimeBootstrap* modules) noexcept;
}

int main() noexcept;

namespace Zos::User::Runtime {
    void RunTerminationCallbacks() noexcept;
}

/*
 * EnterUserMode currently supplies an aligned empty user stack, not a C-call
 * return address. Normalize RSP and CALL into the C++ runtime, establishing
 * the SysV AMD64 function-entry stack contract.
 */
__asm__(
    ".pushsection .text.UserStartup,\"ax\",@progbits\n"
    ".global _start\n"
    ".type _start,@function\n"
    "_start:\n"
    "    xorq %rbp, %rbp\n"
    "    andq $-16, %rsp\n"
    "    call ZosUserRuntimeEntry\n"
    "    ud2\n"
    ".size _start, .-_start\n"
    ".popsection\n"
);

extern "C" [[noreturn]] void ZosUserRuntimeEntry(const Zos::ABI::ModuleRuntimeBootstrap* modules) noexcept {
    const bool valid_modules =
        modules != nullptr &&
        modules->Magic == Zos::ABI::ModuleRuntimeMagic &&
        modules->Version == Zos::ABI::ModuleRuntimeVersion &&
        modules->InitializerCount <= Zos::ABI::MaximumModuleInitializers &&
        modules->FinalizerCount <= Zos::ABI::MaximumModuleInitializers;

    if (modules != nullptr && !valid_modules)
        Zos::User::Runtime::ExitProcess(0x7F);

    if (valid_modules) {
        for (Zos::ABI::ModuleRuntimeValue i = 0; i < modules->InitializerCount; i++)
            if (modules->Initializers[i] != nullptr)
                modules->Initializers[i]();
    }

    for (auto* entry = __init_array_start; entry != __init_array_end; entry++)
        if (*entry != nullptr) (*entry)();

    const int status = main();
    Zos::User::Runtime::RunTerminationCallbacks();

    // The matching static C++ destructors execute in reverse registration order;
    for (auto* entry = __fini_array_end; entry != __fini_array_start;) {
        --entry;
        if (*entry != nullptr) (*entry)();
    }

    if (valid_modules) {
        for (Zos::ABI::ModuleRuntimeValue i = modules->FinalizerCount; i != 0; i--)
            if (modules->Finalizers[i - 1] != nullptr)
                modules->Finalizers[i - 1]();
    }

    Zos::User::Runtime::ExitProcess(status);
}
