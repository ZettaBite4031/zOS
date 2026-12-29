#pragma once

#include <Boot/UEFI/TextWriter.hpp>

namespace Zos::Boot {
    struct AcpiRsdp final {
        UEFI::Uint8 Signature[8];

        UEFI::Uint8 Checksum;
        UEFI::Uint8 OemId[6];
        UEFI::Uint8 Revision;

        UEFI::Uint32 RsdtAddress;

        UEFI::Uint32 Length;
        UEFI::Uint64 XsdtAddress;

        UEFI::Uint8 ExtendedChecksum;
        UEFI::Uint8 Reserved[3];
    } __attribute__((packed));

    static_assert(sizeof(AcpiRsdp) == 36);
    static_assert(__builtin_offsetof(AcpiRsdp, Revision) == 15);
    static_assert(__builtin_offsetof(AcpiRsdp, RsdtAddress) == 16);
    static_assert(__builtin_offsetof(AcpiRsdp, Length) == 20);
    static_assert(__builtin_offsetof(AcpiRsdp, XsdtAddress) == 24);

    inline bool GuidEquals(const UEFI::Guid& left, const UEFI::Guid& right) noexcept {
        if (left.Data1 != right.Data1 || left.Data2 != right.Data2 || left.Data3 != right.Data3) return false;
        for (UEFI::UintN i = 0; i < 8; i++) if (left.Data4[i] != right.Data4[i]) return false;
        return true;
    }

    inline bool ChecksumIsZero(const void* address, UEFI::UintN size) noexcept {
        if (address == nullptr || size == 0) return false;
        const auto* bytes = static_cast<const UEFI::Uint8*>(address);
        UEFI::Uint8 checksum = 0;
        for (UEFI::UintN i = 0; i < size; i++)
            checksum = static_cast<UEFI::Uint8>(checksum + bytes[i]);
        return checksum == 0;
    }

    inline bool ValidateAcpiRsdp(const void* address, bool require_extended) noexcept {
        if (address == nullptr) return false;
        static constexpr UEFI::Uint8 ExpectedSignature[8]{ 'R', 'S', 'D', ' ', 'P', 'T', 'R', ' ', };
        const auto* rsdp = static_cast<const AcpiRsdp*>(address);
        for (UEFI::UintN i = 0; i < sizeof(ExpectedSignature); i++)
            if (rsdp->Signature[i] != ExpectedSignature[i]) return false;

        /*
         * ACPI 1.0 checksum always covers the first
         * 20 bytes
         */
        if (!ChecksumIsZero(rsdp, 20)) return false;
        if (rsdp->Revision < 2) return !require_extended && rsdp->RsdtAddress != 0;

        /*
         * ACPI 2.0+ currently defines a 36-byte RSDP,
         * but Length allows backward-compatible future
         * extensions.
         *
         * Bound the firmware-provided length to one page
         * before trusting it as a memory-read extent.
         */
        if (rsdp->Length < sizeof(AcpiRsdp) || rsdp->Length > 4096) return false;
        if (!ChecksumIsZero(rsdp, rsdp->Length)) return false;
        return rsdp->XsdtAddress != 0 || rsdp->RsdtAddress != 0;
    }

    inline UEFI::Status ResolvePlatformTables(UEFI::SystemTable* system, TextWriter& output, UEFI::UintN& rsdp_address) noexcept {
        rsdp_address = 0;
        if (system == nullptr) return UEFI::InvalidParameter;
        if (system->ConfigurationTableCount != 0 && system->ConfigurationTables == nullptr)
            return output.ReportFailure("validate UEFI configuration tables", UEFI::LoadError);

        const void* acpi20 = nullptr;
        const void* acpi10 = nullptr;
        for (UEFI::UintN i = 0; i < system->ConfigurationTableCount; i++) {
            const UEFI::ConfigurationTable& table = system->ConfigurationTables[i];
            if (GuidEquals(table.VendorGuid, UEFI::Acpi20TableGuid)) {
                acpi20 = table.VendorTable;
                continue;
            }
            if (GuidEquals(table.VendorGuid, UEFI::Acpi10TableGuid)) {
                acpi10 = table.VendorTable;
            }
        }

        /*
         * ACPI explicit requires the modern configuration
         * table to be preferred, with ACPI 1.0 used only as
         * a fallback.
         */
        if (acpi20 != nullptr) {
            if (!ValidateAcpiRsdp(acpi20, true))
                return output.ReportFailure("validate ACPI 2.0+ RSDP", UEFI::LoadError);
            rsdp_address = reinterpret_cast<UEFI::UintN>(acpi20);
        } else if (acpi10 != nullptr)  {
            if (!ValidateAcpiRsdp(acpi10, false))
                return output.ReportFailure("validate ACPI 1.0 RSDP", UEFI::LoadError);
            rsdp_address = reinterpret_cast<UEFI::UintN>(acpi10);
        } else return output.ReportFailure("locate ACPI RSDP", UEFI::NotFound);

        output.Write("[zOS/Boot] ACPI RSDP: ");
        output.WriteHex(rsdp_address);
        output.WriteLine("");

        return UEFI::Success;
    }

}
