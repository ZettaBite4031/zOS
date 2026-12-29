#include <Kernel/Initialization/Bootstrap.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

#include <Kernel/Architecture/AMD64/ArchitectureInitialization.hpp>
#include <Kernel/Boot/BootContext.hpp>
#include <Kernel/Boot/BootModules.hpp>
#include <Kernel/Memory/MemoryInitialization.hpp>
#include <Kernel/Platform/PlatformInitialization.hpp>
#include <Kernel/Processes/ProcessInitialization.hpp>
#include <Kernel/Processes/ProcessSelfTest.hpp>
#include <Kernel/Runtime/Entry.hpp>
#include <Kernel/Scheduling/SchedulerInitialization.hpp>
#include <Kernel/Tests/Integration/BootSuite.hpp>
#include <Kernel/Userspace/Userspace.hpp>
#include <Kernel/Services/Services.hpp>

namespace Zos::Kernel::Initialization {
    namespace {
        [[noreturn]] void ContinueBootstrap(void* context) noexcept {
            auto& runtime = *static_cast<KernelRuntime*>(context);

            // The loader stack is retired; establish permanent memory before consumers.
            Memory::InitializePermanent(runtime.Memory, runtime.Boot);
            Platform::Initialize(runtime.Platform, runtime.Time, runtime.Boot, runtime.Architecture, runtime.Memory);
            Platform::InitializeDevices(runtime.Platform, runtime.Time, runtime.Memory, runtime.Devices);

            // Drivers are admitted only after PCI discovery and IOMMU policy.
            Boot::InitializeModules(runtime.Boot, runtime.Memory, runtime.Drivers, runtime.Devices, runtime.Time.Clock, runtime.Platform.Iommu);
            Processes::Initialize(runtime.Processes, runtime.Memory);
            Scheduling::Initialize(runtime);
            Userspace::Initialize(runtime.Userspace, runtime.Architecture);
            Processes::SelfTest::VerifyLifecycle(runtime.Memory);
            Services::Initialize(runtime.Services, runtime.Processes, runtime.Memory, runtime.Scheduling, runtime.Time);

#if ZOS_INTEGRATION_TESTS
            Tests::Integration::RunBootSuite(runtime);
#else
            Diagnostics::Write("[zOS/Tests] Core profile: integration suite omitted.\n");
#endif
            Runtime::Enter(runtime.PermanentRuntime, runtime.Services.Manager, runtime.Processes.KernelProcess,
                runtime.Memory, runtime.Scheduling, runtime.Time.Timer);
        }
    }

    [[noreturn]] void Bootstrap(const ::Zos::Boot::BootEnvironment& environment, KernelRuntime& runtime) noexcept {
        Boot::Initialize(runtime.Boot, environment);
        Memory::InitializeBootstrap(runtime.Memory, environment);
        Architecture::AMD64::Initialize(runtime.Architecture, runtime.Memory);

        Memory::PreparePermanentRuntime(runtime.Memory, runtime.Architecture.Interrupts);
        Memory::SwitchToPermanentStack(runtime.Memory, &ContinueBootstrap, &runtime);
    }
}
