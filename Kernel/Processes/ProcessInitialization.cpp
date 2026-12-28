#include <Kernel/Processes/ProcessInitialization.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/ProcessState.hpp>
#include <Kernel/Processes/ProcessSelfTest.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Objects/ObjectSelfTest.hpp>

namespace Zos::Kernel::Processes {
    namespace {
        inline constexpr ProcessId KernelProcessId{ 0 };
    }

    void Initialize(State& processes, Memory::State& memory) noexcept {
        /*
         * Construct the kernel security subject first, then verify generic
         * identity/reference/handle invariants through checked object opens.
         */
        const auto error = processes.KernelProcess.InitializeKernel(KernelProcessId, memory.KernelPageMap);
        if (error != ProcessInitializationError::Success)
            Diagnostics::Fatal("Process", Process::Describe(error));

        Objects::SelfTest::VerifyFoundation(processes.KernelProcess);

        SelfTest::VerifyKernelProcess(processes.KernelProcess, memory.KernelPageMap);
    }
}
