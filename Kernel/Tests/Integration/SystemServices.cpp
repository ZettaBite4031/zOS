#include <User/Services/SystemService/Contract.hpp>

#include <Kernel/Tests/Integration/SystemServices.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>
#include <Kernel/Services/ServiceManager.hpp>

#include <User/Tests/ServiceClient/Contract.hpp>

namespace Zos::Kernel::Tests::Integration::SystemServices {
    namespace {
        using namespace Memory;
        namespace Contract = ::Zos::User::ServiceClient;

        inline constexpr Processes::ProcessId ClientPid{ 19 };
        inline constexpr Scheduling::ThreadId ClientTid{ 20 };

        inline constexpr ABI::ServiceId FailureProbeServiceId{ 2 };
        inline constexpr Processes::ProcessId FailureProbePid{ 0x1001 };
        inline constexpr Scheduling::ThreadId FailureProbeTid{ 0x1001 };

        inline constexpr Uint64 KernelStackPages{ 8 };
        inline constexpr Uint64 TimeoutNanoseconds{ 2'000'000'000ULL };

        struct Fixture final {
            Processes::UserProcessInstance Client{};
        };

        constinit Fixture g_Fixture{};

        [[nodiscard]] volatile Contract::State* ClientState() noexcept {
            const auto* space = g_Fixture.Client.ProcessObject().AddressSpace();
            if (space == nullptr || !g_Fixture.Client.Image().IsLoaded())
                Diagnostics::Fatal("Service", "service client is not prepared");

            const auto translation = space->Translate(VirtualAddress(Contract::StateAddress));
            if (!translation.Mapped ||
                !HasAccess(translation.Options.Access, PageAccess::Read | PageAccess::Write | PageAccess::User) ||
                HasAccess(translation.Options.Access, PageAccess::Execute))
                Diagnostics::Fatal("Service", "service client state mapping is invalid");

            const VirtualAddress direct = Layout::DirectMapAddress(translation.Physical);
            if (direct.IsNull())
                Diagnostics::Fatal("Service", "service client state has no direct-map alias");

            return reinterpret_cast<volatile Contract::State*>(direct.Value());
        }

        void PrepareClient(KernelRuntime& runtime) noexcept {
            const Executables::UserExecutableLoadOptions options{
                .StackBase = VirtualAddress(Contract::StackBaseAddress),
                .StackPageCount = Contract::StackPageCount,
            };

            const auto error = g_Fixture.Client.Prepare(ClientPid, ClientTid, Executables::ServiceClientImage(), options, KernelStackPages,
                    runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("Service", Processes::UserProcessInstance::Describe(error));
        }

        void StartClient(KernelRuntime& runtime) noexcept {
            const auto error = g_Fixture.Client.Start(runtime.Scheduling.BootstrapScheduler);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("Service", Processes::UserProcessInstance::Describe(error));
        }

        void WaitForClientTermination(KernelRuntime& runtime) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            while (g_Fixture.Client.ProcessObject().State() != Processes::ProcessState::Terminated) {
                const Services::ServiceManagerError poll_error = runtime.Services.Manager.Poll();
                if (poll_error != Services::ServiceManagerError::Success)
                    Diagnostics::Fatal("Service", Services::ServiceManager::Describe(poll_error));

                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("Service", "service client termination timed out");

                __asm__ volatile("pause");
            }
        }

        void WaitForServiceIdle(KernelRuntime& runtime, const Services::ServiceRecord& service) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            while (service.MainThread().State() != Scheduling::ThreadState::Blocked ||
                   service.RequestPort().ReceiverCount() != 1 || service.RequestPort().MessageCount() != 0) {
                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("Service", "system service did not return to its request wait");
                __asm__ volatile("pause");
            }
        }

        void VerifyClient(volatile Contract::State& state, const Services::ServiceRecord& service) noexcept {
            const auto& exit = g_Fixture.Client.ProcessObject().ExitRecord();
            if (state.ProcessId != ClientPid ||
                state.ReplySenderProcessId != service.ProcessObject().Id() ||
                state.Result != (Contract::ProbeValue ^ ::Zos::User::SystemService::TransformMask) ||
                state.EchoedTag != Contract::ProbeTag || state.Completed != 1 ||
                state.Marker != Contract::CompletionMarker || !exit.Valid ||
                exit.Status != static_cast<Uint32>(Contract::TestExitStatus) ||
                g_Fixture.Client.ProcessObject().FaultRecord().Valid ||
                g_Fixture.Client.MainThread().State() != Scheduling::ThreadState::Terminated ||
                g_Fixture.Client.ProcessObject().Handles().ActiveCount() != 0 ||
                !g_Fixture.Client.ProcessObject().Handles().Validate())
                Diagnostics::Fatal("Service", "service client result is invalid");
        }

        void StartFailureProbe(KernelRuntime& runtime) noexcept {
            const Services::ServiceDefinition definition{
                .Id = FailureProbeServiceId,
                .Name = "FailureProbe",
                .Executable = Executables::SystemServiceImage(),
                .ProcessId = FailureProbePid,
                .ThreadId = FailureProbeTid,
                .Startup = Services::ServiceStartupPolicy::Manual,
                .StartupData = ::Zos::User::SystemService::FailureProbe,
            };

            const Services::ServiceManagerError register_error = runtime.Services.Manager.Register(runtime.Processes.KernelProcess, definition);
            if (register_error != Services::ServiceManagerError::Success)
                Diagnostics::Fatal("Service", Services::ServiceManager::Describe(register_error));

            const Services::ServiceManagerError start_error = runtime.Services.Manager.Start(runtime.Processes.KernelProcess, FailureProbeServiceId, runtime.Memory.Physical, runtime.Memory.Heap,
                    runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, runtime.Scheduling.BootstrapScheduler);
            if (start_error != Services::ServiceManagerError::Success)
                Diagnostics::Fatal("Service", Services::ServiceManager::Describe(start_error));
        }

        void WaitForFailureProbe(KernelRuntime& runtime) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            for (;;) {
                const Services::ServiceManagerError poll_error = runtime.Services.Manager.Poll();
                if (poll_error != Services::ServiceManagerError::Success)
                    Diagnostics::Fatal("Service", Services::ServiceManager::Describe(poll_error));

                const Services::ServiceRecord* probe = runtime.Services.Manager.Find(FailureProbeServiceId);
                if (probe == nullptr)
                    Diagnostics::Fatal("Service", "failure probe disappeared from service manager");

                if (probe->State() == Services::ServiceState::Failed)
                    return;

                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("Service", "failure probe supervision timed out");

                __asm__ volatile("pause");
            }
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        Services::ServiceRecord* system_service = runtime.Services.Manager.Find(Services::SystemServiceId);
        if (system_service == nullptr || system_service->State() != Services::ServiceState::Running ||
            !system_service->ReadyObserved())
            Diagnostics::Fatal("Service", "automatic system service is not running");

        PrepareClient(runtime);

        Objects::Handle request_handle{};
        Objects::Handle reply_handle{};

        const Services::ServiceManagerError grant_error = runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, Services::SystemServiceId, g_Fixture.Client.ProcessObject(), request_handle, reply_handle);
        if (grant_error != Services::ServiceManagerError::Success)
            Diagnostics::Fatal("Service", Services::ServiceManager::Describe(grant_error));

        volatile Contract::State* client = ClientState();
        client->RequestPortHandle = request_handle.Value();
        client->ReplyPortHandle = reply_handle.Value();
        client->ExpectedServiceId = system_service->Id();
        client->ExpectedServiceProcessId = system_service->ProcessObject().Id();

        StartClient(runtime);
        WaitForClientTermination(runtime);
        WaitForServiceIdle(runtime, *system_service);
        VerifyClient(*client, *system_service);

        if (system_service->State() != Services::ServiceState::Running ||
            system_service->ProcessObject().State() != Processes::ProcessState::Active)
            Diagnostics::Fatal("Service", "system service did not survive client request");

        Diagnostics::Write("[zOS/User] User-mode service request verified.\n");

        StartFailureProbe(runtime);
        WaitForFailureProbe(runtime);

        const Services::ServiceRecord* probe = runtime.Services.Manager.Find(FailureProbeServiceId);
        if (probe == nullptr || probe->State() != Services::ServiceState::Failed ||
            !probe->ReadyObserved() || !probe->Failure().Valid ||
            probe->Failure().Kind != Services::ServiceFailureKind::Faulted ||
            probe->Failure().FaultKind != UserFaultKind::PageFault ||
            !probe->Failure().FaultAddressValid || !probe->Failure().FaultAddress.IsNull() ||
            probe->ProcessObject().State() != Processes::ProcessState::Terminated ||
            probe->ProcessObject().Handles().ActiveCount() != 0)
            Diagnostics::Fatal("Service", "failure probe was not supervised correctly");

        system_service = runtime.Services.Manager.Find(Services::SystemServiceId);
        if (system_service == nullptr ||
            system_service->State() != Services::ServiceState::Running ||
            system_service->ProcessObject().State() != Processes::ProcessState::Active ||
            runtime.Services.Manager.PendingSupervisorMessages() != 0 ||
            !runtime.Services.Manager.Validate())
            Diagnostics::Fatal("Service", "healthy service did not survive peer failure");

        if (!g_Fixture.Client.Reclaim())
            Diagnostics::Fatal("Process", "integration process reclamation failed");
        runtime.Services.Manager.ReclaimFailed();
        if (probe->ProcessObject().AddressSpace() != nullptr || !probe->Failure().Valid ||
            probe->State() != Services::ServiceState::Failed || !runtime.Services.Manager.Validate())
            Diagnostics::Fatal("Service", "failed service teardown lost its supervision record");
        Diagnostics::Write("[zOS/Service] Unexpected service failure detected.\n");
        Diagnostics::Write("[zOS/Service] Failure isolation and supervision verified.\n");
        Diagnostics::Write("[zOS/Service] Native system service model verified.\n");
    }
}
