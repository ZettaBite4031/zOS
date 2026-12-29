#include <Kernel/Tests/Integration/SharedSections.hpp>

#include <Kernel/Security/CapabilityAccess.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Executables/EmbeddedUserImages.hpp>
#include <Kernel/Kernel.hpp>
#include <Kernel/Memory/Layout.hpp>
#include <Kernel/Memory/Section.hpp>
#include <Kernel/Processes/UserProcessLauncher.hpp>
#include <Kernel/Synchronization/Event.hpp>

#include <User/Tests/SectionTest/Contract.hpp>

namespace Zos::Kernel::Tests::Integration::SharedSections {
    namespace {
        using namespace Memory;
        namespace Contract = ::Zos::User::SectionTest;

        inline constexpr Processes::ProcessId ProducerPid{ 14 };
        inline constexpr Processes::ProcessId ConsumerPid{ 15 };
        inline constexpr Processes::ProcessId ProtectionPid{ 16 };

        inline constexpr Scheduling::ThreadId ProducerTid{ 15 };
        inline constexpr Scheduling::ThreadId ConsumerTid{ 16 };
        inline constexpr Scheduling::ThreadId ProtectionTid{ 17 };

        inline constexpr Uint64 KernelStackPages{ 8 };
        inline constexpr Uint64 TimeoutNanoseconds{ 2'000'000'000ULL };

        struct Fixture final {
            Processes::UserProcessInstance Producer{};
            Processes::UserProcessInstance Consumer{};
            Processes::UserProcessInstance ProtectionProbe{};

            Section Shared{};
            Section Scratch{};

            Synchronization::Event DataReady{};
            Synchronization::Event ReplyReady{};
            Synchronization::Event ExchangeGate{};
        };

        constinit Fixture g_Fixture{};

        [[nodiscard]] volatile Contract::State* TestState(Processes::UserProcessInstance& instance) noexcept {
            const auto* space = instance.ProcessObject().AddressSpace();
            if (space == nullptr || !instance.Image().IsLoaded())
                Diagnostics::Fatal("Section", "section-test process is not prepared");

            const auto translation = space->Translate(VirtualAddress(Contract::StateAddress));
            if (!translation.Mapped ||
                !HasAccess(translation.Options.Access, PageAccess::Read) ||
                !HasAccess(translation.Options.Access, PageAccess::Write) ||
                !HasAccess(translation.Options.Access, PageAccess::User) ||
                HasAccess(translation.Options.Access, PageAccess::Execute))
                Diagnostics::Fatal("Section", "section-test state mapping is invalid");

            const VirtualAddress direct = Layout::DirectMapAddress(translation.Physical);
            if (direct.IsNull())
                Diagnostics::Fatal("Section", "section-test state has no direct-map alias");

            return reinterpret_cast<volatile Contract::State*>(direct.Value());
        }

        [[nodiscard]] Objects::Handle Grant(KernelRuntime& runtime, Processes::Process& process, Objects::Object& object, Objects::AccessMask rights) noexcept {
            Objects::Handle handle{};
            if (Security::CapabilityAccess::ProvisionInitial(runtime.Processes.KernelProcess, process, object, rights, handle) != Objects::HandleError::Success)
                Diagnostics::Fatal("Section", "failed to grant section-test handle");
            return handle;
        }

        void PrepareProcess(KernelRuntime& runtime, Processes::UserProcessInstance& instance, Processes::ProcessId pid, Scheduling::ThreadId tid, Contract::Role role) noexcept {
            const Executables::UserExecutableLoadOptions options{
                .StackBase = VirtualAddress(Contract::StackBaseAddress),
                .StackPageCount = Contract::StackPageCount,
            };

            const auto error = instance.Prepare(pid, tid, Executables::SectionTestImage(), options, KernelStackPages, runtime.Memory.Physical, runtime.Memory.Heap, runtime.Memory.KernelAddresses, runtime.Memory.KernelPageMap);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("Section", Processes::UserProcessInstance::Describe(error));

            volatile Contract::State* state = TestState(instance);
            state->RoleId = static_cast<Contract::Uint64>(role);
        }

        void Start(KernelRuntime& runtime, Processes::UserProcessInstance& instance) noexcept {
            const auto error = instance.Start(runtime.Scheduling.BootstrapScheduler);
            if (error != Processes::UserProcessLaunchError::Success)
                Diagnostics::Fatal("Section", Processes::UserProcessInstance::Describe(error));
        }

        void WaitUntilBlockedWithMapping(KernelRuntime& runtime, Processes::UserProcessInstance& instance, volatile Contract::State& state) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            while (state.MappedAddress == 0 || instance.MainThread().State() != Scheduling::ThreadState::Blocked) {
                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("Section", "section-test process did not block with a live view");
                __asm__ volatile("pause");
            }
        }

        void WaitForTermination(KernelRuntime& runtime, Processes::UserProcessInstance& first, Processes::UserProcessInstance* second = nullptr) noexcept {
            const Uint64 start = runtime.Time.Clock.Nanoseconds();
            for (;;) {
                const bool first_done = first.ProcessObject().State() == Processes::ProcessState::Terminated;
                const bool second_done = second == nullptr || second->ProcessObject().State() == Processes::ProcessState::Terminated;
                if (first_done && second_done) return;

                if (runtime.Time.Clock.Nanoseconds() - start > TimeoutNanoseconds)
                    Diagnostics::Fatal("Section", "section-test process termination timed out");
                __asm__ volatile("pause");
            }
        }

        void VerifyExited(Processes::UserProcessInstance& instance, volatile Contract::State& state, Processes::ProcessId expected_pid, bool protection_probe) noexcept {
            const auto& exit = instance.ProcessObject().ExitRecord();
            if (state.ProcessId != expected_pid || state.MappedAddress == 0 || state.HandleClosed != 1 || state.Completed != 1 ||
                state.Marker != Contract::CompletionMarker || state.ProtectionRejected != static_cast<Contract::Uint64>(protection_probe) ||
                (!protection_probe && state.SharedDataVerified != 1) || !exit.Valid ||
                exit.Status != static_cast<Uint32>(Contract::TestExitStatus) ||
                instance.ProcessObject().FaultRecord().Valid ||
                instance.MainThread().State() != Scheduling::ThreadState::Terminated ||
                instance.ProcessObject().Mappings().ViewCount() != 0 ||
                !instance.ProcessObject().Mappings().Validate())
                Diagnostics::Fatal("Section", "section-test process outcome is invalid");

            if (instance.ProcessObject().AddressSpace()->IsMapped(VirtualAddress(state.MappedAddress)))
                Diagnostics::Fatal("Section", "terminated process retained a section view");
        }

        void VerifySharedBacking(Processes::UserProcessInstance& producer, volatile Contract::State& producer_state, Processes::UserProcessInstance& consumer, volatile Contract::State& consumer_state) noexcept {
            if (producer_state.MappedAddress == consumer_state.MappedAddress)
                Diagnostics::Fatal("Section", "independent processes received identical section virtual addresses");

            for (Uint64 page = 0; page < Contract::SharedPageCount; ++page) {
                const auto producer_translation = producer.ProcessObject().AddressSpace()->Translate(VirtualAddress(producer_state.MappedAddress + page * PageSize));
                const auto consumer_translation = consumer.ProcessObject().AddressSpace()->Translate(VirtualAddress(consumer_state.MappedAddress + page * PageSize));
                const PhysicalAddress expected = g_Fixture.Shared.Page(page);
                if (!producer_translation.Mapped || !consumer_translation.Mapped ||
                    producer_translation.Physical != expected || consumer_translation.Physical != expected ||
                    producer_translation.Physical != consumer_translation.Physical)
                    Diagnostics::Fatal("Section", "cross-process section backing does not alias");
            }
        }
    }

    void Run(KernelRuntime& runtime) noexcept {
        const PageAccess read_write = PageAccess::Read | PageAccess::Write;
        if (g_Fixture.Shared.Initialize(runtime.Memory.Physical, runtime.Memory.Heap, Contract::SharedPageCount, read_write) != SectionError::Success ||
            g_Fixture.Scratch.Initialize(runtime.Memory.Physical, runtime.Memory.Heap, 1, read_write) != SectionError::Success ||
            g_Fixture.DataReady.Initialize(Synchronization::EventResetMode::Manual) != Synchronization::SynchronizationError::Success ||
            g_Fixture.ReplyReady.Initialize(Synchronization::EventResetMode::Manual) != Synchronization::SynchronizationError::Success ||
            g_Fixture.ExchangeGate.Initialize(Synchronization::EventResetMode::Manual) != Synchronization::SynchronizationError::Success)
            Diagnostics::Fatal("Section", "failed to initialize shared-section fixture");

        Section empty{};
        if (!empty.Page(0).IsNull() || g_Fixture.Shared.Page(0).IsNull() ||
            g_Fixture.Shared.Page(g_Fixture.Shared.PageCount() - 1).IsNull() ||
            !g_Fixture.Shared.Page(g_Fixture.Shared.PageCount()).IsNull() ||
            !g_Fixture.Shared.Page(~Uint64{ 0 }).IsNull())
            Diagnostics::Fatal("Section", "section page-index boundaries failed");

        PrepareProcess(runtime, g_Fixture.Producer, ProducerPid, ProducerTid, Contract::Role::Producer);
        PrepareProcess(runtime, g_Fixture.Consumer, ConsumerPid, ConsumerTid, Contract::Role::Consumer);
        PrepareProcess(runtime, g_Fixture.ProtectionProbe, ProtectionPid, ProtectionTid, Contract::Role::ProtectionProbe);

        volatile Contract::State* producer = TestState(g_Fixture.Producer);
        volatile Contract::State* consumer = TestState(g_Fixture.Consumer);
        volatile Contract::State* protection = TestState(g_Fixture.ProtectionProbe);

        producer->SectionHandle = Grant(runtime, g_Fixture.Producer.ProcessObject(), g_Fixture.Shared, SectionMapRead | SectionMapWrite).Value();
        producer->FirstEventHandle = Grant(runtime, g_Fixture.Producer.ProcessObject(), g_Fixture.DataReady, Synchronization::EventSignalRight).Value();
        producer->SecondEventHandle = Grant(runtime, g_Fixture.Producer.ProcessObject(), g_Fixture.ReplyReady, Synchronization::WaitRight).Value();

        consumer->SectionHandle = Grant(runtime, g_Fixture.Consumer.ProcessObject(), g_Fixture.Shared, SectionMapRead | SectionMapWrite).Value();
        consumer->FirstEventHandle = Grant(runtime, g_Fixture.Consumer.ProcessObject(), g_Fixture.DataReady, Synchronization::WaitRight).Value();
        consumer->SecondEventHandle = Grant(runtime, g_Fixture.Consumer.ProcessObject(), g_Fixture.ReplyReady, Synchronization::EventSignalRight).Value();
        consumer->ThirdEventHandle = Grant(runtime, g_Fixture.Consumer.ProcessObject(), g_Fixture.ExchangeGate, Synchronization::WaitRight).Value();

        protection->SectionHandle = Grant(runtime, g_Fixture.ProtectionProbe.ProcessObject(), g_Fixture.Shared, SectionMapRead).Value();

        /*
         * Consume the first dynamic address in the consumer so the shared
         * Section must appear at a different virtual address than it does in
         * the producer.
         */
        VirtualAddress scratch_view{};
        if (g_Fixture.Consumer.ProcessObject().Mappings().MapSection(g_Fixture.Scratch, 0, 1, read_write, scratch_view) != UserMappingError::Success)
            Diagnostics::Fatal("Section", "failed to create consumer scratch view");

        if (!g_Fixture.Shared.ReleaseOwner() || !g_Fixture.Scratch.ReleaseOwner() ||
            g_Fixture.Shared.LifecycleState() != Objects::ObjectState::Closing ||
            g_Fixture.Scratch.ReferenceCount() != 1 || !g_Fixture.Scratch.Validate())
            Diagnostics::Fatal("Section", "section did not retain backing after owner release");

        Diagnostics::Write("[zOS/Section] Page-backed section foundation verified.\n");
        Diagnostics::Write("[zOS/Memory] Dynamic user mapping arena verified.\n");

        Start(runtime, g_Fixture.Producer);
        WaitUntilBlockedWithMapping(runtime, g_Fixture.Producer, *producer);

        Start(runtime, g_Fixture.Consumer);
        WaitUntilBlockedWithMapping(runtime, g_Fixture.Consumer, *consumer);

        if (producer->HandleClosed != 1 || consumer->HandleClosed != 1 ||
            g_Fixture.Shared.MappingCount() != 2 || g_Fixture.Scratch.MappingCount() != 1)
            Diagnostics::Fatal("Section", "section handle/view lifetime state is invalid");

        VerifySharedBacking(g_Fixture.Producer, *producer, g_Fixture.Consumer, *consumer);

        Diagnostics::Write("[zOS/Section] Cross-process physical backing verified.\n");
        Diagnostics::Write("[zOS/User] Independent virtual views verified.\n");
        Diagnostics::Write("[zOS/Memory] Section handle/view lifetime separation verified.\n");

        if (g_Fixture.ExchangeGate.Signal(runtime.Scheduling.BootstrapScheduler) != Synchronization::SynchronizationError::Success)
            Diagnostics::Fatal("Section", "failed to release section exchange gate");

        WaitForTermination(runtime, g_Fixture.Producer, &g_Fixture.Consumer);

        VerifyExited(g_Fixture.Producer, *producer, ProducerPid, false);
        VerifyExited(g_Fixture.Consumer, *consumer, ConsumerPid, false);

        Diagnostics::Write("[zOS/User] Shared section data exchange verified.\n");

        Start(runtime, g_Fixture.ProtectionProbe);
        WaitForTermination(runtime, g_Fixture.ProtectionProbe);
        VerifyExited(g_Fixture.ProtectionProbe, *protection, ProtectionPid, true);

        if (g_Fixture.Shared.MappingCount() != 0 || g_Fixture.Scratch.MappingCount() != 0 || g_Fixture.Shared.ReferenceCount() != 0 ||
            g_Fixture.Scratch.ReferenceCount() != 0 || g_Fixture.Shared.IsInitialized() || g_Fixture.Scratch.IsInitialized() ||
            g_Fixture.Shared.LifecycleState() != Objects::ObjectState::Destroyed ||
            g_Fixture.Scratch.LifecycleState() != Objects::ObjectState::Destroyed ||
            !g_Fixture.Shared.Page(0).IsNull() || !g_Fixture.Scratch.Page(0).IsNull())
            Diagnostics::Fatal("Section", "section references or mappings leaked after process exit");

        if (!g_Fixture.Producer.Reclaim() ||
            !g_Fixture.Consumer.Reclaim() ||
            !g_Fixture.ProtectionProbe.Reclaim())
            Diagnostics::Fatal("Process", "integration process reclamation failed");
        Diagnostics::Write("[zOS/Section] Final view and handle release reclaimed backing.\n");
        Diagnostics::Write("[zOS/Memory] Section view protection verified.\n");
        Diagnostics::Write("[zOS/Memory] Process view cleanup verified.\n");
        Diagnostics::Write("[zOS/Section] Shared sections and mapped memory verified.\n");
    }
}
