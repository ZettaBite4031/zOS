#include <Kernel/Objects/ObjectSelfTest.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Security/CapabilityAccess.hpp>

#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Synchronization/Event.hpp>
#include <Kernel/Synchronization/Semaphore.hpp>
#include <Kernel/Synchronization/Mutex.hpp>
#include <Kernel/Synchronization/Timer.hpp>
#include <Kernel/IPC/Port.hpp>

namespace Zos::Kernel::Objects::SelfTest {
    namespace {
        inline constexpr AccessMask QueryRight{ 1ULL << 0 };
        inline constexpr AccessMask ModifyRight{ 1ULL << 1 };

        template<ObjectType TypeValue>
        class TestObject final : public Object {
        public:
            inline static constexpr ObjectType ObjectKind{ TypeValue };

            [[nodiscard]] bool Initialize() noexcept {
                return InitializeObject(ObjectKind);
            }
        };

        class LifecycleProbe final : public Object {
        public:
            inline static constexpr ObjectType ObjectKind{ ObjectType::Event };
            [[nodiscard]] bool Initialize() noexcept {
                return InitializeObject(ObjectKind, [](Object& base) noexcept {
                    auto& probe = static_cast<LifecycleProbe&>(base);
                    ++probe.Finalizations;
                    ObjectReference<Object> bad{};
                    if (probe.LifecycleState() != ObjectState::Destroying || probe.ReferenceCount() != 0 ||
                        probe.IsObjectInitialized() || probe.ReleaseOwner() ||
                        ObjectReference<Object>::Acquire(probe, bad) || Architecture::AMD64::InterruptsEnabled())
                        Diagnostics::Fatal("Object", "finalizer permitted resurrection or ran unmasked");
                    if (probe.Table != nullptr && (probe.Table->AcquireAny(probe.LastHandle, QueryRight, bad) != HandleError::InvalidHandle ||
                        probe.Table->ActiveCount() != 0 || !probe.Table->Validate()))
                        Diagnostics::Fatal("Object", "finalizer observed a published final handle");
                });
            }
            Uint64 Finalizations{};
            HandleTable* Table{};
            Handle LastHandle{};
        };

        void Require(bool condition, const char* message) noexcept {
            if (!condition) Diagnostics::Fatal("Object", message);
        }
    }

    void VerifyLifecycle() noexcept {
        HandleTable table{};
        LifecycleProbe object{}, immediate{}, close_all{};
        TestObject<ObjectType::Process> pinned{};
        Handle first{}, second{}, invalid{};
        ObjectReference<LifecycleProbe> held{}, clone{}, denied{};
        ObjectReference<Object> generic{};
        Require(table.Initialize() == HandleError::Success && object.Initialize() &&
            immediate.Initialize() && close_all.Initialize() && pinned.Initialize(), "lifecycle fixture initialization failed");
        Require(!pinned.ReleaseOwner() && pinned.ReferenceCount() == 1, "permanent owner was dropped");
        Require(immediate.ReleaseOwner() && immediate.Finalizations == 1 &&
            immediate.LifecycleState() == ObjectState::Destroyed && !immediate.Initialize() &&
            !immediate.ReleaseOwner(), "owner-only final release failed");

        Require(table.Install(object, QueryRight, first) == HandleError::Success &&
            table.Install(object, QueryRight, second) == HandleError::Success &&
            table.Acquire(first, QueryRight, held) == HandleError::Success &&
            object.LifecycleState() == ObjectState::Published && object.ReferenceCount() == 4,
            "published reference accounting failed");
        Require(object.ReleaseOwner() && object.LifecycleState() == ObjectState::Closing &&
            !object.HasOwner() && object.ReferenceCount() == 3 && !object.ReleaseOwner() &&
            object.Finalizations == 0 && table.Validate(), "owner retirement destroyed a live object");
        Require(table.Install(object, QueryRight, invalid) == HandleError::InvalidObject &&
            !invalid.IsValid() && !ObjectReference<LifecycleProbe>::Acquire(object, denied) &&
            !object.SetSecurityPolicy({}) && object.ReferenceCount() == 3,
            "closing object accepted new publication");
        Require(table.AcquireAny(second, QueryRight, generic) == HandleError::Success &&
            held.Clone(clone) && object.ReferenceCount() == 5, "existing references could not be retained");
        Require(!held.Clone(clone) && object.ReferenceCount() == 5, "busy clone modified ownership");
        generic.Reset();
        Require(table.Close(first) == HandleError::Success && table.Close(first) == HandleError::InvalidHandle &&
            table.Acquire(first, QueryRight, denied) == HandleError::InvalidHandle &&
            table.Close(second) == HandleError::Success && table.Validate() &&
            object.ReferenceCount() == 2 && object.Finalizations == 0, "close invalidated held references");
        ObjectReference<LifecycleProbe> moved{static_cast<ObjectReference<LifecycleProbe>&&>(clone)};
        Require(!clone && moved && object.ReferenceCount() == 2, "move changed reference count");
        held.Reset();
        moved.Reset();
        moved.Reset();
        Require(object.ReferenceCount() == 0 && object.Finalizations == 1 &&
            object.LifecycleState() == ObjectState::Destroyed &&
            !ObjectReference<LifecycleProbe>::Acquire(object, denied), "final strong release failed");

        Handle a{}, b{};
        Require(table.Install(close_all, QueryRight, a) == HandleError::Success &&
            table.Install(close_all, QueryRight, b) == HandleError::Success && close_all.ReleaseOwner() &&
            table.Close(a) == HandleError::Success && close_all.ReferenceCount() == 1 && table.Validate(),
            "closing aliased handles failed");
        close_all.Table = &table;
        close_all.LastHandle = b;
        Require(table.CloseAll() == HandleError::Success && close_all.Finalizations == 1 &&
            table.Validate() && table.ActiveCount() == 0, "close-all with final handle failed");

        using namespace Synchronization;
        Event event{};
        Semaphore semaphore{};
        Mutex mutex{};
        Timer timer{};
        IPC::Port port{};
        Require(event.Initialize(EventResetMode::Manual, true) == SynchronizationError::Success &&
            semaphore.Initialize(1, 2) == SynchronizationError::Success &&
            mutex.Initialize() == SynchronizationError::Success &&
            timer.Initialize() == SynchronizationError::Success && port.Initialize() == IPC::PortError::Success,
            "typed finalizer fixtures failed");
        Require(event.ReleaseOwner() && !event.IsInitialized() && !event.IsSignaled() &&
            semaphore.ReleaseOwner() && !semaphore.IsInitialized() && semaphore.Count() == 0 &&
            mutex.ReleaseOwner() && !mutex.IsInitialized() &&
            timer.ReleaseOwner() && !timer.IsInitialized() &&
            port.ReleaseOwner() && !port.IsInitialized(), "typed object finalization failed");
        Require(event.Initialize(EventResetMode::Manual) != SynchronizationError::Success &&
            port.Initialize() != IPC::PortError::Success, "destroyed identity was resurrected");
        Diagnostics::Write("[zOS/Object] Owner release, closing, and final destruction verified.\n");
    }

    void VerifyFoundation(Processes::Process& subject) noexcept {
        TestObject<ObjectType::Process> process{};
        TestObject<ObjectType::Thread> thread{};
        HandleTable& table = subject.Handles();

        if (!process.Initialize() || !thread.Initialize() || process.Id() == 0 || thread.Id() == 0 ||
            process.Id() == thread.Id() || process.ReferenceCount() != 1 || thread.ReferenceCount() != 1)
            Diagnostics::Fatal("Object", "typed object identity initialization failed");

        if (!process.SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(subject.SecurityToken().Identity(), QueryRight)) ||
            !thread.SetSecurityPolicy(Security::SecurityDescriptor::ForPrincipal(subject.SecurityToken().Identity(), QueryRight)) ||
            table.ActiveCount() != 0 || !table.Validate())
            Diagnostics::Fatal("Handle", "handle table initialization failed");

        Handle first{};
        if (Security::CapabilityAccess::Open(subject, process, QueryRight, first) != HandleError::Success || !first.IsValid() ||
            process.ReferenceCount() != 2 || table.ActiveCount() != 1 || !table.Validate())
            Diagnostics::Fatal("Handle", "handle open/reference accounting failed");

        ObjectReference<TestObject<ObjectType::Process>> process_reference{};
        if (table.Acquire(first, QueryRight, process_reference) != HandleError::Success ||
            !process_reference || process_reference->Id() != process.Id() || process.ReferenceCount() != 3)
            Diagnostics::Fatal("Handle", "typed handle acquisition failed");

        ObjectReference<Object> generic_reference{};
        if (table.AcquireAny(first, QueryRight, generic_reference) != HandleError::Success ||
            !generic_reference || generic_reference->Type() != ObjectType::Process ||
            generic_reference->Id() != process.Id())
            Diagnostics::Fatal("Handle", "generic handle acquisition failed");

        generic_reference.Reset();

        ObjectReference<TestObject<ObjectType::Thread>> wrong_type{};
        if (table.Acquire(first, QueryRight, wrong_type) != HandleError::WrongType)
            Diagnostics::Fatal("Handle", "wrong-type handle acquisition was not rejected");

        ObjectReference<TestObject<ObjectType::Process>> denied{};
        if (table.Acquire(first, ModifyRight, denied) != HandleError::InvalidRights)
            Diagnostics::Fatal("Handle", "handle rights were not enforced");

        process_reference.Reset();

        Handle duplicate{};
        if (Security::CapabilityAccess::Open(subject, process, QueryRight, duplicate) != HandleError::Success ||
            duplicate == first || process.ReferenceCount() != 3)
            Diagnostics::Fatal("Handle", "multiple handles did not preserve object identity");

        const ObjectId shared_id = process.Id();

        if (table.Close(first) != HandleError::Success || process.ReferenceCount() != 2)
            Diagnostics::Fatal("Handle", "handle close/reference release failed");

        ObjectReference<TestObject<ObjectType::Process>> stale{};
        if (table.Acquire(first, QueryRight, stale) != HandleError::InvalidHandle)
            Diagnostics::Fatal("Handle", "closed handle remained valid");

        if (table.Close(duplicate) != HandleError::Success || process.ReferenceCount() != 1)
            Diagnostics::Fatal("Handle", "duplicate handle close failed");

        Handle reused{};
        if (Security::CapabilityAccess::Open(subject, process, QueryRight, reused) != HandleError::Success || reused == first ||
            reused.Slot() != first.Slot() || reused.Generation() == first.Generation() || process.Id() != shared_id)
            Diagnostics::Fatal("Handle", "stale-handle generation protection failed");

        Handle thread_handle{};
        if (Security::CapabilityAccess::Open(subject, thread, QueryRight, thread_handle) != HandleError::Success)
            Diagnostics::Fatal("Handle", "second object handle open failed");

        if (table.CloseAll() != HandleError::Success || table.ActiveCount() != 0 ||
            process.ReferenceCount() != 1 || thread.ReferenceCount() != 1 || !table.Validate())
            Diagnostics::Fatal("Handle", "handle-table close-all accounting failed");

        Diagnostics::Write("[zOS/Object] Typed object identity verified.\n");

        // Seed only the otherwise unreachable generation boundary in a local
        // table; never retire slots in the permanent kernel process table.
        HandleTable retired{};
        Handle final{}, live{}, next{};
        if (retired.Initialize() != HandleError::Success) Diagnostics::Fatal("Handle", "retirement fixture initialization failed");
        retired.m_Entries[0].Generation = ~Uint32{ 0 };
        if (retired.Install(process, QueryRight, final) != HandleError::Success ||
            retired.Install(thread, QueryRight, live) != HandleError::Success ||
            retired.Close(final) != HandleError::Success || !retired.Validate() ||
            retired.Install(process, QueryRight, next) != HandleError::Success || next.Slot() == final.Slot() ||
            retired.CloseAll() != HandleError::Success || !retired.Validate() || retired.ActiveCount() != 0)
            Diagnostics::Fatal("Handle", "retired slot corrupted live-handle cleanup");
        ObjectReference<Object> stale_retired{};
        if (retired.AcquireAny(final, QueryRight, stale_retired) != HandleError::InvalidHandle)
            Diagnostics::Fatal("Handle", "retired handle became valid again");
        for (auto& entry : retired.m_Entries) entry.Generation = 0;
        Handle full{};
        if (!retired.Validate() || retired.Install(process, QueryRight, full) != HandleError::TableFull ||
            retired.CloseAll() != HandleError::Success || full.IsValid())
            Diagnostics::Fatal("Handle", "fully retired table violated its exhaustion contract");
        Diagnostics::Write("[zOS/Handle] Exhausted generations retire safely.\n");
        Diagnostics::Write("[zOS/Handle] Rights and type validation verified.\n");
        Diagnostics::Write("[zOS/Handle] Stale generation rejection verified.\n");
        Diagnostics::Write("[zOS/Handle] Reference lifetime verified.\n");
        VerifyLifecycle();
        Diagnostics::Write("[zOS/Object] Kernel object foundation verified.\n");
    }
}
