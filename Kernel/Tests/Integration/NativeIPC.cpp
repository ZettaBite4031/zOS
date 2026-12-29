#include <Kernel/Tests/Integration/NativeIPC.hpp>

#include <Kernel/Security/CapabilityAccess.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>

#include <User/Tests/IPCTest/Contract.hpp>

namespace Zos::Kernel::Tests::Integration::NativeIPC {
    namespace {
        using namespace Memory;
        namespace Contract = ::Zos::User::IPCTest;

        inline constexpr Processes::ProcessId ClientPid{ 17 };
        inline constexpr Processes::ProcessId ServerPid{ 18 };

        inline constexpr Scheduling::ThreadId ClientTid{ 18 };
        inline constexpr Scheduling::ThreadId ServerTid{ 19 };

        inline constexpr Uint64 KernelStackPages{ 8 };
        inline constexpr Uint64 TimeoutNanoseconds{ 2'000'000'000ULL };

        struct Fixture final {
            Processes::UserProcessInstance Client{};
            Processes::UserProcessInstance Server{};

            Section Shared{};
            IPC::Port RequestPort{};
            IPC::Port ReplyPort{};
        };

        constinit Fixture g_Fixture{};

        [[nodiscard]] volatile Contract::State* TestState(Processes::UserProcessInstance& instance) noexcept {
            const auto* space = instance.ProcessObject().AddressSpace();
            if (space == nullptr || !instance.Image().IsLoaded())
                Diagnostics::Fatal("IPC", "IPC test process is not prepared");

            const auto translation = space->Translate(VirtualAddress(Contract::StateAddress));
            if (!translation.Mapped ||
                !HasAccess(translation.Options.Access, PageAccess::Read | PageAccess::Write | PageAccess::User) ||
                HasAccess(translation.Options.Access, PageAccess::Execute))
                Diagnostics::Fatal("IPC", "IPC test state mapping is invalid");

            const VirtualAddress direct = Layout::DirectMapAddress(translation.Physical);
            if (direct.IsNull())
                Diagnostics::Fatal("IPC", "IPC test state has no direct-map alias");

            return reinterpret_cast<volatile Contract::State*>(direct.Value());
        }

        [[nodiscard]] Objects::Handle Grant(KernelRuntime& runtime, Processes::Process& process, Objects::Object& object, Objects::AccessMask rights) noexcept {
            Objects::Handle handle{};
            if (Security::CapabilityAccess::ProvisionInitial(runtime.Processes.KernelProcess, process, object, rights, handle) != Objects::HandleError::Success)
                Diagnostics::Fatal("IPC", "failed to grant IPC test capability");
            return handle;
        }

        void Prepare(KernelRuntime& runtime, Processes::UserProcessInstance& instance, Processes::ProcessId pid, Scheduling::ThreadId tid, Contract::Role role) noexcept {
            const Executables::UserExecutableLoadOptions options{
                .StackBase = VirtualAddress(Contract::StackBaseAddress),
                .StackPageCount = Contract::StackPageCount,
            };

            const auto error = instance.Prepare(pid, tid, Executables::IPCTestImage(), options, KernelStackPages, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("IPC", Processes::UserProcessInstance::Describe(error));

            TestState(instance)->RoleId = static_cast<Contract::Uint64>(role);
        }

        void Start(KernelRuntime& runtime, Processes::UserProcessInstance& instance) noexcept {
            const auto error = instance.Start(runtime.Scheduling.BootstrapScheduler);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("IPC", Processes::UserProcessInstance::Describe(error));
        }

        void WaitForServerBlock(KernelRuntime& runtime, volatile Contract::State& state) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            while (state.Entered != 1 || state.Waiting != 1 ||
                   g_Fixture.Server.MainThread().State() != Scheduling::ThreadState::Blocked) {
                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("IPC", "server did not block waiting for a request");

                if (state.Completed != 0)
                    Diagnostics::Fatal("IPC", "server completed before receiving a request");

                __asm__ volatile("pause");
            }

            if (g_Fixture.RequestPort.ReceiverCount() != 1 || g_Fixture.RequestPort.MessageCount() != 0)
                Diagnostics::Fatal("IPC", "request port did not retain the blocked receiver");
        }

        void WaitForTermination(KernelRuntime& runtime) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            while (g_Fixture.Client.ProcessObject().State() != Processes::ProcessState::Terminated ||
                   g_Fixture.Server.ProcessObject().State() != Processes::ProcessState::Terminated) {
                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("IPC", "native IPC integration test timed out");

                __asm__ volatile("pause");
            }
        }

        void VerifyProcess(Processes::UserProcessInstance& instance, volatile Contract::State& state, Processes::ProcessId expected_pid, Processes::ProcessId expected_sender, Uint64 expected_type) noexcept {
            const auto& exit = instance.ProcessObject().ExitRecord();
            if (state.ProcessId != expected_pid || state.Entered != 1 || state.Waiting != 0 || state.MappedAddress == 0 ||
                state.ReceivedSenderProcessId != expected_sender || state.ReceivedType != expected_type ||
                state.SharedDataVerified != 1 || state.Completed != 1 || state.Marker != Contract::CompletionMarker ||
                !exit.Valid || exit.Status != static_cast<Uint32>(Contract::TestExitStatus) ||
                instance.ProcessObject().FaultRecord().Valid ||
                instance.MainThread().State() != Scheduling::ThreadState::Terminated ||
                instance.ProcessObject().Handles().ActiveCount() != 0 ||
                !instance.ProcessObject().Handles().Validate() ||
                instance.ProcessObject().Mappings().ViewCount() != 0 ||
                !instance.ProcessObject().Mappings().Validate())
                Diagnostics::Fatal("IPC", "native IPC process outcome is invalid");
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        const PageAccess read_write = PageAccess::Read | PageAccess::Write;

        if (g_Fixture.Shared.Initialize(runtime.Memory.Physical, runtime.Memory.Heap, Contract::SharedPageCount, read_write) != SectionError::Success ||
            g_Fixture.RequestPort.Initialize() != IPC::PortError::Success || g_Fixture.ReplyPort.Initialize() != IPC::PortError::Success)
            Diagnostics::Fatal("IPC", "failed to initialize native IPC fixture");

        Prepare(runtime, g_Fixture.Client, ClientPid, ClientTid, Contract::Role::Client);
        Prepare(runtime, g_Fixture.Server, ServerPid, ServerTid, Contract::Role::Server);

        volatile Contract::State* client = TestState(g_Fixture.Client);
        volatile Contract::State* server = TestState(g_Fixture.Server);

        client->SectionHandle = Grant(runtime, g_Fixture.Client.ProcessObject(), g_Fixture.Shared, SectionMapRead | SectionMapWrite).Value();
        client->SendPortHandle = Grant(runtime, g_Fixture.Client.ProcessObject(), g_Fixture.RequestPort, IPC::PortSend).Value();
        client->ReceivePortHandle = Grant(runtime, g_Fixture.Client.ProcessObject(), g_Fixture.ReplyPort, IPC::PortReceive).Value();

        server->SectionHandle = Grant(runtime, g_Fixture.Server.ProcessObject(), g_Fixture.Shared, SectionMapRead | SectionMapWrite).Value();
        server->SendPortHandle = Grant(runtime, g_Fixture.Server.ProcessObject(), g_Fixture.ReplyPort, IPC::PortSend).Value();
        server->ReceivePortHandle = Grant(runtime, g_Fixture.Server.ProcessObject(), g_Fixture.RequestPort, IPC::PortReceive).Value();

        /*
         * Start the server first so ReceiveMessage() must actually block.
         * The client is not runnable yet, so no request can already exist.
         */
        Start(runtime, g_Fixture.Server);
        WaitForServerBlock(runtime, *server);

        Objects::ObjectReference<IPC::Port> request{};
        if (!Objects::ObjectReference<IPC::Port>::Acquire(g_Fixture.RequestPort, request) ||
            !g_Fixture.RequestPort.ReleaseOwner() ||
            g_Fixture.RequestPort.LifecycleState() != Objects::ObjectState::Closing)
            Diagnostics::Fatal("IPC", "request port retirement while blocked failed");

        Diagnostics::Write("[zOS/IPC] Blocking receive verified.\n");

        Start(runtime, g_Fixture.Client);
        WaitForTermination(runtime);

        VerifyProcess(g_Fixture.Server, *server, ServerPid, ClientPid, Contract::RequestType);
        VerifyProcess(g_Fixture.Client, *client, ClientPid, ServerPid, Contract::ReplyType);

        if (g_Fixture.RequestPort.MessageCount() != 0 || g_Fixture.RequestPort.ReceiverCount() != 0 ||
            g_Fixture.ReplyPort.MessageCount() != 0 || g_Fixture.ReplyPort.ReceiverCount() != 0 ||
            !g_Fixture.RequestPort.Validate() || !g_Fixture.ReplyPort.Validate())
            Diagnostics::Fatal("IPC", "IPC ports did not return to an idle state");

        if (g_Fixture.Shared.MappingCount() != 0 || g_Fixture.Shared.ReferenceCount() != 1 ||
            g_Fixture.RequestPort.ReferenceCount() != 1 || g_Fixture.ReplyPort.ReferenceCount() != 1 ||
            !g_Fixture.Shared.Validate())
            Diagnostics::Fatal("IPC", "IPC integration leaked object references");

        request.Reset();
        if (g_Fixture.RequestPort.LifecycleState() != Objects::ObjectState::Destroyed ||
            !g_Fixture.ReplyPort.ReleaseOwner() || !g_Fixture.Shared.ReleaseOwner() ||
            g_Fixture.ReplyPort.ReferenceCount() != 0 || g_Fixture.Shared.ReferenceCount() != 0)
            Diagnostics::Fatal("IPC", "completed IPC fixture did not release its objects");

        if (!g_Fixture.Client.Reclaim() ||
            !g_Fixture.Server.Reclaim())
            Diagnostics::Fatal("Process", "integration process reclamation failed");
        Diagnostics::Write("[zOS/IPC] Sender identity propagation verified.\n");
        Diagnostics::Write("[zOS/User] Native message round trip verified.\n");
        Diagnostics::Write("[zOS/IPC] Shared-section control/data plane verified.\n");
        Diagnostics::Write("[zOS/IPC] Native IPC model verified.\n");
    }
}
