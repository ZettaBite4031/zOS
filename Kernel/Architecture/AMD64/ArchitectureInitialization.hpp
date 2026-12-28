#pragma once

namespace Zos::Kernel::Memory { struct State; }

namespace Zos::Kernel::Architecture::AMD64 {
    struct State;

    /*
     * Establishes CPU capability state plus kernel-owned descriptor and
     * exception/interrupt entry infrastructure.
     */
    void Initialize(State& architecture, Memory::State& memory) noexcept;
}
