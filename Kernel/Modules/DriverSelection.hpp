#pragma once

#include <ABI/Drivers.hpp>

namespace Zos::Kernel::Modules {
    inline constexpr unsigned int MaximumDrivers{ 8 };
    inline constexpr unsigned int NoDriver{ MaximumDrivers };
    inline constexpr unsigned int AmbiguousDriver{ MaximumDrivers + 1 };

    [[nodiscard]] constexpr bool EqualDriverName(const char* left, const char* right) noexcept {
        for (unsigned int i = 0; i < 32; i++) {
            if (left[i] != right[i]) return false;
            if (left[i] == 0) return true;
        }
        return false;
    }

    [[nodiscard]] constexpr unsigned int SelectDriver(const ABI::DriverDescriptor* const* descriptors, unsigned int count, const ABI::PciDeviceInformation& device) noexcept {
        unsigned int best{ NoDriver }, priority{};
        for (unsigned int i = 0; i < count; i++) {
            const auto& descriptor = *descriptors[i];
            unsigned int match{};
            if (descriptor.Match == ABI::DriverMatch::PciId && descriptor.VendorId == device.VendorId &&
                descriptor.DeviceId == device.DeviceId) match = 2;
            if (descriptor.Match == ABI::DriverMatch::PciClass && descriptor.Class == device.Class &&
                descriptor.Subclass == device.Subclass && descriptor.ProgrammingInterface == device.ProgrammingInterface) match = 1;
            if (match == 0 || match < priority) continue;
            best = match == priority ? AmbiguousDriver : i;
            priority = match;
        }
        return best;
    }

    // This ABI admits one explicit dependency per image. Transitive chains are supported.
    struct DriverPlan final {
        unsigned int Order[MaximumDrivers]{};
        unsigned int Count{};
    };

    [[nodiscard]] constexpr bool PlanDrivers(const ABI::DriverDescriptor* const* descriptors, unsigned int count, const bool* selected, DriverPlan& plan) noexcept {
        if (count > MaximumDrivers) return false;
        unsigned int dependencies[MaximumDrivers]{};
        for (unsigned int i = 0; i < count; i++) {
            dependencies[i] = NoDriver;
            for (unsigned int j = 0; j < i; j++) 
                if (EqualDriverName(descriptors[i]->Name, descriptors[j]->Name)) return false;
            if (descriptors[i]->Dependency[0] == 0) continue;
            for (unsigned int j = 0; j < count; j++) 
                if (EqualDriverName(descriptors[i]->Dependency, descriptors[j]->Name)) dependencies[i] = j;
            if (dependencies[i] == NoDriver) return false;
        }

        bool needed[MaximumDrivers]{};
        for (unsigned int i = 0; i < count; i++ ){
            unsigned int next = i, depth{};
            while (next != NoDriver) {
                if (depth++ == count) return false;
                if (selected[i]) needed[next] = true;
                next = dependencies[next];
            }
        }

        plan = {};
        bool emitted[MaximumDrivers]{};
        for (unsigned int pass = 0; pass < count; pass++) {
            for (unsigned int i = 0; i < count; i++) {
                if (!needed[i] || emitted[i] || (dependencies[i] != NoDriver && !emitted[dependencies[i]])) continue;
                plan.Order[plan.Count++] = i;
                emitted[i] = true;
            }
        }

        for (unsigned int i = 0; i < count; i++)
            if (needed[i] && !emitted[i]) return false;

        return true;
    }
}
