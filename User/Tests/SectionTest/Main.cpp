#include <User/Tests/SectionTest/Contract.hpp>

#include <ABI/Memory.hpp>
#include <User/Runtime/Handles.hpp>
#include <User/Runtime/Process.hpp>
#include <User/Runtime/Sections.hpp>
#include <User/Runtime/Synchronization.hpp>

namespace {
    __attribute__((section(".zos_state"), used))
    volatile Zos::User::SectionTest::State g_State{};
}

int main() noexcept {
    using namespace Zos::User::Runtime;
    namespace Contract = Zos::User::SectionTest;
    namespace ABI = Zos::ABI;

    const Contract::Role role = static_cast<Contract::Role>(g_State.RoleId);
    const Handle section{ g_State.SectionHandle };
    if (!section.IsValid()) return 10;

    g_State.ProcessId = GetProcessId();
    if (role == Contract::Role::ProtectionProbe) {
        void* denied = MapSection(section, 0, 1, ABI::MemoryProtection::ReadWrite);
        if (denied != nullptr) return 11;

        g_State.ProtectionRejected = 1;
        void* mapped = MapSection(section, 0, 1, ABI::MemoryProtection::Read);
        if (mapped == nullptr) return 12;

        g_State.MappedAddress = reinterpret_cast<Contract::Uint64>(mapped);
        if (!CloseHandle(section)) return 13;
        g_State.HandleClosed = 1;

        /*
         * Deliberately leave the read-only view mapped.
         * Process termination must clean it up.
         */
        g_State.Completed = 1;
        g_State.Marker = Contract::CompletionMarker;

        return Contract::TestExitStatus;
    }

    void* mapped = MapSection(section, 0, Contract::SharedPageCount, ABI::MemoryProtection::ReadWrite);
    if (mapped == nullptr) return 14;

    g_State.MappedAddress = reinterpret_cast<Contract::Uint64>(mapped);
    if (!CloseHandle(section)) return 15;
    g_State.HandleClosed = 1;

    auto* words = static_cast<volatile Contract::Uint64*>(mapped);
    const Contract::Uint64 second_page_word = Contract::PageSize / sizeof(Contract::Uint64);
    if (role == Contract::Role::Producer) {
        const Handle data_ready{ g_State.FirstEventHandle };
        const Handle reply_ready{ g_State.SecondEventHandle };
        if (!data_ready.IsValid() || !reply_ready.IsValid()) return 16;

        words[0] = Contract::ProducerMagic;
        words[1] = g_State.ProcessId;
        words[second_page_word] = Contract::ProducerSecondPage;

        if (!SignalEvent(data_ready)) return 17;
        if (!WaitForObject(reply_ready)) return 18;

        if (words[2] != Contract::ReplyMagic || words[3] == 0 ||
            words[second_page_word] != Contract::ConsumerSecondPage)
            return 19;

        g_State.SharedDataVerified = 1;
    } else if (role == Contract::Role::Consumer) {
        const Handle data_ready{ g_State.FirstEventHandle };
        const Handle reply_ready{ g_State.SecondEventHandle };
        const Handle exchange_gate{ g_State.ThirdEventHandle };

        if (!data_ready.IsValid() || !reply_ready.IsValid() || !exchange_gate.IsValid())
            return 20;

        if (!WaitForObject(exchange_gate)) return 21;
        if (!WaitForObject(data_ready)) return 22;

        if (words[0] != Contract::ProducerMagic || words[1] == 0 ||
            words[second_page_word] != Contract::ProducerSecondPage)
            return 23;

        words[2] = Contract::ReplyMagic;
        words[3] = g_State.ProcessId;
        words[second_page_word] = Contract::ConsumerSecondPage;
        g_State.SharedDataVerified = 1;
        if (!SignalEvent(reply_ready)) return 24;
    } else {
        return 25;
    }

    if (!UnmapView(mapped)) return 26;

    g_State.Completed = 1;
    g_State.Marker = Contract::CompletionMarker;

    return Contract::TestExitStatus;
}
