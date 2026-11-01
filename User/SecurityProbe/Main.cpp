#include <User/SecurityProbe/Contract.hpp>

#include <ABI/Memory.hpp>
#include <ABI/Security.hpp>
#include <ABI/SystemCalls.hpp>
#include <User/Runtime/Handles.hpp>
#include <User/Runtime/IPC.hpp>
#include <User/Runtime/Process.hpp>
#include <User/Runtime/Security.hpp>
#include <User/Runtime/Sections.hpp>
#include <User/Runtime/Synchronization.hpp>

namespace {
    namespace Contract = Zos::User::SecurityProbe;
    using Uint64 = Contract::Uint64;
    using Call = Zos::ABI::NativeSystemCall;

    __attribute__((section(".zos_state"), used)) 
    volatile Contract::State g_State{};

    // Deliberately bypass runtime wrappers, as hostile code may do.
    [[nodiscard]] Uint64 Raw(Uint64 number, Uint64 a0 = 0, Uint64 a1 = 0, Uint64 a2 = 0, Uint64 a3 = 0, Uint64 a4 = 0, Uint64 a5 = 0) noexcept {
        register Uint64 result __asm__("rax") = number;
        register Uint64 fourth __asm__("r10") = a3;
        register Uint64 fifth __asm__("r8") = a4;
        register Uint64 sixth __asm__("r9") = a5;
        __asm__ volatile("syscall" : "+a"(result) : "D"(a0), "S"(a1), "d"(a2), "r"(fourth), "r"(fifth), "r"(sixth) : "rcx", "r11", "cc", "memory");
        return result;
    }
    [[nodiscard]] Uint64 Raw(Call number, Uint64 a0 = 0, Uint64 a1 = 0, Uint64 a2 = 0, Uint64 a3 = 0) noexcept {
        return Raw(static_cast<Uint64>(number), a0, a1, a2, a3);
    }

    [[nodiscard]] bool FloatingRoundTrip() noexcept {
        const Uint64 seed = g_State.FloatingSeed;
        const Uint64 vector[2]{ seed, ~seed };
        const unsigned short control = seed == 0x12345 ? 0x077F : 0x0B7F;
        const unsigned int mxcsr = seed == 0x12345 ? 0x3F80 : 0x5F80;
        unsigned short observed_control{};
        unsigned int observed_mxcsr{};
        // No ABI calls occur while the patterns are live. Timer-driven
        // preemption must preserve the full vector, x87 stack and controls.
        __asm__ volatile(
            "movdqu %6, %%xmm15\n"
            "fildq %5\n"
            "fldcw %7\n"
            "ldmxcsr %8\n"
            "movq $1, %4\n"
            "1: cmpq $0, %9\n"
            "je 1b\n"
            "movdqu %%xmm15, %0\n"
            "fistpq %1\n"
            "fnstcw %2\n"
            "stmxcsr %3\n"
            : "=m"(g_State.FloatingVector), "=m"(g_State.FloatingInteger), "=m"(observed_control),
              "=m"(observed_mxcsr), "=m"(g_State.FloatingReady)
            : "m"(seed), "m"(vector), "m"(control), "m"(mxcsr), "m"(g_State.FloatingResume)
            : "xmm15", "st", "memory", "cc"
        );
        
        return g_State.FloatingVector[0] == seed && g_State.FloatingVector[1] == ~seed &&
            g_State.FloatingInteger == seed && observed_control == control && observed_mxcsr == mxcsr;
    }
}

int main() noexcept {
    using namespace Zos::User::Runtime;
    constexpr Uint64 failure = Zos::ABI::InvalidSystemCallResult;
    const bool service = g_State.Bootstrap.Service != 0;

    if (g_State.ProbeMode == Contract::Mode::DivideFault) {
        __asm__ volatile("movq $1, %%rax; xorq %%rdx, %%rdx; xorq %%rcx, %%rcx; divq %%rcx" ::: "rax", "rdx", "rcx", "cc");
        return 22;
    }
    if (g_State.ProbeMode == Contract::Mode::AvxFault) {
        __asm__ volatile(".byte 0xC5, 0xF8, 0x77" ::: "memory"); // VZEROUPPER: OSXSAVE is disabled.
        return 23;
    }
    if (g_State.ProbeMode == Contract::Mode::ProtectionKeyFault) {
        __asm__ volatile("xor %%eax, %%eax; xor %%ecx, %%ecx; xor %%edx, %%edx; .byte 0x0F, 0x01, 0xEF"
            ::: "rax", "rcx", "rdx", "cc", "memory"); // WRPKRU: CR4.PKE is disabled.
        return 23;
    }
    if (g_State.ProbeMode == Contract::Mode::FloatingPeer) {
        if (!FloatingRoundTrip()) return 24;
        g_State.Passed = 1;
        g_State.Marker = Contract::CompletionMarker;
        return Contract::TestExitStatus;
    }

    Zos::ABI::SecuritySnapshot snapshot{};
    if (!QueryProcessSecurity(snapshot) || snapshot.Version != Zos::ABI::SecuritySnapshotVersion ||
        snapshot.ProcessInstanceId == 0 || snapshot.PrincipalId == 0 || snapshot.Privileges != 0 ||
        snapshot.Kind != (service ? Zos::ABI::PrincipalKind::Service : Zos::ABI::PrincipalKind::Application) ||
        snapshot.Reserved[0] != 0 || snapshot.Reserved[1] != 0 || snapshot.Reserved[2] != 0) return 1;

    if ((service && snapshot.PrincipalId != g_State.Bootstrap.Service) ||
        (!service && snapshot.PrincipalId != snapshot.ProcessInstanceId)) return 2;

    g_State.ObservedKind = static_cast<Uint64>(snapshot.Kind);
    g_State.ObservedPrincipal = snapshot.PrincipalId;
    g_State.ObservedInstance = snapshot.ProcessInstanceId;
    g_State.ObservedPrivileges = snapshot.Privileges;

    // Editing the exported copy has no effect on the installed token.
    snapshot.Kind = Zos::ABI::PrincipalKind::Kernel;
    snapshot.Privileges = ~Uint64{ 0 };
    if (!QueryProcessSecurity(snapshot) || snapshot.Privileges != 0 || snapshot.Kind == Zos::ABI::PrincipalKind::Kernel) return 3;

    const Uint64 query = static_cast<Uint64>(Call::QueryProcessSecurity);
    auto* tail = reinterpret_cast<volatile Uint64*>(Contract::StateAddress + 4096 - 32);
    constexpr Uint64 sentinel{ 0xDEADBEEF55AA55AAULL };
    for (Uint64 i = 0; i < 4; ++i) tail[i] = sentinel;

    const Uint64 bad_outputs[]{ 0, 0x0000800000000000ULL, 0xFFFF800000000000ULL,
        ~Uint64{ 15 }, 0x40000000ULL, Contract::StateAddress + 4096 - 32 };

    for (const auto address : bad_outputs)
        if (Raw(query, address, sizeof(snapshot)) != failure) 
            return 4;
    
    for (Uint64 i = 0; i < 4; ++i) 
        if (tail[i] != sentinel) 
            return 25;
    
    if (Raw(query, reinterpret_cast<Uint64>(&snapshot), sizeof(snapshot) - 1) != failure ||
        Raw(query, reinterpret_cast<Uint64>(&snapshot), ~Uint64{ 0 }) != failure ||
        Raw(~Uint64{ 0 }, Zos::ABI::KnownPrivileges) != failure)
        return 5;

    Zos::ABI::IpcMessage message{};
    if (Raw(Call::SendMessage, 0) != failure || Raw(Call::ReceiveMessage, ~Uint64{ 0 }, reinterpret_cast<Uint64>(&message)) != failure)
        return 6;

    const Handle self = OpenCurrentProcess();
    if (!self.IsValid() || Raw(Call::SendMessage, self.Value()) != failure || !CloseHandle(self) ||
        GetProcessId(self) != InvalidProcessId) return 7;

    if (service) {
        const Handle supervisor{ g_State.Bootstrap.SupervisorPort };
        const Handle request{ g_State.Bootstrap.RequestPort };
        const Handle reply{ g_State.Bootstrap.ReplyPort };
        if (!SendMessage(supervisor, Zos::ABI::ServiceReadyMessage, g_State.Bootstrap.Service) ||
            Raw(Call::ReceiveMessage, supervisor.Value(), reinterpret_cast<Uint64>(&message)) != failure ||
            Raw(Call::SendMessage, request.Value(), 99) != failure ||
            Raw(Call::ReceiveMessage, reply.Value(), reinterpret_cast<Uint64>(&message)) != failure) 
            return 8;

        // A service can lie in payloads, but cannot choose stamped identity.
        if (!SendMessage(supervisor, Zos::ABI::ServiceReadyMessage, 1)) 
            return 9;

        for (Uint64 i = 0; i < 32; ++i)
            (void)SendMessage(supervisor, 0xBAD, Contract::SpoofedIdentity);

    } else {
        const Handle send_only{ g_State.SendOnlyPort };
        if (Raw(Call::ReceiveMessage, send_only.Value(), reinterpret_cast<Uint64>(&message)) != failure ||
            Raw(Call::MapSection, g_State.ReadOnlySection, 0, 1, static_cast<Uint64>(Zos::ABI::MemoryProtection::ReadWrite)) != 0 ||
            Raw(Call::MapSection, g_State.ReadOnlySection, 0, 1, ~Uint64{ 0 }) != 0 ||
            !SendMessage(send_only, Contract::MessageType, Contract::SpoofedIdentity, Zos::ABI::ManageServices)) 
            return 10;

        void* views[Zos::ABI::MaximumSectionViews]{};
        const Handle section{ g_State.ReadOnlySection };
        for (Uint64 i = 0; i < Zos::ABI::MaximumSectionViews; ++i) {
            views[i] = MapSection(section, 0, 1, Zos::ABI::MemoryProtection::Read);
            if (views[i] == nullptr) 
                return 15;
        }

        if (MapSection(section, 0, 1, Zos::ABI::MemoryProtection::Read) != nullptr) 
            return 16;
        
        g_State.PeakViews = Zos::ABI::MaximumSectionViews;
        for (auto* view : views) 
            if (!UnmapView(view)) 
                return 17;

        constexpr Uint64 pages_per_view{ 128 };
        constexpr Uint64 page_views{ Zos::ABI::MaximumSectionMappedPages / pages_per_view };
        static_assert(page_views < Zos::ABI::MaximumSectionViews);

        for (Uint64 i = 0; i < page_views; ++i) {
            views[i] = MapSection(section, 0, pages_per_view, Zos::ABI::MemoryProtection::Read);
            if (views[i] == nullptr) 
                return 18;
        }

        if (MapSection(section, 0, 1, Zos::ABI::MemoryProtection::Read) != nullptr) 
            return 19;

        g_State.PageBudgetRejected = 1;
        for (Uint64 i = 0; i < page_views; ++i) 
            if (!UnmapView(views[i])) 
                return 20;

        // Leave one live view to exercise process-exit quota/reference cleanup.
        if (MapSection(section, 0, 1, Zos::ABI::MemoryProtection::Read) == nullptr) 
            return 21;
    }

    // Exhaustion is an ordinary failure; every successful open is closed.
    Handle handles[64]{};
    Uint64 count{};
    while (count < 64) {
        const Handle handle = OpenCurrentProcess();
        if (!handle.IsValid()) break;
        handles[count++] = handle;
    }

    if (count == 0 || count == 64 || OpenCurrentProcess().IsValid()) 
        return 11;

    g_State.OpenedHandles = count;
    const Handle stale = handles[0];
    for (Uint64 i = 0; i < count; ++i)
        if (!CloseHandle(handles[i])) 
            return 12;

    if (GetProcessId(stale) != InvalidProcessId || CloseHandle(stale)) 
        return 13;

    if (g_State.ExitGate != 0) {
        if (!FloatingRoundTrip()) 
            return 24;

        g_State.Waiting = 1;
        if (!WaitForObject(Handle(g_State.ExitGate))) 
            return 14;
    }
    
    g_State.Passed = 1;
    g_State.Marker = Contract::CompletionMarker;
    return Contract::TestExitStatus;
}