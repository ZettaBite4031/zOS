#include <Kernel/Tests/Integration/BootSuite.hpp>

#include <Kernel/Synchronization/SynchronizationSelfTest.hpp>
#include <Kernel/Tests/Integration/FirstCity.hpp>
#include <Kernel/Tests/Integration/NativeUserspace.hpp>
#include <Kernel/Tests/Integration/ObjectHandles.hpp>
#include <Kernel/Tests/Integration/WaitableObjects.hpp>
#include <Kernel/Tests/Integration/SharedSections.hpp>
#include <Kernel/Tests/Integration/NativeIPC.hpp>
#include <Kernel/Tests/Integration/SystemServices.hpp>
#include <Kernel/Tests/Integration/ProcessSecurity.hpp>
#include <Kernel/Tests/Integration/MemorySerialization.hpp>
#include <Kernel/Tests/Integration/NativeModules.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>

#include <Kernel/IPC/IpcSelfTest.hpp>

namespace Zos::Kernel::Tests::Integration {
    void RunBootSuite(KernelRuntime& runtime) noexcept {
        NativeUserspace::Run(runtime);

        FirstCity::Run(runtime);

        ObjectHandles::Run(runtime);

        Synchronization::SelfTest::VerifyFoundation(runtime);

        WaitableObjects::Run(runtime);

        SharedSections::Run(runtime);
        MemorySerialization::Run(runtime);

        IPC::SelfTest::VerifyFoundation(runtime);
        NativeIPC::Run(runtime);

        SystemServices::Run(runtime);

        ProcessSecurity::Run(runtime);

        NativeModules::Run(runtime);
        Diagnostics::Write("[zOS/Step27] Native module loader verified.\n");
    }
}
