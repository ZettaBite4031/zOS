#pragma once

namespace Zos::ABI {
    enum class DeviceInterfaceType : unsigned int {
        Invalid,
        Diagnostic,
        BlockDevice,
        NetworkAdapter,
        GraphicsAdapter,
    };

    struct DeviceInterfaceHeader final {
        DeviceInterfaceType Type{};
        unsigned int Version{};
        unsigned int Size{};
    };

    inline constexpr unsigned int DiagnosticInterfaceVersion{ 1 };
    inline constexpr unsigned int DiagnosticRegistersVerified{ 1u << 0 };
    inline constexpr unsigned int DiagnosticDmaVerified{ 1u << 1 };

    struct DiagnosticInformation final {
        unsigned long long ObjectId{};
        unsigned int Flags{};
        unsigned int Reserved{};
    };

    using DeviceDiagnosticQuery = bool(*)(unsigned long long, DiagnosticInformation*) noexcept;

    struct DiagnosticOperationsV1 final {
        DeviceDiagnosticQuery Query{};
    };

    // Only Diagnostic v1 has an operation contract in this ABI.
    // The tagged envelope is validated before the typed payload is dispatched.
    struct DeviceInterface final {
        DeviceInterfaceHeader Header{};
        DiagnosticOperationsV1 Diagnostic{};
    };

    inline constexpr unsigned int MaximumDeviceInterfaces{ 4 };

    struct DeviceInterfaceSet final {
        unsigned int Count{};
        unsigned int Reserved{};
        DeviceInterface Entries[MaximumDeviceInterfaces]{};
    };

    static_assert(sizeof(DeviceInterfaceHeader) == 12);
    static_assert(sizeof(DiagnosticInformation) == 16);
    static_assert(sizeof(DeviceInterface) == 24);
    static_assert(sizeof(DeviceInterfaceSet) == 104);
}
