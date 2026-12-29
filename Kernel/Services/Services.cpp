#include <Kernel/Services/Services.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Memory/MemoryState.hpp>
#include <Kernel/Processes/ProcessState.hpp>
#include <Kernel/Scheduling/SchedulerState.hpp>
#include <Kernel/Time/TimeState.hpp>
#include <Kernel/Services/ServiceManager.hpp>

namespace Zos::Kernel::Services {
    namespace {
        inline constexpr Processes::ProcessId SystemServiceProcessId{ 0x1000 };
        inline constexpr Scheduling::ThreadId SystemServiceThreadId{ 0x1000 };
        inline constexpr Uint64 StartupTimeoutNanoseconds{ 2'000'000'000ULL };

        void WaitForSystemService(ServiceManager& manager, const Time::MonotonicClock& clock, Scheduling::Scheduler& scheduler) noexcept {
            const Uint64 start = clock.Nanoseconds();
            for (;;) {
                const ServiceManagerError poll_error = manager.Poll(scheduler);
                if (poll_error != ServiceManagerError::Success)
                    Diagnostics::Fatal("Service", ServiceManager::Describe(poll_error));

                const ServiceRecord* record = manager.Find(SystemServiceId);
                if (record == nullptr)
                    Diagnostics::Fatal("Service", "automatic system service disappeared during startup");

                if (record->State() == ServiceState::Running &&
                    record->MainThread().State() == Scheduling::ThreadState::Blocked &&
                    record->RequestPort().ReceiverCount() == 1 && record->RequestPort().MessageCount() == 0)
                    return;

                if (record->State() == ServiceState::Failed)
                    Diagnostics::Fatal("Service", "automatic system service failed during startup");

                if (clock.Nanoseconds() - start > StartupTimeoutNanoseconds)
                    Diagnostics::Fatal("Service", "automatic system service readiness timed out");

                __asm__ volatile("pause");
            }
        }
    }

    void Initialize(State& services, Processes::State& processes, Memory::State& memory, Scheduling::State& scheduling, const Time::State& time) noexcept {
        auto& manager = services.Manager;
        const ServiceManagerError initialize_error = manager.Initialize();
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
            .StartupData = 0,
            // This deliberately public probe accepts applications, one per instance.
            .ClientPolicy = Security::SecurityDescriptor::ForKind(Security::PrincipalKind::Application, ServiceConnect),
        };

        const ServiceManagerError register_error = manager.Register(processes.KernelProcess, system_service);
        if (register_error != ServiceManagerError::Success)
            Diagnostics::Fatal("Service", ServiceManager::Describe(register_error));

        const ServiceManagerError start_error = manager.StartAutomatic(processes.KernelProcess, memory.Physical, memory.Heap, memory.KernelAddresses, memory.KernelPageMap, scheduling.BootstrapScheduler);
        if (start_error != ServiceManagerError::Success)
            Diagnostics::Fatal("Service", ServiceManager::Describe(start_error));

        Diagnostics::Write("[zOS/Service] Automatic service launched.\n");

        WaitForSystemService(manager, time.Clock, scheduling.BootstrapScheduler);

        const ServiceRecord* record = manager.Find(SystemServiceId);
        if (record == nullptr || record->State() != ServiceState::Running ||
            !record->ReadyObserved() || !manager.Validate())
            Diagnostics::Fatal("Service", "automatic service readiness state is invalid");

        Diagnostics::Write("[zOS/Service] Service readiness handshake verified.\n");
        Diagnostics::Write("[zOS/Service] Service entered running state.\n");
    }
}
