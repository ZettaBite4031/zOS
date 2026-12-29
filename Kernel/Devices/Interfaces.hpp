#pragma once

#include <ABI/Devices.hpp>

namespace Zos::Kernel::Devices {
    enum class InterfaceError : unsigned int {
        Success,
        DeviceNotFound,
        NotBound,
        NotSupported,
        IncompatibleVersion,
        OperationFailed,
    };

    template<typename Executable>
    [[nodiscard]] bool ValidateInterfaces(const ABI::DeviceInterfaceSet& interfaces, Executable executable) noexcept {
        if (interfaces.Reserved != 0 || interfaces.Count > ABI::MaximumDeviceInterfaces) return false;
        for (unsigned int i = 0; i < interfaces.Count; i++) {
            const auto& entry = interfaces.Entries[i];
            if (entry.Header.Type != ABI::DeviceInterfaceType::Diagnostic ||
                entry.Header.Version != ABI::DiagnosticInterfaceVersion || entry.Header.Size != sizeof(entry) ||
                entry.Diagnostic.Query == nullptr || !executable(entry.Diagnostic.Query)) return false;

            for (unsigned int j = 0; j < i; j++)
                if (interfaces.Entries[j].Header.Type == entry.Header.Type) return false;
        }

        return true;
    }

    [[nodiscard]] inline InterfaceError FindInterface(const ABI::DeviceInterfaceSet& interfaces, ABI::DeviceInterfaceType type, unsigned int version, const ABI::DeviceInterface*& result) noexcept {
        result = nullptr;
        if (interfaces.Count > ABI::MaximumDeviceInterfaces) return InterfaceError::NotSupported;

        for (unsigned int i = 0; i < interfaces.Count; i++) {
            const auto& entry = interfaces.Entries[i];
            if (entry.Header.Type != type) continue;
            if (entry.Header.Version != version) return InterfaceError::IncompatibleVersion;
            result = &entry;
            return InterfaceError::Success;
        }
        return InterfaceError::NotSupported;
    }

    [[nodiscard]] inline InterfaceError QueryDiagnostic(const ABI::DeviceInterface& interface, unsigned long long id, unsigned long long context, ABI::DiagnosticInformation& result) noexcept {
        result = {};
        ABI::DiagnosticInformation information;
        if (interface.Header.Type != ABI::DeviceInterfaceType::Diagnostic ||
            interface.Header.Version != ABI::DiagnosticInterfaceVersion || interface.Header.Size != sizeof(interface) ||
            interface.Diagnostic.Query == nullptr || id == 0 ||
            !interface.Diagnostic.Query(context, &information) || information.ObjectId != id || information.Reserved != 0 ||
            (information.Flags & ~(ABI::DiagnosticRegistersVerified | ABI::DiagnosticDmaVerified)) != 0)
            return InterfaceError::OperationFailed;

        result = information;
        return InterfaceError::Success;
    }
}
