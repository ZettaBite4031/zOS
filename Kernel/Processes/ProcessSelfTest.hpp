#pragma once

#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/Process.hpp>

namespace Zos::Kernel::Processes::SelfTest {
    void VerifyLifecycle(Memory::State& memory) noexcept;
    void VerifyKernelProcess(Process& process, Architecture::AMD64::PageMap& kernel_page_map) noexcept;

    /*
     * Verifies isolated address-space ownership on an already-created process.
     * The caller owns the process and therefore controls its lifetime.
     */
    void VerifyIsolatedAddressSpace(Process& process, Memory::State& memory) noexcept;
}
