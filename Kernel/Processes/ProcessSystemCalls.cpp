#include <Kernel/Processes/ProcessSystemCalls.hpp>
#include <Kernel/Security/CapabilityAccess.hpp>

#include <ABI/Handles.hpp>
#include <ABI/SystemCalls.hpp>
#include <Kernel/Objects/Handle.hpp>
#include <Kernel/Objects/HandleTable.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/SystemCalls/Dispatch.hpp>

namespace Zos::Kernel::Processes::SystemCalls {
    Uint64 GetProcessId(::Zos::Kernel::SystemCalls::Context& context) noexcept {
        return context.CurrentProcess.Id();
    }

    Uint64 OpenCurrentProcess(::Zos::Kernel::SystemCalls::Context& context) noexcept {
        Objects::Handle handle{};

        const Objects::HandleError error = Security::CapabilityAccess::Open(context.CurrentProcess, context.CurrentProcess, ProcessQuery, handle );

        return error == Objects::HandleError::Success ? handle.Value() : ABI::InvalidHandleValue;
    }

    Uint64 GetProcessIdFromHandle(::Zos::Kernel::SystemCalls::Context& context, Uint64 raw_handle) noexcept {
        Objects::ObjectReference<Process> process{};

        const Objects::HandleError error = context.CurrentProcess.Handles().Acquire(Objects::Handle::FromValue(raw_handle), ProcessQuery, process);

        return error == Objects::HandleError::Success ? process->Id() : ABI::InvalidSystemCallResult;
    }

    [[noreturn]] void ExitProcess(::Zos::Kernel::SystemCalls::Context&, Uint64 status) noexcept {
        ExitCurrentUserProcess(status);
    }
}
