#pragma once

#include <ABI/IPC.hpp>
#include <User/Runtime/Handles.hpp>

namespace Zos::User::Runtime {
    [[nodiscard]] ABI::IpcStatus SendMessageStatus(Handle port, unsigned long long type, unsigned long long data0 = 0, unsigned long long data1 = 0, unsigned long long data2 = 0, unsigned long long data3 = 0) noexcept;
    [[nodiscard]] ABI::IpcStatus ReceiveMessageStatus(Handle port, ABI::IpcMessage& message) noexcept;

    [[nodiscard]] bool SendMessage(Handle port, unsigned long long type, unsigned long long data0 = 0, unsigned long long data1 = 0, unsigned long long data2 = 0, unsigned long long data3 = 0) noexcept;

    [[nodiscard]] bool ReceiveMessage(Handle port, ABI::IpcMessage& message) noexcept;
}
