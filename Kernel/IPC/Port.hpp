#pragma once

#include <ABI/IPC.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/Object.hpp>
#include <Kernel/Synchronization/WaitQueue.hpp>

namespace Zos::Kernel::Processes { class Process; }

namespace Zos::Kernel::Scheduling {
    class Scheduler;
}

namespace Zos::Kernel::IPC {
    inline constexpr Objects::AccessMask PortSend{ 1ULL << 0 };
    inline constexpr Objects::AccessMask PortReceive{ 1ULL << 1 };
    inline constexpr Objects::AccessMask PortQuery{ 1ULL << 2 };

    enum class PortError : Uint32 {
        Success,
        AlreadyInitialized,
        NotInitialized,
        InvalidSender,
        ObjectInitializationFailed,
        QueueEmpty,
        QueueFull,
        SchedulerFailure,
        QueueCorrupted,
        Closed,
        Cancelled,
    };

    class Port final : public Objects::Object {
    public:
        inline static constexpr Objects::ObjectType ObjectKind{ Objects::ObjectType::Port };
        inline static constexpr Uint64 Capacity{ 16 };

        constexpr Port() noexcept = default;

        Port(const Port&) = delete;
        Port& operator=(const Port&) = delete;

        [[nodiscard]] PortError Initialize() noexcept;

        [[nodiscard]] PortError Send(const Processes::Process& sender, Uint64 type,
            Uint64 data0, Uint64 data1, Uint64 data2, Uint64 data3,
            Scheduling::Scheduler& scheduler) noexcept;

        [[nodiscard]] PortError Receive(Scheduling::Scheduler& scheduler, ABI::IpcMessage& output) noexcept;
        [[nodiscard]] PortError TryReceive(ABI::IpcMessage& output) noexcept;

        // Abortive endpoint close: discard the queue and wake all receivers.
        // Closing is independent from releasing the owner's reference.
        [[nodiscard]] PortError Close(Scheduling::Scheduler& scheduler) noexcept;
        [[nodiscard]] bool IsClosed() const noexcept { return m_Closed; }

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 MessageCount() const noexcept { return m_Count; }
        [[nodiscard]] Uint64 ReceiverCount() const noexcept { return m_Receivers.Count(); }

        [[nodiscard]] bool Validate() const noexcept;

        [[nodiscard]] static const char* Describe(PortError error) noexcept;

    private:
        [[nodiscard]] PortError DequeueLocked(ABI::IpcMessage& output) noexcept;

        ABI::IpcMessage m_Messages[Capacity]{};

        Synchronization::WaitQueue m_Receivers{};

        Uint64 m_Head{};
        Uint64 m_Tail{};
        Uint64 m_Count{};

        bool m_Closed{};
        bool m_Initialized{};
    };
}
