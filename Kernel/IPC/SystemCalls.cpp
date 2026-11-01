#include <Kernel/IPC/SystemCalls.hpp>

#include <ABI/IPC.hpp>
#include <ABI/SystemCalls.hpp>
#include <Kernel/IPC/Port.hpp>
#include <Kernel/Memory/UserCopy.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/SystemCalls/SystemCalls.hpp>

namespace Zos::Kernel::IPC::SystemCalls {
    Memory::Uint64 SendMessage(::Zos::Kernel::SystemCalls::Context& context, Memory::Uint64 raw_handle, Memory::Uint64 type,
        Memory::Uint64 data0, Memory::Uint64 data1, Memory::Uint64 data2, Memory::Uint64 data3) noexcept {
        Objects::ObjectReference<Port> port{};

        const Objects::HandleError handle_error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), PortSend, port);
        if (handle_error != Objects::HandleError::Success) return ABI::InvalidSystemCallResult;

        const PortError error = port->Send(context.CurrentProcess.Id(), type, data0, data1, data2, data3, context.CurrentScheduler);
        return error == PortError::Success ? 0 : ABI::InvalidSystemCallResult;
    }

    Memory::Uint64 ReceiveMessage(::Zos::Kernel::SystemCalls::Context& context, Memory::Uint64 raw_handle, Memory::Uint64 raw_output) noexcept {
        const Memory::VirtualAddress output_address{ raw_output };
        if (Memory::ValidateUserWrite(context.CurrentProcess, output_address, sizeof(ABI::IpcMessage)) != Memory::UserCopyError::Success)
            return ABI::InvalidSystemCallResult;

        Objects::ObjectReference<Port> port{};
        const Objects::HandleError handle_error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), PortReceive, port);
        if (handle_error != Objects::HandleError::Success) return ABI::InvalidSystemCallResult;

        ABI::IpcMessage message{};
        const PortError receive_error = port->Receive(context.CurrentScheduler, message);
        if (receive_error != PortError::Success) return ABI::InvalidSystemCallResult;

        const Memory::UserCopyError copy_error = Memory::CopyToUser(context.CurrentProcess, output_address, &message, sizeof(message));
        return copy_error == Memory::UserCopyError::Success ? 0 : ABI::InvalidSystemCallResult;
    }
}
