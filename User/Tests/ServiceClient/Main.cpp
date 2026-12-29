#include <User/Services/SystemService/Contract.hpp>

#include <User/Tests/ServiceClient/Contract.hpp>

#include <ABI/IPC.hpp>
#include <ABI/Services.hpp>
#include <User/Runtime/Handles.hpp>
#include <User/Runtime/IPC.hpp>
#include <User/Runtime/Process.hpp>

namespace {
    __attribute__((section(".zos_state"), used))
    volatile Zos::User::ServiceClient::State g_State{};
}

int main() noexcept {
    using namespace Zos::User::Runtime;
    namespace Contract = Zos::User::ServiceClient;

    const Handle request_port{ g_State.RequestPortHandle };
    const Handle reply_port{ g_State.ReplyPortHandle };

    if (!request_port.IsValid() || !reply_port.IsValid() ||
        g_State.ExpectedServiceId == 0 || g_State.ExpectedServiceProcessId == 0)
        return 10;

    g_State.ProcessId = GetProcessId();
    if (!SendMessage(request_port, Zos::User::SystemService::ProbeRequest, Contract::ProbeValue, Contract::ProbeTag))
        return 11;

    Zos::ABI::IpcMessage reply{};
    if (g_State.ExpectClosure != 0) {
        reply.Type = Contract::ProbeTag;
        if (ReceiveMessageStatus(reply_port, reply) != Zos::ABI::IpcStatus::Closed ||
            reply.Type != Contract::ProbeTag ||
            SendMessageStatus(request_port, Zos::User::SystemService::ProbeRequest) != Zos::ABI::IpcStatus::Closed ||
            ReceiveMessageStatus(reply_port, reply) != Zos::ABI::IpcStatus::Closed)
            return 15;
        g_State.ClosureObserved = 1;
        g_State.Completed = 1;
        g_State.Marker = Contract::CompletionMarker;
        return Contract::TestExitStatus;
    }
    if (!ReceiveMessage(reply_port, reply)) return 12;

    g_State.ReplySenderProcessId = reply.SenderProcessId;
    g_State.Result = reply.Data[0];
    g_State.EchoedTag = reply.Data[3];

    if (reply.Type != Zos::User::SystemService::ProbeReply ||
        reply.SenderProcessId != g_State.ExpectedServiceProcessId ||
        reply.Data[0] != (Contract::ProbeValue ^ Zos::User::SystemService::TransformMask) ||
        reply.Data[1] != g_State.ProcessId || reply.Data[2] != g_State.ExpectedServiceId ||
        reply.Data[3] != Contract::ProbeTag)
        return 13;

    g_State.Completed = 1;
    g_State.Marker = Contract::CompletionMarker;

    return Contract::TestExitStatus;
}
