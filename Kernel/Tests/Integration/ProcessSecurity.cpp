#include <Kernel/Tests/Integration/ProcessSecurity.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Executables/ELF.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Memory/UserCopy.hpp>
#include <Kernel/Security/CapabilityAccess.hpp>
#include <Kernel/Synchronization/Event.hpp>
#include <User/Tests/SecurityProbe/Contract.hpp>

namespace Zos::Kernel::Tests::Integration::ProcessSecurity {
    namespace {
        using namespace Memory;
        namespace Contract = ::Zos::User::SecurityProbe;
        inline constexpr ABI::ServiceId PrivateServiceId{ 3 };
        inline constexpr ABI::ServiceId HostileServiceId{ 4 };
        inline constexpr Uint64 Timeout{ 2'000'000'000ULL };

        struct Fixture final {
            Processes::UserProcessInstance Client{};
            Processes::UserProcessInstance FloatingPeer{};
            Processes::UserProcessInstance DivideProbe{};
            Processes::UserProcessInstance AvxProbe{};
            Processes::UserProcessInstance ProtectionKeyProbe{};
            Processes::Process Denied{};
            Processes::Process Alternate{};
            IPC::Port Port{};
            Section Shared{};
            Synchronization::Event ExitGate{};
        };
        constinit Fixture g_Fixture{};

        void Require(bool condition, const char* message) noexcept {
            if (!condition) Diagnostics::Fatal("Security", message);
        }

        [[nodiscard]] volatile Contract::State* ProbeState(const Processes::Process& process) noexcept {
            Require(process.AddressSpace() != nullptr, "probe address space is missing");

            const auto translation = process.AddressSpace()->Translate(VirtualAddress(Contract::StateAddress));
            Require(translation.Mapped && HasAccess(translation.Options.Access, PageAccess::Read | PageAccess::Write | PageAccess::User), "probe state mapping is invalid");

            const auto direct = Layout::DirectMapAddress(translation.Physical);
            Require(!direct.IsNull(), "probe state alias is missing");

            return reinterpret_cast<volatile Contract::State*>(direct.Value());
        }

        void Poll(KernelRuntime& runtime) noexcept {
            Require(runtime.Services.Manager.Poll(runtime.Scheduling.BootstrapScheduler) == Services::ServiceManagerError::Success, "supervision failed during security tests");
        }

        void VerifyEffectivePermissions(Processes::Process& process) noexcept {
            Architecture::AMD64::ScopedInterruptDisable guard{};

            const auto root_alias = Layout::DirectMapAddress(process.AddressSpace()->RootTable());
            Require(!root_alias.IsNull(), "page-table test alias is missing");

            auto* root = reinterpret_cast<Uint64*>(root_alias.Value());
            constexpr Uint64 index = (Contract::StateAddress >> 39) & 0x1FF;
            const Uint64 saved = root[index];
            const Uint64 value{};

            // The process has not run, so these roots have no live TLB users.
            root[index] = saved & ~(1ULL << 2);
            Require(Memory::CopyToUser(process, VirtualAddress(Contract::StateAddress), &value, sizeof(value)) == Memory::UserCopyError::AccessDenied,
                "supervisor ancestor did not restrict user copy");

            root[index] = saved & ~(1ULL << 1);
            Require(Memory::CopyToUser(process, VirtualAddress(Contract::StateAddress), &value, sizeof(value)) == Memory::UserCopyError::AccessDenied,
                "read-only ancestor did not restrict user copy");

            root[index] = saved | (1ULL << 63);
            Require(!HasAccess(process.AddressSpace()->Translate(VirtualAddress(0x40000000ULL)).Options.Access, PageAccess::Execute),
                "ancestor NX was ignored");

            root[index] = saved;
        }

        void VerifyLoaderBounds(KernelRuntime& runtime) noexcept {
            using namespace Executables;

            const auto image = SecurityProbeImage();
            LoadedUserImage output{};
            UserExecutableLoadOptions options{ VirtualAddress(Contract::StackBaseAddress), Contract::StackPageCount };
            auto& process = g_Fixture.Denied;

            Require(UserExecutableLoader::LoadStaticElf(image.Data, MaximumStaticUserFileBytes + 1, process, runtime.Memory.Physical, options, output) ==
                UserExecutableLoadError::ResourceLimitExceeded, "oversized file was not rejected before parsing");

            options.StackPageCount = MaximumStaticUserStackPages + 1;
            Require(UserExecutableLoader::LoadStaticElf(image.Data, image.Size, process, runtime.Memory.Physical, options, output) ==
                UserExecutableLoadError::ResourceLimitExceeded, "oversized stack was not rejected before allocation");

            options.StackPageCount = Contract::StackPageCount;

            // Minimal valid ELF metadata with adversarial count/zero-fill size.
            ELF::Header header = *reinterpret_cast<const ELF::Header*>(image.Data);
            header.ProgramHeaderOffset = sizeof(ELF::Header);
            header.ProgramHeaderCount = static_cast<Uint16>(MaximumStaticProgramHeaders + 1);
            header.Entry = 0x40000000ULL;

            Uint8 bytes[sizeof(ELF::Header) + sizeof(ELF::ProgramHeader)]{};
            const auto* header_bytes = reinterpret_cast<const Uint8*>(&header);
            for (Uint64 i = 0; i < sizeof(header); ++i) bytes[i] = header_bytes[i];

            Require(UserExecutableLoader::LoadStaticElf(bytes, sizeof(bytes), process, runtime.Memory.Physical, options, output) ==
                UserExecutableLoadError::ResourceLimitExceeded, "program-header work was not bounded");

            header.ProgramHeaderCount = 1;
            for (Uint64 i = 0; i < sizeof(header); ++i) bytes[i] = header_bytes[i];

            const ELF::ProgramHeader program{
                .Type = ELF::ProgramType::Load, .Flags = ELF::ProgramFlag::Read | ELF::ProgramFlag::Execute,
                .Offset = 0, .VirtualAddress = 0x40000000ULL, .PhysicalAddress = 0, .FileSize = 0,
                .MemorySize = (MaximumStaticUserImagePages + 1) * PageSize, .Alignment = PageSize,
            };

            const auto* program_bytes = reinterpret_cast<const Uint8*>(&program);
            for (Uint64 i = 0; i < sizeof(program); ++i) bytes[sizeof(header) + i] = program_bytes[i];

            Require(UserExecutableLoader::LoadStaticElf(bytes, sizeof(bytes), process, runtime.Memory.Physical, options, output) ==
                UserExecutableLoadError::ResourceLimitExceeded && !output.IsLoaded() && output.SegmentCount() == 0 &&
                !process.AddressSpace()->IsMapped(VirtualAddress(0x40000000ULL)), "oversized zero-fill image caused a partial load");
        }

        void WaitForService(KernelRuntime& runtime, ABI::ServiceId id, bool failed) noexcept {
            const auto start = runtime.Time.Clock.Nanoseconds();
            for (;;) {
                Poll(runtime);

                const auto* service = runtime.Services.Manager.Find(id);
                Require(service != nullptr, "security test service disappeared");

                if (failed ? service->State() == Services::ServiceState::Failed :
                    service->State() == Services::ServiceState::Running && service->MainThread().State() == Scheduling::ThreadState::Blocked) return;

                Require(runtime.Time.Clock.Nanoseconds() - start < Timeout, "security test service timed out");

                __asm__ volatile("pause");
            }
        }

        void Prepare(KernelRuntime& runtime) noexcept {
            auto& fixture = g_Fixture;
            const Executables::UserExecutableLoadOptions options{ VirtualAddress(Contract::StackBaseAddress), Contract::StackPageCount };

            Require(fixture.Client.Prepare(21, 22, Executables::SecurityProbeImage(), options, 8, runtime.Memory.Physical, runtime.Memory.Heap,
                runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap) == Processes::UserProcessLaunchError::Success, "application probe preparation failed");

            Require(fixture.Denied.InitializeIsolated(22, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelPageMap) == Processes::ProcessInitializationError::Success &&
                fixture.Alternate.InitializeIsolated(23, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelPageMap) == Processes::ProcessInitializationError::Success,
                "comparison security subjects failed to initialize");

            Require(fixture.Port.Initialize() == IPC::PortError::Success &&
                fixture.Shared.Initialize(runtime.Memory.Physical, runtime.Memory.Heap, 128, PageAccess::Read | PageAccess::Write) == SectionError::Success &&
                fixture.ExitGate.Initialize(Synchronization::EventResetMode::Manual) == Synchronization::SynchronizationError::Success, "security test objects failed to initialize");

            auto& client = fixture.Client.ProcessObject();

            VerifyEffectivePermissions(client);
            VerifyLoaderBounds(runtime);

            Require(client.SecurityToken().IsUserToken() && client.SecurityToken().Privileges() == 0 &&
                client.SecurityToken().Identity() != fixture.Denied.SecurityToken().Identity(), "application identities are not distinct and restricted");

            Require(fixture.Port.SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(client.SecurityToken().Identity(), IPC::PortSend | IPC::PortReceive)), "port policy installation failed");

            Objects::Handle send{}, section{}, gate{}, denied{};
            Require(Security::CapabilityAccess::Open(client, fixture.Port, IPC::PortSend, send) == Objects::HandleError::Success, "authorized grant failed");

            const auto references = fixture.Port.ReferenceCount();
            Require(Security::CapabilityAccess::Open(fixture.Denied, fixture.Port, IPC::PortSend, denied) == Objects::HandleError::AccessDenied &&
                !denied.IsValid() && fixture.Denied.Handles().ActiveCount() == 0 && fixture.Port.ReferenceCount() == references, "denied grant changed authorization state");

            Require(Security::CapabilityAccess::Open(client, fixture.Port, 1ULL << 63, denied) == Objects::HandleError::InvalidRights && !denied.IsValid(), "unknown rights were accepted");

            Require(!fixture.Port.SetSecurityPolicy(Security::SecurityDescriptor{}), "published object policy was mutable");

            Require(Security::CapabilityAccess::Open(client, fixture.Shared, SectionMapRead, denied) == Objects::HandleError::AccessDenied, "default object policy granted access");

            Require(Security::CapabilityAccess::ProvisionInitial(fixture.Denied, client, fixture.Shared, SectionMapRead, denied) == Objects::HandleError::AccessDenied,
                "application acquired provisioning authority");

            Require(Security::CapabilityAccess::ProvisionInitial(runtime.Processes.KernelProcess, client, fixture.Shared, SectionMapRead, section) == Objects::HandleError::Success &&
                Security::CapabilityAccess::ProvisionInitial(runtime.Processes.KernelProcess, client, fixture.ExitGate, Synchronization::WaitRight, gate) == Objects::HandleError::Success,
                "explicit initial delegation failed");

            auto* state = ProbeState(client);
            state->SendOnlyPort = send.Value();
            state->ReadOnlySection = section.Value();
            state->ExitGate = gate.Value();
            state->FloatingSeed = 0x12345;

            Diagnostics::Write("[zOS/Security] Process tokens and default-deny object policy verified.\n");
            Diagnostics::Write("[zOS/Security] Authorized and denied capability grants verified.\n");
        }

        void VerifyServiceGrants(KernelRuntime& runtime) noexcept {
            using Error = Services::ServiceManagerError;

            auto& fixture = g_Fixture;
            auto& client = fixture.Client.ProcessObject();
            Security::SecurityDescriptor policy{};

            Require(policy.Allow(client.SecurityToken().Identity(), Services::ServiceConnect) &&
                policy.Allow(fixture.Alternate.SecurityToken().Identity(), Services::ServiceConnect), "service policy construction failed");

            const Services::ServiceDefinition definition{
                .Id = PrivateServiceId, .Name = "SecurityPolicyProbe", .Executable = Executables::SystemServiceImage(),
                .ProcessId = 0x1002, .ThreadId = 0x1002, .Startup = Services::ServiceStartupPolicy::Manual, .StartupData = 0, .ClientPolicy = policy,
            };

            Require(runtime.Services.Manager.Register(runtime.Processes.KernelProcess, definition) == Error::Success, "private service registration failed");

            Require(runtime.Services.Manager.Start(fixture.Denied, PrivateServiceId, runtime.Memory.Physical, runtime.Memory.Heap,
                runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, runtime.Scheduling.BootstrapScheduler) == Error::AccessDenied, "service-management privilege was bypassed");

            Require(runtime.Services.Manager.Start(runtime.Processes.KernelProcess, PrivateServiceId, runtime.Memory.Physical, runtime.Memory.Heap,
                runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, runtime.Scheduling.BootstrapScheduler) == Error::Success, "private service launch failed");

            WaitForService(runtime, PrivateServiceId, false);

            auto* service = runtime.Services.Manager.Find(PrivateServiceId);
            Require(service != nullptr && service->ProcessObject().SecurityToken().Identity() == Security::Principal{ Security::PrincipalKind::Service, PrivateServiceId } &&
                service->ProcessObject().SecurityToken().Privileges() == 0, "service identity or privileges are incorrect");

            Objects::Handle request{}, reply{};
            Require(runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, PrivateServiceId, fixture.Denied, request, reply) == Error::AccessDenied &&
                !request.IsValid() && !reply.IsValid(), "service access policy did not reject a peer application");

            // Leave exactly one free slot: the second endpoint must fail,
            // roll back the first, and leave the exclusive binding unset.
            Objects::Handle fill[Objects::HandleTable::Capacity]{};
            Uint64 count{};
            while (client.Handles().ActiveCount() < Objects::HandleTable::Capacity - 1) {
                Require(Security::CapabilityAccess::Open(client, client, Processes::ProcessQuery, fill[count]) == Objects::HandleError::Success, "table fill failed");
                ++count;
            }

            const auto requests = service->RequestPort().ReferenceCount();
            const auto replies = service->ReplyPort().ReferenceCount();
            Require(runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, PrivateServiceId, client, request, reply) == Error::HandleGrantFailed &&
                !request.IsValid() && !reply.IsValid() && client.Handles().ActiveCount() == Objects::HandleTable::Capacity - 1 &&
                service->ClientInstanceId() == 0 && service->RequestPort().ReferenceCount() == requests && service->ReplyPort().ReferenceCount() == replies,
                "partial service grant leaked a handle, reference, or binding");

            for (Uint64 i = 0; i < count; ++i) Require(client.Handles().Close(fill[i]) == Objects::HandleError::Success, "table fill cleanup failed");

            Require(runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, PrivateServiceId, client, request, reply) == Error::Success,
                "authorized exclusive service grant failed");

            Objects::Handle extra_request{}, extra_reply{};
            Require(runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, PrivateServiceId, fixture.Alternate, extra_request, extra_reply) == Error::ClientAlreadyBound &&
                !extra_request.IsValid() && !extra_reply.IsValid(), "service reply channel was shared with a second process");

            Require(Security::CapabilityAccess::ProvisionInitial(service->ProcessObject(), fixture.Alternate, fixture.Port, IPC::PortReceive, extra_request) == Objects::HandleError::AccessDenied,
                "service acquired bootstrap provisioning authority");

            Diagnostics::Write("[zOS/Security] Service policy, exclusive client, and grant rollback verified.\n");
        }

        void RunApplication(KernelRuntime& runtime) noexcept {
            auto& client = g_Fixture.Client.ProcessObject();
            auto* state = ProbeState(client);
            const Executables::UserExecutableLoadOptions options{ VirtualAddress(Contract::StackBaseAddress), Contract::StackPageCount };

            Require(g_Fixture.FloatingPeer.Prepare(24, 25, Executables::SecurityProbeImage(), options, 8, runtime.Memory.Physical, runtime.Memory.Heap,
                runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap) == Processes::UserProcessLaunchError::Success, "floating peer preparation failed");

            auto* peer = ProbeState(g_Fixture.FloatingPeer.ProcessObject());
            peer->ProbeMode = Contract::Mode::FloatingPeer;
            peer->FloatingSeed = 0x54321;

            Require(g_Fixture.FloatingPeer.Start(runtime.Scheduling.BootstrapScheduler) == Processes::UserProcessLaunchError::Success, "floating peer start failed");

            Require(g_Fixture.Client.Start(runtime.Scheduling.BootstrapScheduler) == Processes::UserProcessLaunchError::Success, "application probe start failed");

            auto start = runtime.Time.Clock.Nanoseconds();
            while (state->FloatingReady != 1 || peer->FloatingReady != 1) {
                Require(client.State() == Processes::ProcessState::Active && runtime.Time.Clock.Nanoseconds() - start < Timeout, "floating probes did not reach their spin loops");

                __asm__ volatile("pause");
            }

            const auto switches = runtime.Scheduling.BootstrapScheduler.SwitchCount();
            while (runtime.Scheduling.BootstrapScheduler.SwitchCount() - switches < 6) {
                Require(runtime.Time.Clock.Nanoseconds() - start < Timeout, "floating state preemption did not occur");

                __asm__ volatile("pause");
            }

            state->FloatingResume = 1;
            peer->FloatingResume = 1;
            while (state->Waiting != 1 || g_Fixture.Client.MainThread().State() != Scheduling::ThreadState::Blocked) {
                Require(client.State() == Processes::ProcessState::Active && runtime.Time.Clock.Nanoseconds() - start < Timeout, "application probe failed before its gate");

                __asm__ volatile("pause");
            }

            Objects::Handle late{};
            Require(client.Mappings().ViewCount() == 1 && client.Mappings().MappedPageCount() == 1 &&
                state->PeakViews == UserMappings::MaximumViews && state->PageBudgetRejected == 1, "mapping resource limits were not exercised");

            Require(!client.InitialCapabilitiesOpen() && Security::CapabilityAccess::ProvisionInitial(runtime.Processes.KernelProcess, client, g_Fixture.Port, IPC::PortReceive, late) == Objects::HandleError::AccessDenied &&
                !late.IsValid(), "initial delegation remained open after publication");

            ABI::IpcMessage message{};
            Require(g_Fixture.Port.TryReceive(message) == IPC::PortError::Success && message.Type == Contract::MessageType &&
                message.Data[0] == Contract::SpoofedIdentity && message.SenderProcessId == client.Id() &&
                message.SenderInstanceId == client.SecurityToken().InstanceId() && message.SenderPrincipalKind == Security::PrincipalKind::Application &&
                message.SenderPrincipalId == client.SecurityToken().Identity().Id, "IPC accepted a forged sender identity");

            Require(g_Fixture.ExitGate.Signal(runtime.Scheduling.BootstrapScheduler) == Synchronization::SynchronizationError::Success, "probe exit gate failed");

            start = runtime.Time.Clock.Nanoseconds();
            while (client.State() != Processes::ProcessState::Terminated) {
                Require(runtime.Time.Clock.Nanoseconds() - start < Timeout, "application probe exit timed out");
                __asm__ volatile("pause");
            }

            while (g_Fixture.FloatingPeer.ProcessObject().State() != Processes::ProcessState::Terminated) {
                Require(runtime.Time.Clock.Nanoseconds() - start < Timeout, "floating peer exit timed out");
                __asm__ volatile("pause");
            }

            Require(peer->Passed == 1 && peer->FloatingVector[0] == 0x54321 && peer->FloatingVector[1] == ~Uint64{ 0x54321 } &&
                peer->FloatingInteger == 0x54321 && g_Fixture.FloatingPeer.ProcessObject().ExitRecord().Valid &&
                g_Fixture.FloatingPeer.ProcessObject().ExitRecord().Status == Contract::TestExitStatus, "floating peer state leaked across processes");

            Require(state->Passed == 1 && state->Marker == Contract::CompletionMarker && state->ObservedPrivileges == 0 &&
                state->ObservedInstance == client.SecurityToken().InstanceId() && state->OpenedHandles != 0 && client.ExitRecord().Valid &&
                client.ExitRecord().Status == Contract::TestExitStatus && !client.FaultRecord().Valid && client.Handles().ActiveCount() == 0 && client.Handles().Validate() &&
                client.Mappings().ViewCount() == 0 && client.Mappings().MappedPageCount() == 0 && client.Mappings().Validate(),
                "hostile application checks or exit cleanup failed");

            Require(g_Fixture.Port.ReferenceCount() == 1 && g_Fixture.Port.MessageCount() == 0 && g_Fixture.Shared.ReferenceCount() == 1 &&
                g_Fixture.ExitGate.ReferenceCount() == 1, "hostile application leaked capabilities");

            Objects::Handle request{}, reply{};
            Require(runtime.Services.Manager.GrantClientAccess(runtime.Processes.KernelProcess, PrivateServiceId, g_Fixture.Alternate, request, reply) == Services::ServiceManagerError::ClientAlreadyBound,
                "client exit reassigned a shared reply queue");

            Diagnostics::Write("[zOS/Security] Hostile Ring 3 calls and immutable identity queries verified.\n");
            Diagnostics::Write("[zOS/Security] Handle exhaustion, restricted rights, and cleanup verified.\n");
            Diagnostics::Write("[zOS/Security] Per-process section-view and mapped-page limits verified.\n");
            Diagnostics::Write("[zOS/Security] Kernel-stamped IPC security identity verified.\n");
            Diagnostics::Write("[zOS/Security] Eager x87/SSE state and control isolation verified.\n");
        }

        void RunFaultProbe(KernelRuntime& runtime, Processes::UserProcessInstance& instance, Uint64 pid,
            Contract::Mode mode, UserFaultKind expected, Uint64 vector) noexcept {
            const Executables::UserExecutableLoadOptions options{ VirtualAddress(Contract::StackBaseAddress), Contract::StackPageCount };

            Require(instance.Prepare(pid, pid + 1, Executables::SecurityProbeImage(), options, 8, runtime.Memory.Physical, runtime.Memory.Heap,
                runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap) == Processes::UserProcessLaunchError::Success, "fault probe preparation failed");

            ProbeState(instance.ProcessObject())->ProbeMode = mode;

            Require(instance.Start(runtime.Scheduling.BootstrapScheduler) == Processes::UserProcessLaunchError::Success, "fault probe start failed");

            const auto start = runtime.Time.Clock.Nanoseconds();
            while (instance.ProcessObject().State() != Processes::ProcessState::Terminated) {
                Require(runtime.Time.Clock.Nanoseconds() - start < Timeout, "fault probe termination timed out");

                __asm__ volatile("pause");
            }

            const auto& process = instance.ProcessObject();
            Require(process.FaultRecord().Valid && process.FaultRecord().Fault.Kind == expected &&
                process.FaultRecord().Fault.ArchitectureVector == vector && !process.ExitRecord().Valid && process.Handles().ActiveCount() == 0,
                "synchronous user exception escaped containment");
        }

        void RunHostileService(KernelRuntime& runtime) noexcept {
            const Services::ServiceDefinition definition{
                .Id = HostileServiceId, .Name = "HostileSecurityProbe", .Executable = Executables::SecurityProbeImage(),
                .ProcessId = 0x1003, .ThreadId = 0x1003, .Startup = Services::ServiceStartupPolicy::Manual,
            };

            Require(runtime.Services.Manager.Register(runtime.Processes.KernelProcess, definition) == Services::ServiceManagerError::Success &&
                runtime.Services.Manager.Start(runtime.Processes.KernelProcess, HostileServiceId, runtime.Memory.Physical, runtime.Memory.Heap,
                    runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap, runtime.Scheduling.BootstrapScheduler) == Services::ServiceManagerError::Success,
                "hostile service launch failed");

            WaitForService(runtime, HostileServiceId, true);

            const auto* service = runtime.Services.Manager.Find(HostileServiceId);
            const auto* state = ProbeState(service->ProcessObject());
            Require(service->ReadyObserved() && service->Failure().Kind == Services::ServiceFailureKind::Exited &&
                service->Failure().ExitStatus == Contract::TestExitStatus && state->Passed == 1 && state->Marker == Contract::CompletionMarker &&
                state->ObservedKind == static_cast<Uint64>(Security::PrincipalKind::Service) && state->ObservedPrincipal == HostileServiceId &&
                state->ObservedPrivileges == 0 && service->ProcessObject().Handles().ActiveCount() == 0, "hostile service crossed its security boundary");

            const auto* healthy = runtime.Services.Manager.Find(Services::SystemServiceId);
            Require(healthy != nullptr && healthy->State() == Services::ServiceState::Running && healthy->ControlPort().MessageCount() == 0 &&
                service->ControlPort().Id() != healthy->ControlPort().Id() && runtime.Services.Manager.PendingSupervisorMessages() == 0 && runtime.Services.Manager.Validate(), "hostile service disrupted a healthy peer");

            runtime.Services.Manager.ReclaimTerminated();
            Require(service->ProcessObject().AddressSpace() == nullptr && service->Failure().Valid &&
                service->State() == Services::ServiceState::Failed && runtime.Services.Manager.Validate(),
                "hostile service teardown lost its supervision record");
            Diagnostics::Write("[zOS/Security] Hostile service isolation and bounded supervision verified.\n");
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        Prepare(runtime);

        VerifyServiceGrants(runtime);
        RunApplication(runtime);
        RunHostileService(runtime);

        RunFaultProbe(runtime, g_Fixture.DivideProbe, 25, Contract::Mode::DivideFault, UserFaultKind::ProcessorException, 0);
        RunFaultProbe(runtime, g_Fixture.AvxProbe, 26, Contract::Mode::AvxFault, UserFaultKind::InvalidOpcode, 6);
        RunFaultProbe(runtime, g_Fixture.ProtectionKeyProbe, 27, Contract::Mode::ProtectionKeyFault, UserFaultKind::InvalidOpcode, 6);

        if (!g_Fixture.Client.Reclaim() ||
            !g_Fixture.FloatingPeer.Reclaim() ||
            !g_Fixture.DivideProbe.Reclaim() ||
            !g_Fixture.AvxProbe.Reclaim() ||
            !g_Fixture.ProtectionKeyProbe.Reclaim())
            Diagnostics::Fatal("Process", "integration process reclamation failed");
        if (!g_Fixture.Denied.DiscardUnstarted() || !g_Fixture.Denied.ReclaimAddressSpace() ||
            !g_Fixture.Alternate.DiscardUnstarted() || !g_Fixture.Alternate.ReclaimAddressSpace())
            Diagnostics::Fatal("Process", "security fixture reclamation failed");
        Diagnostics::Write("[zOS/Security] User CPU exceptions and unsupported AVX contained.\n");
        Diagnostics::Write("[zOS/Security] Process security foundation verified.\n");
    }
}
