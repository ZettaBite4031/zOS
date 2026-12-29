#include <Kernel/IPC/Port.hpp>
#include <Kernel/Processes/Process.hpp>

#include <Kernel/Architecture/AMD64/Instructions.hpp>
#include <Kernel/Diagnostics/Diagnostics.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Scheduling/Thread.hpp>

namespace Zos::Kernel::IPC {
    PortError Port::Initialize() noexcept {
        if (m_Initialized) return PortError::AlreadyInitialized;
        if (!InitializeObject(ObjectKind, [](Objects::Object& base) noexcept {
            auto& object = static_cast<Port&>(base);
            if (!object.m_Receivers.IsEmpty() || !object.m_Receivers.Validate())
                Diagnostics::Fatal("Port", "final destruction with live subsystem links");
            for (auto& message : object.m_Messages) message = {};
            object.m_Head = object.m_Tail = object.m_Count = 0;
            object.m_Initialized = false;
        })) return PortError::ObjectInitializationFailed;

        m_Head = 0;
        m_Tail = 0;
        m_Count = 0;

        m_Initialized = true;
        return PortError::Success;
    }

    PortError Port::Send(const Processes::Process& sender, Uint64 type,
        Uint64 data0, Uint64 data1, Uint64 data2, Uint64 data3,
        Scheduling::Scheduler& scheduler) noexcept {
        if (!m_Initialized) return PortError::NotInitialized;
        if (!sender.IsInitialized() || sender.State() != Processes::ProcessState::Active || !sender.SecurityToken().IsValid())
            return PortError::InvalidSender;

        Architecture::AMD64::ScopedInterruptDisable guard{};


        if (m_Closed) return PortError::Closed;
        if (m_Count >= Capacity)
            return PortError::QueueFull;

        const Uint64 insertion_index = m_Tail;
        m_Messages[insertion_index] = ABI::IpcMessage{
            .SenderProcessId = sender.Id(),
            .Type = type,
            .Data = {
                data0, data1, data2, data3
            },
            .SenderInstanceId = sender.SecurityToken().InstanceId(),
            .SenderPrincipalKind = sender.SecurityToken().Identity().Kind,
            .SenderPrincipalId = sender.SecurityToken().Identity().Id,
        };

        m_Tail = (m_Tail + 1) % Capacity;
        m_Count++;

        Scheduling::Thread* woken{};
        const Synchronization::SynchronizationError wake_error = m_Receivers.WakeOne(scheduler, woken);
        if (wake_error != Synchronization::SynchronizationError::Success) {
            /*
             * Interrupts remain disabled and no other execution can observe
             * this publication on the current BSP. Roll the queue mutation
             * back if the wait-queue handoff failed.
             */
            m_Tail = insertion_index;
            m_Messages[insertion_index] = {};
            if (m_Count == 0) return PortError::QueueCorrupted;
            m_Count--;
            return PortError::SchedulerFailure;
        }
        return PortError::Success;
    }

    PortError Port::Receive(Scheduling::Scheduler& scheduler, ABI::IpcMessage& output) noexcept {
        if (!m_Initialized) return PortError::NotInitialized;

        Architecture::AMD64::ScopedInterruptDisable guard{};
        Objects::ObjectReference<Objects::Object> operation{};
        if (!Pin(operation)) return PortError::NotInitialized;

        while (!m_Closed && m_Count == 0) {
            const auto wait_error = m_Receivers.BlockCurrent(scheduler);
            if (wait_error == Synchronization::SynchronizationError::Cancelled) return PortError::Cancelled;
            if (wait_error == Synchronization::SynchronizationError::Closed) return PortError::Closed;
            if (wait_error != Synchronization::SynchronizationError::Success) return PortError::SchedulerFailure;
        }
        if (m_Closed) return PortError::Closed;
        return DequeueLocked(output);
    }

    PortError Port::TryReceive(ABI::IpcMessage& output) noexcept {
        if (!m_Initialized) return PortError::NotInitialized;
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (m_Closed) return PortError::Closed;
        return DequeueLocked(output);
    }

    PortError Port::Close(Scheduling::Scheduler& scheduler) noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized) return PortError::NotInitialized;
        if (!scheduler.IsLocal()) return PortError::SchedulerFailure;
        if (m_Closed) return PortError::Success;
        Uint64 woken{};
        if (m_Receivers.WakeAll(scheduler, woken, Synchronization::SynchronizationError::Closed) != Synchronization::SynchronizationError::Success)
            Diagnostics::Fatal("Port", "could not close receiver queue");
        for (auto& message : m_Messages) message = {};
        m_Head = m_Tail = m_Count = 0;
        m_Closed = true;
        return PortError::Success;
    }

    bool Port::Validate() const noexcept {
        Architecture::AMD64::ScopedInterruptDisable guard{};
        if (!m_Initialized || !IsObjectInitialized() || Type() != ObjectKind ||
            m_Head >= Capacity || m_Tail >= Capacity || m_Count > Capacity)
            return false;

        if (!m_Receivers.Validate() || (m_Closed && (m_Count != 0 || !m_Receivers.IsEmpty()))) return false;
        if (m_Count == 0 && m_Head != m_Tail) return false;
        if (m_Count == Capacity && m_Head != m_Tail) return false;
        if (m_Count != 0 && m_Count != Capacity && m_Head == m_Tail)
            return false;

        return true;
    }

    PortError Port::DequeueLocked(ABI::IpcMessage& output) noexcept {
        if (m_Count == 0) return PortError::QueueEmpty;
        if (m_Head >= Capacity || m_Count > Capacity) return PortError::QueueCorrupted;

        output = m_Messages[m_Head];
        m_Messages[m_Head] = {};
        m_Head = (m_Head + 1) % Capacity;

        m_Count--;
        return PortError::Success;
    }

    const char* Port::Describe(PortError error) noexcept {
        switch (error) {
        case PortError::Success: return "success";
        case PortError::AlreadyInitialized: return "IPC port is already initialized";
        case PortError::NotInitialized: return "IPC port is not initialized";
        case PortError::InvalidSender: return "IPC sender has no valid process identity";
        case PortError::ObjectInitializationFailed: return "failed to initialize IPC port object identity";
        case PortError::QueueEmpty: return "IPC port message queue is empty";
        case PortError::QueueFull: return "IPC port message queue is full";
        case PortError::SchedulerFailure: return "IPC port failed to block or wake a receiver";
        case PortError::Closed: return "IPC endpoint is closed";
        case PortError::Cancelled: return "IPC receive was cancelled";
        case PortError::QueueCorrupted: return "IPC port queue state is corrupt";
        default: return "unknown IPC port error";
        }
    }
}
