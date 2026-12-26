#pragma once

namespace Zos::ABI {
    inline constexpr unsigned long long DriverMagic{ 0x5A4F535359533031ULL };
    inline constexpr unsigned int DriverDescriptorProgramType{ 0x6F5A4F53 };
    inline constexpr unsigned int DriverAbiVersion{ 1 };
    inline constexpr unsigned long long DriverProbeValue{ 0x5A4F53535953ULL };

    struct DriverDescriptor final {
        unsigned long long Magic{ DriverMagic };
        unsigned int Size{ sizeof(DriverDescriptor) };
        unsigned int AbiVersion{ DriverAbiVersion };
        char Name[32]{};
        unsigned long long Reserved[2]{};
    };

    enum class DriverStatus : unsigned int {
        Success,
        Rejected,
    };

    using DriverLog = bool(*)(const char*) noexcept;
    using DriverProbe = unsigned long long (*)() noexcept;

    struct DriverContext final {
        unsigned int Size{ sizeof(DriverContext) };
        unsigned int AbiVersion{ DriverAbiVersion };
        DriverLog Log{};
    };

    struct DriverInterface final {
        unsigned int Size{ sizeof(DriverInterface) };
        unsigned int AbiVersion{ DriverAbiVersion };
        DriverProbe Probe{};
    };

    using DriverEntry =  DriverStatus (*)(const DriverContext*, DriverInterface*) noexcept;

    static_assert(sizeof(DriverDescriptor) == 64);
    static_assert(sizeof(DriverContext) == 16);
    static_assert(sizeof(DriverInterface) == 16);
}