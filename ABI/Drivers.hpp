#pragma once

#include <ABI/Devices.hpp>

namespace Zos::ABI {
    inline constexpr unsigned long long DriverMagic{ 0x5A4F535359533031ULL };
    inline constexpr unsigned int DriverDescriptorProgramType{ 0x6F5A4F53 };
    inline constexpr unsigned int DriverAbiVersion{ 6 };
    inline constexpr unsigned long long DriverProbeValue{ 0x5A4F53535953ULL };

    enum class DriverMatch : unsigned int {
        None,
        PciId,
        PciClass,
    };

    // The authenticated driver explicitly admits an exclusive, idle PCI endpoint
    // for BAR sizing and command-register ownership during boot.
    enum class DriverResources : unsigned int { None, IdlePciEndpoint };
    // Physical DMA without remapping is an explicit trusted boot-driver opt-in.
    enum class DriverDmaPolicy : unsigned int { None, TranslatedOnly, AllowUntranslated };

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
        DriverResources Resources{};
        DriverDmaPolicy DmaPolicy{};
        unsigned long long DmaAddressLimit{};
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

    enum class ResourceType : unsigned int {
        None,
        Memory32,
        Memory64,
        Port,
    };

    struct ResourceInformation final {
        unsigned long long Base{};
        unsigned long long Length{};
        ResourceType Type{};
        unsigned int Prefetchable{};
    };

    struct DmaBuffer final {
        void* VirtualBase{};
        unsigned long long DeviceAddress{};
        unsigned long long Length{};
    };

    // Stable for the binding lifetime; callbacks reject closed leases.
    // The kernel owns the table and its context; drivers must not mutate either.
    struct DeviceResources final {
        void* Context{};
        bool (*Query)(void*, unsigned int, ResourceInformation*) noexcept{};
        bool (*Acquire)(void*, unsigned int) noexcept{};
        bool (*Read)(void*, unsigned long long, unsigned int, unsigned int*) noexcept{};
        bool (*Write)(void*, unsigned long long, unsigned int, unsigned int) noexcept{};
        bool (*Release)(void*) noexcept{};
        bool (*AllocateDMA)(void*, unsigned int, unsigned long long, DmaBuffer*) noexcept{};
        bool (*SetBusMaster)(void*, bool) noexcept{};
        bool (*ReleaseDMA)(void*) noexcept {};
        unsigned long long (*Milliseconds)(void*) noexcept {};
    };

    using DriverLog = bool(*)(const char*) noexcept;
    using DriverProbe = unsigned long long (*)() noexcept;
    using DriverAddDevice = DriverStatus (*)(const PciDeviceInformation*, const DeviceResources*, unsigned long long*) noexcept;
    // Success publishes a context. Rejection leaves no driver-private instance
    // and returns zero context. RemoveDevice quiesces/releases a successful
    // instance before the kernel withdraws the lease on binding rollback.
    using DriverRemoveDevice = bool (*)(const PciDeviceInformation*, unsigned long long) noexcept;
    using DriverDmaIdle = bool (*)(const DeviceResources*) noexcept;
    using DriverProbeDevice = bool (*)(const PciDeviceInformation*, unsigned long long) noexcept;
    using DriverDescribeDevice = bool (*)(const PciDeviceInformation*, unsigned long long, DeviceInterfaceSet*) noexcept;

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
        DriverDescribeDevice DescribeDevice{};
        DriverRemoveDevice RemoveDevice{};
        DriverDmaIdle DmaIdle{};
    };

    using DriverEntry =  DriverStatus (*)(const DriverContext*, DriverInterface*) noexcept;

    static_assert(sizeof(DriverDescriptor) == 112);
    static_assert(sizeof(PciDeviceInformation) == 48);
    static_assert(sizeof(ResourceInformation) == 24);
    static_assert(sizeof(DmaBuffer) == 24);
    static_assert(sizeof(DeviceResources) == 80);
    static_assert(sizeof(DriverContext) == 16);
    static_assert(sizeof(DriverInterface) == 56);
}
