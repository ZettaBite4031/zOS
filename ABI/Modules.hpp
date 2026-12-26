#pragma once

namespace Zos::ABI {
    using ModuleValue = unsigned long long;
    using ModuleVersionPart = unsigned short;

    inline constexpr ModuleValue ZdlDescriptorMagic{ 0x5A4F535A444C3031ULL };
    inline constexpr ModuleVersionPart ZdlFormatVersion{ 1 };
    inline constexpr ModuleVersionPart ZdlAbiMajor{ 1 };
    inline constexpr ModuleVersionPart ZdlAbiMinor{ 0 };
    inline constexpr unsigned long long MaximumZdlNameBytes{ 64 };

    enum class ModuleKind : unsigned short {
        UserDynamicLibrary = 1,
    };

    struct ModuleVersion final {
        ModuleVersionPart Major{};
        ModuleVersionPart Minor{};
        ModuleVersionPart Patch{};
        ModuleVersionPart Reserved{};
    };

    struct ZdlDescriptor final {
        ModuleValue Magic{ ZdlDescriptorMagic };
        ModuleVersionPart FormatVersion{ ZdlFormatVersion };
        ModuleKind Kind{ ModuleKind::UserDynamicLibrary };
        ModuleVersionPart AbiMajor{ ZdlAbiMajor };
        ModuleVersionPart AbiMinor{ ZdlAbiMinor };
        ModuleVersion Version{};
        ModuleValue RequiredFeatures{};
        char Name[MaximumZdlNameBytes]{};
        ModuleValue Reserved[4]{};
    };

    static_assert(sizeof(ModuleVersion) == 8);
    static_assert(sizeof(ZdlDescriptor) == 128);
}
