#pragma once

#include <Kernel/Devices/Device.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Platform/ACPI/ACPI.hpp>

namespace Zos::Kernel::Platform::PCI {
    void Enumerate(const ACPI::TableDirectory& tables, Memory::State& memory, Devices::DeviceManager& devices) noexcept;
}
