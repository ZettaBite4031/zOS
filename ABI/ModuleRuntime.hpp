#pragma once

namespace Zos::ABI {
    using ModuleRuntimeValue = unsigned long long;
    using ModuleInitializer = void(*)();

    inline constexpr ModuleRuntimeValue ModuleRuntimeMagic{ 0x5A4F534D4F445254ULL };
    inline constexpr ModuleRuntimeValue ModuleRuntimeVersion{ 1 };
    inline constexpr ModuleRuntimeValue MaximumModuleInitializers{ 32 };

    struct ModuleRuntimeBootstrap final {
        ModuleRuntimeValue Magic{ ModuleRuntimeMagic };
        ModuleRuntimeValue Version{ ModuleRuntimeVersion };
        ModuleRuntimeValue InitializerCount{};
        ModuleRuntimeValue FinalizerCount{};
        ModuleInitializer Initializers[MaximumModuleInitializers]{};
        ModuleInitializer Finalizers[MaximumModuleInitializers]{};
    };

    static_assert(sizeof(ModuleRuntimeBootstrap) <= 4096);
}
