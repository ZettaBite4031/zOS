#include <User/Services/SystemService/Contract.hpp>

#include <ABI/IPC.hpp>
#include <ABI/Services.hpp>

#include <User/Runtime/Handles.hpp>
#include <User/Runtime/IPC.hpp>

namespace {
    __attribute__((section(".zos_service_bootstrap"), used))
    volatile Zos::ABI::ServiceBootstrap g_Bootstrap{};
}

int main() noexcept {
    using namespace Zos::User::Runtime;

    const Handle supervisor{ g_Bootstrap.SupervisorPort };
    const Handle request_port{ g_Bootstrap.RequestPort };
    const Handle reply_port{ g_Bootstrap.ReplyPort };

    if (g_Bootstrap.Service == Zos::ABI::InvalidServiceId ||
        !supervisor.IsValid() || !request_port.IsValid() ||
        !reply_port.IsValid()) return 10;
    if (!SendMessage(supervisor, Zos::ABI::ServiceReadyMessage, g_Bootstrap.Service))
        return 11;

    for (;;) {
        Zos::ABI::IpcMessage request{};
        const auto received = ReceiveMessageStatus(request_port, request);
        if (received == Zos::ABI::IpcStatus::Closed) return 0;
        if (received != Zos::ABI::IpcStatus::Success) return 13;
        if (request.Type != Zos::User::SystemService::ProbeRequest)
            continue;

        if ((g_Bootstrap.StartupData & Zos::User::SystemService::FailureProbe) != 0) {
            const unsigned long long address{ 0 };
            const unsigned long long value{ 0x5352564641494C32ULL };
            __asm__ volatile("movq %0, (%1)" : : "r"(value), "r"(address) : "memory");
            return 12;
        }

        const unsigned long long transformed = request.Data[0] ^ Zos::User::SystemService::TransformMask;
        const auto sent = SendMessageStatus(reply_port, Zos::User::SystemService::ProbeReply, transformed, request.SenderProcessId, g_Bootstrap.Service, request.Data[1]);
        if (sent == Zos::ABI::IpcStatus::Closed) return 0;
        if (sent != Zos::ABI::IpcStatus::Success) return 14;
    }
}
