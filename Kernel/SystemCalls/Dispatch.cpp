#include <Kernel/SystemCalls/Dispatch.hpp>

#include <Kernel/Security/SecuritySystemCalls.hpp>
#include <Kernel/Memory/MemorySystemCalls.hpp>
#include <Kernel/Objects/ObjectSystemCalls.hpp>
#include <Kernel/Processes/Process.hpp>
#include <Kernel/Processes/ProcessSystemCalls.hpp>
#include <Kernel/Scheduling/Scheduler.hpp>
#include <Kernel/Scheduling/ThreadSystemCalls.hpp>
#include <Kernel/Scheduling/Thread.hpp>
#include <Kernel/Synchronization/SynchronizationSystemCalls.hpp>
#include <Kernel/IPC/IpcSystemCalls.hpp>

namespace Zos::Kernel::SystemCalls {
    Memory::Uint64 DispatchNative(const Request& request, Context& context) noexcept {
        if (!context.CurrentProcess.IsInitialized() || context.CurrentProcess.State() != Processes::ProcessState::Active ||
            !context.CurrentThread.IsInitialized() || context.CurrentThread.OwningProcess() != &context.CurrentProcess ||
            !context.CurrentScheduler.IsInitialized() || context.CurrentScheduler.CurrentThread() != &context.CurrentThread)
            return InvalidSystemCallResult;

        switch (static_cast<NativeSystemCall>(request.CallNumber)) {
        case NativeSystemCall::GetProcessId: return Processes::SystemCalls::GetProcessId(context);
        case NativeSystemCall::ExitProcess: Processes::SystemCalls::ExitProcess(context, request.Arguments[0]);

        case NativeSystemCall::OpenCurrentProcess: return Processes::SystemCalls::OpenCurrentProcess(context);
        case NativeSystemCall::OpenCurrentThread: return Scheduling::SystemCalls::OpenCurrentThread(context);
        case NativeSystemCall::CloseHandle: return Objects::SystemCalls::CloseHandle(context, request.Arguments[0]);
        case NativeSystemCall::GetProcessIdFromHandle: return Processes::SystemCalls::GetProcessIdFromHandle(context, request.Arguments[0]);
        case NativeSystemCall::GetThreadIdFromHandle: return Scheduling::SystemCalls::GetThreadIdFromHandle(context, request.Arguments[0]);

        case NativeSystemCall::WaitForObject: return Synchronization::SystemCalls::WaitForObject(context, request.Arguments[0]);
        case NativeSystemCall::SignalEvent: return Synchronization::SystemCalls::SignalEvent(context, request.Arguments[0]);
        case NativeSystemCall::ResetEvent: return Synchronization::SystemCalls::ResetEvent(context, request.Arguments[0]);
        case NativeSystemCall::ReleaseSemaphore: return Synchronization::SystemCalls::ReleaseSemaphore(context, request.Arguments[0], request.Arguments[1]);
        case NativeSystemCall::ReleaseMutex: return Synchronization::SystemCalls::ReleaseMutex(context, request.Arguments[0]);

        case NativeSystemCall::MapSection: return Memory::SystemCalls::MapSection(context, request.Arguments[0], request.Arguments[1], request.Arguments[2], request.Arguments[3]);
        case NativeSystemCall::UnmapView: return Memory::SystemCalls::UnmapView(context, request.Arguments[0]);

        case NativeSystemCall::SendMessage: return IPC::SystemCalls::SendMessage(context, request.Arguments[0], request.Arguments[1], request.Arguments[2], request.Arguments[3], request.Arguments[4], request.Arguments[5]);
        case NativeSystemCall::ReceiveMessage: return IPC::SystemCalls::ReceiveMessage(context, request.Arguments[0], request.Arguments[1]);

        case NativeSystemCall::QueryProcessSecurity: return Security::SystemCalls::QueryProcessSecurity(context, request.Arguments[0], request.Arguments[1]);

        default: return InvalidSystemCallResult;
        }
    }
}
