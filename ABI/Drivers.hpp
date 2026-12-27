#pragma once

namespace Zos::ABI {
    inline constexpr unsigned long long DriverMagic{ 0x5A4F535359533031ULL };
    inline constexpr unsigned int DriverDescriptorProgramType{ 0x6F5A4F53 };
    inline constexpr unsigned int DriverAbiVersion{ 2 };
    inline constexpr unsigned long long DriverProbeValue{ 0x5A4F53535953ULL };

    enum class DriverMatch : unsigned int {
        None, 
        PciId,
        PciClass,
    };

    struct DriverDescriptor final {
        unsigned long long Magic{ DriverMagic };
        unsigned int Size{ sizeof(DriverDescriptor) };
        unsigned int AbiVersion{ DriverAbiVersion };
        char Name[32]{};
        char Dependency[32]{};
        DriverMatch Match{};
        unsigned short VendorId{};
        unsigned short DeviceId{};
        unsigned char Class{};
        unsigned char Subclass{};
        unsigned char ProgrammingInterface{};
        unsigned char Reserved[5]{};
    };

    enum class DriverStatus : unsigned int {
        Success,
        Rejected,
    };

    struct PciDeviceInformation final {
        unsigned long long ObjectId{};
        unsigned short Segment{};
        unsigned char Bus{};
        unsigned char Device{};
        unsigned char Function{};
        unsigned char Revision{};
        unsigned short VendorId{};
        unsigned short DeviceId{};
        unsigned char Class{};
        unsigned char Subclass{};
        unsigned char ProgrammingInterface{};
        unsigned char HeaderType{};
        unsigned short Command{};
        unsigned int Bars[6]{};
    };

    using DriverLog = bool(*)(const char*) noexcept;
    using DriverProbe = unsigned long long (*)() noexcept;
    using DriverAddDevice = DriverStatus (*)(const PciDeviceInformation*, unsigned long long*) noexcept;
    using DriverProbeDevice = bool (*)(const PciDeviceInformation*, unsigned long long) noexcept;

    struct DriverContext final {
        unsigned int Size{ sizeof(DriverContext) };
        unsigned int AbiVersion{ DriverAbiVersion };
        DriverLog Log{};
    };

    struct DriverInterface final {
        unsigned int Size{ sizeof(DriverInterface) };
        unsigned int AbiVersion{ DriverAbiVersion };
        DriverProbe Probe{};
        DriverAddDevice AddDevice{};
        DriverProbeDevice ProbeDevice{};
    };

    using DriverEntry =  DriverStatus (*)(const DriverContext*, DriverInterface*) noexcept;

    static_assert(sizeof(DriverDescriptor) == 96);
    static_assert(sizeof(PciDeviceInformation) == 48);
    static_assert(sizeof(DriverContext) == 16);
    static_assert(sizeof(DriverInterface) == 32);
}