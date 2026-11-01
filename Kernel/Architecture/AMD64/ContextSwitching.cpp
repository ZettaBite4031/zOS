#include <Kernel/Architecture/AMD64/ContextSwitching.hpp>

extern "C" void ContextEntryTrampoline() noexcept;

__asm__(
    ".pushsection .text.ContextSwitch,\"ax\",@progbits\n"

    ".global SwitchThreadContext\n"
    ".type SwitchThreadContext,@function\n"
    "SwitchThreadContext:\n"
    "    movq %rsp, 0(%rdi)\n"
    "    movq %rbx, 8(%rdi)\n"
    "    movq %rbp, 16(%rdi)\n"
    "    movq %r12, 24(%rdi)\n"
    "    movq %r13, 32(%rdi)\n"
    "    movq %r14, 40(%rdi)\n"
    "    movq %r15, 48(%rdi)\n"
    "    fxsave64 64(%rdi)\n"
    "    fxrstor64 64(%rsi)\n"

    "    movq 8(%rsi), %rbx\n"
    "    movq 16(%rsi), %rbp\n"
    "    movq 24(%rsi), %r12\n"
    "    movq 32(%rsi), %r13\n"
    "    movq 40(%rsi), %r14\n"
    "    movq 48(%rsi), %r15\n"
    "    movq 0(%rsi), %rsp\n"
    "    ret\n"
    ".size SwitchThreadContext, .-SwitchThreadContext\n"

    /*
     * PrepareThreadContext places this three-word startup image on a
     * fresh stack:
     *
     *     initial RSP -> ContextEntryTrampoline
     *                    ContextEntry
     *                    argument
     *
     * SwitchThreadContext's RET consumes the first word. The two POPs
     * below consume the remaining metadata and leave RSP 16-byte aligned
     * immediately before CALL, satisfying the SysV AMD64 ABI.
     */
    ".global ContextEntryTrampoline\n"
    ".type ContextEntryTrampoline,@function\n"
    "ContextEntryTrampoline:\n"
    "    popq %rax\n"
    "    popq %rdi\n"
    "    call *%rax\n"

    /*
     * A context entry is not permitted to return through the synthetic
     * frame. Scheduling::Thread handles normal thread-entry return first;
     * this is a final architectural guard.
     */
    "    ud2\n"
    ".size ContextEntryTrampoline, .-ContextEntryTrampoline\n"

    ".popsection\n"
);

namespace Zos::Kernel::Architecture::AMD64 {
    namespace {
        bool g_ExecutionStateInitialized{};

        void InitializeFxImage(ThreadContext& context) noexcept {
            // All payload/register bytes already zero. Empty x87 stack,
            // masked exceptions, round-to-nearest, default MXCSR.
            context.FxState[0] = 0x7F;
            context.FxState[1] = 0x03;
            context.FxState[24] = 0x80;
            context.FxState[25] = 0x1F;
        }
    }

    bool InitializeExecutionState() noexcept {
        if (g_ExecutionStateInitialized) return false;

        Memory::Uint32 eax{}, ebx{}, ecx{}, edx{};
        __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1), "c"(0));

        constexpr Memory::Uint32 required{ (1U << 24) | (1U << 25) | (1U << 26) };
        if ((edx & required) != required) return false;

        Memory::Uint64 cr0{}, cr4{};
        __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

        cr0 = (cr0 | (1ULL << 1) | (1ULL << 5)) & ~((1ULL << 2) | (1ULL << 3));

        // No per-thread ownership exists yet for these user-visible features:
        // RDPMC permission, FSGSBASE, XSAVE/AVX, Key Locker, PKRU, CET, UINTR.
        constexpr Memory::Uint64 unowned{ (1ULL << 8) | (1ULL << 16) | (1ULL << 18) | (1ULL << 19) |
            (1ULL << 22) | (1ULL << 23) | (1ULL << 25) };

        cr4 = (cr4 | (1ULL << 9) | (1ULL << 10)) & ~unowned;
        __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
        __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");

        Memory::Uint64 actual_cr4{};
        __asm__ volatile("mov %%cr4, %0" : "=r"(actual_cr4));
        if ((actual_cr4 & unowned) != 0) return false;
        
        ThreadContext clean{};
        InitializeFxImage(clean);
        __asm__ volatile("fxrstor64 %0" : : "m"(clean.FxState) : "memory");

        g_ExecutionStateInitialized = true;
        return true;
    }

    bool PrepareThreadContext(ThreadContext& context, const Memory::KernelStack& stack, ContextEntry entry, void* argument) noexcept {
        if (!g_ExecutionStateInitialized || !stack.IsInitialized() || entry == nullptr) return false;

        const Memory::Uint64 bottom = stack.Bottom().Value();
        const Memory::Uint64 top = stack.Top().Value();
        if (bottom == 0 || top <= bottom || (top & 0xFULL) != 0 || top - bottom < 3 * sizeof(Memory::Uint64))
            return false;

        const Memory::Uint64 initial_rsp = top - 3 * sizeof(Memory::Uint64);
        if (!stack.Contains(Memory::VirtualAddress(initial_rsp))) return false;

        auto* startup = reinterpret_cast<Memory::Uint64*>(initial_rsp);

        startup[0] = reinterpret_cast<Memory::Uint64>(&ContextEntryTrampoline);
        startup[1] = reinterpret_cast<Memory::Uint64>(entry);
        startup[2] = reinterpret_cast<Memory::Uint64>(argument);

        context = {};
        context.Rsp = initial_rsp;
        InitializeFxImage(context);

        return true;
    }
}