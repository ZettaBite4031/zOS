#pragma once

#include <Boot/Protocol.hpp>
#include <Kernel/Memory/Memory.hpp>

namespace Zos::Kernel::Boot {
    struct Context final {
        Memory::PhysicalSpan KernelImage{};
        Memory::PhysicalSpan BootstrapStack{};
        Memory::PhysicalSpan EnvironmentStorage{};
        Memory::PhysicalSpan MemoryMapStorage{};
        Memory::PhysicalSpan BootModuleStorage{};
        Memory::Uint64 BootModulePackageSize{};
        Memory::PhysicalAddress AcpiRsdp{};
        bool Initialized{};
    };

    /*
     * Validates and internalizes the firmware handoff, then prints the boot
     * summary. After this returns, permanent kernel code should consume Context
     * rather than retaining semantic dependence on BootEnvironment.
     */
    void Initialize(Context& context, const ::Zos::Boot::BootEnvironment& environment) noexcept;
}
