#pragma once

namespace Zos::Kernel::Memory { struct State; }

namespace Zos::Kernel::Processes {
    struct State;

    /*
     * Establishes process-global kernel state. Isolated user processes are
     * created by the userspace/integration paths that actually own them.
     */
    void Initialize(State& processes, Memory::State& memory) noexcept;
}
