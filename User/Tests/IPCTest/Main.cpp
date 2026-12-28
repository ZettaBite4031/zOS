#include <User/Tests/IPCTest/Contract.hpp>

#include <ABI/IPC.hpp>
#include <ABI/Memory.hpp>
#include <User/Runtime/Handles.hpp>
#include <User/Runtime/IPC.hpp>
#include <User/Runtime/Process.hpp>
#include <User/Runtime/Sections.hpp>

namespace {
    __attribute__((section(".zos_state"), used))
    volatile Zos::User::IPCTest::State g_State{};
}

int main() noexcept {
    using namespace Zos::User::Runtime;
    namespace Contract = Zos::User::IPCTest;

    const Contract::Role role = static_cast<Contract::Role>(g_State.RoleId);

    const Handle section{ g_State.SectionHandle };
    const Handle send_port{ g_State.SendPortHandle };
    const Handle receive_port{ g_State.ReceivePortHandle };

    if (!section.IsValid() || !send_port.IsValid() || !receive_port.IsValid())
        return 10;

    g_State.ProcessId = GetProcessId();
    void* mapped = MapSection(section, 0, Contract::SharedPageCount, Zos::ABI::MemoryProtection::ReadWrite);
    if (mapped == nullptr) return 11;

    g_State.MappedAddress = reinterpret_cast<Contract::Uint64>(mapped);
    if (!CloseHandle(section)) return 12;

    auto* words = static_cast<volatile Contract::Uint64*>(mapped);
    g_State.Entered = 1;

    if (role == Contract::Role::Server) {
        Zos::ABI::IpcMessage request{};

        g_State.Waiting = 1;

        if (!ReceiveMessage(receive_port, request))
            return 13;

        g_State.Waiting = 0;
        g_State.ReceivedSenderProcessId = request.SenderProcessId;
        g_State.ReceivedType = request.Type;

        if (request.Type != Contract::RequestType || request.Data[0] != 0 ||
            request.Data[1] != 2 * sizeof(Contract::Uint64) ||
            request.Data[2] != Contract::RequestToken ||
            words[0] != Contract::ClientWord0 ||
            words[1] != Contract::ClientWord1)
            return 14;

        words[0] = Contract::ServerWord0;
        words[1] = Contract::ServerWord1;
        g_State.SharedDataVerified = 1;

        if (!SendMessage(send_port, Contract::ReplyType, 0, 2 * sizeof(Contract::Uint64), Contract::ReplyToken, request.SenderProcessId))
            return 15;
    } else if (role == Contract::Role::Client) {
        words[0] = Contract::ClientWord0;
        words[1] = Contract::ClientWord1;
        if (!SendMessage(send_port, Contract::RequestType, 0, 2 * sizeof(Contract::Uint64), Contract::RequestToken, 0))
            return 16;

        Zos::ABI::IpcMessage reply{};
        g_State.Waiting = 1;

        if (!ReceiveMessage(receive_port, reply))
            return 17;

        g_State.Waiting = 0;
        g_State.ReceivedSenderProcessId = reply.SenderProcessId;
        g_State.ReceivedType = reply.Type;

        if (reply.Type != Contract::ReplyType || reply.Data[0] != 0 ||
            reply.Data[1] != 2 * sizeof(Contract::Uint64) ||
            reply.Data[2] != Contract::ReplyToken ||
            reply.Data[3] != g_State.ProcessId ||
            words[0] != Contract::ServerWord0 ||
            words[1] != Contract::ServerWord1)
            return 18;

        g_State.SharedDataVerified = 1;
    } else {
        return 19;
    }

    if (!UnmapView(mapped)) return 20;
    g_State.Completed = 1;
    g_State.Marker = Contract::CompletionMarker;

    return Contract::TestExitStatus;
}
