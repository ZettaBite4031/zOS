#include <Kernel/IPC/IpcSystemCalls.hpp>

#include <ABI/IPC.hpp>
#include <ABI/SystemCalls.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Memory/UserCopy.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/SystemCalls/Dispatch.hpp>

namespace Zos::Kernel::IPC::SystemCalls {
    namespace {
        Uint64 Result(PortError error) noexcept {
            switch (error) {
            case PortError::Success: return static_cast<Uint64>(ABI::IpcStatus::Success);
            case PortError::Closed: return static_cast<Uint64>(ABI::IpcStatus::Closed);
            case PortError::Cancelled: return static_cast<Uint64>(ABI::IpcStatus::Cancelled);
            default: return ABI::InvalidSystemCallResult;
            }
        }
    }

    Uint64 SendMessage(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 type,
        Uint64 data0, Uint64 data1, Uint64 data2, Uint64 data3) noexcept {
        Objects::ObjectReference<Port> port{};

        const Objects::HandleError handle_error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), PortSend, port);
        if (handle_error != Objects::HandleError::Success) return ABI::InvalidSystemCallResult;

        const PortError error = port->Send(context.CurrentProcess, type, data0, data1, data2, data3, context.CurrentScheduler);
        return Result(error);
    }

    Uint64 ReceiveMessage(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle, Uint64 raw_output) noexcept {
        const Memory::VirtualAddress output_address{ raw_output };
        if (Memory::ValidateUserWrite(context.CurrentProcess, output_address, sizeof(ABI::IpcMessage)) != Memory::UserCopyError::Success)
            return ABI::InvalidSystemCallResult;

        Objects::ObjectReference<Port> port{};
        const Objects::HandleError handle_error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), PortReceive, port);
        if (handle_error != Objects::HandleError::Success) return ABI::InvalidSystemCallResult;

        ABI::IpcMessage message{};
        const PortError receive_error = port->Receive(context.CurrentScheduler, message);
        if (receive_error != PortError::Success) return Result(receive_error);

        const Memory::UserCopyError copy_error = Memory::CopyToUser(context.CurrentProcess, output_address, &message, sizeof(message));
        return copy_error == Memory::UserCopyError::Success ? 0 : ABI::InvalidSystemCallResult;
    }
}
