#include <Kernel/Services/Initialization.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Services {
    namespace {
        inline constexpr Processes::ProcessId SystemServiceProcessId{ 0x1000 };
        inline constexpr Scheduling::ThreadId SystemServiceThreadId{ 0x1000 };
        inline constexpr Memory::Uint64 StartupTimeoutNanoseconds{ 2'000'000'000ULL };

        void WaitForSystemService(KernelRuntime& runtime) noexcept {
            const Memory::Uint64 start = runtime.Time.Clock.Nanoseconds();
            for (;;) {
                const ServiceManagerError poll_error = runtime.Services.Manager.Poll();
                if (poll_error != ServiceManagerError::Success)
                    Diagnostics::Fatal("Service", ServiceManager::Describe(poll_error));

                const ServiceRecord* record = runtime.Services.Manager.Find(SystemServiceId);
                if (record == nullptr)
                    Diagnostics::Fatal("Service", "automatic system service disappeared during startup");

                if (record->State() == ServiceState::Running &&
                    record->MainThread().State() == Scheduling::ThreadState::Blocked &&
                    record->RequestPort().ReceiverCount() == 1 && record->RequestPort().MessageCount() == 0)
                    return;

                if (record->State() == ServiceState::Failed)
                    Diagnostics::Fatal("Service", "automatic system service failed during startup");

                if (runtime.Time.Clock.Nanoseconds() - start > StartupTimeoutNanoseconds)
                    Diagnostics::Fatal("Service", "automatic system service readiness timed out");

                __asm__ volatile("pause");
            }
        }
    }

    void Initialize(KernelRuntime& runtime) noexcept {
        const ServiceManagerError initialize_error = runtime.Services.Manager.Initialize();
        if (initialize_error != ServiceManagerError::Success)
            Diagnostics::Fatal("Service", ServiceManager::Describe(initialize_error));

        Diagnostics::Write("[zOS/Service] System service manager initialized.\n");
        const ServiceDefinition system_service{
            .Id = SystemServiceId,
            .Name = "SystemService",
            .Executable = Executables::SystemServiceImage(),
            .ProcessId = SystemServiceProcessId,
            .ThreadId = SystemServiceThreadId,
            .Startup = ServiceStartupPolicy::Automatic,
            .BootstrapFlags = 0,
            // This deliberately public probe accepts applications, one per instance.
            .ClientPolicy = Security::SecurityDescriptor::ForKind(Security::PrincipalKind::Application, ServiceConnect),
        };

        const ServiceManagerError register_error = runtime.Services.Manager.Register(runtime.Processes.KernelProcess, system_service);
        if (register_error != ServiceManagerError::Success)
            Diagnostics::Fatal("Service", ServiceManager::Describe(register_error));

        const ServiceManagerError start_error = runtime.Services.Manager.StartAutomatic(runtime.Processes.KernelProcess, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, runtime.Scheduling.BootstrapScheduler);
        if (start_error != ServiceManagerError::Success)
            Diagnostics::Fatal("Service", ServiceManager::Describe(start_error));

        Diagnostics::Write("[zOS/Service] Automatic service launched.\n");

        WaitForSystemService(runtime);

        const ServiceRecord* record = runtime.Services.Manager.Find(SystemServiceId);
        if (record == nullptr || record->State() != ServiceState::Running ||
            !record->ReadyObserved() || !runtime.Services.Manager.Validate())
            Diagnostics::Fatal("Service", "automatic service readiness state is invalid");

        Diagnostics::Write("[zOS/Service] Service readiness handshake verified.\n");
        Diagnostics::Write("[zOS/Service] Service entered running state.\n");
    }
}
