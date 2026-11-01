#include <User/Runtime/Handles.hpp>
#include <User/Runtime/Process.hpp>
#include <User/Runtime/Synchronization.hpp>
#include <User/Runtime/Thread.hpp>
#include <User/Runtime/Sections.hpp>

#include <ABI/SystemCalls.hpp>

namespace Zos::User::Runtime {
    namespace {
        using Uint64 = ABI::SystemCallNumber;

        [[nodiscard]] Uint64 Invoke0(ABI::NativeSystemCall call) noexcept {
            register Uint64 result __asm__("rax") = static_cast<Uint64>(call);
            __asm__ volatile("syscall" : "+a"(result) :: "rcx", "r11", "cc", "memory");
            return result;
        }

        [[nodiscard]] Uint64 Invoke1(ABI::NativeSystemCall call, Uint64 arg0) noexcept {
            register Uint64 result __asm__("rax") = static_cast<Uint64>(call);
            register Uint64 first __asm__("rdi") = arg0;
            __asm__ volatile("syscall" : "+a"(result) : "D"(first) : "rcx", "r11", "cc", "memory");
            return result;
        }

        [[nodiscard]] Uint64 Invoke2(ABI::NativeSystemCall call, Uint64 arg0, Uint64 arg1) noexcept {
            register Uint64 result __asm__("rax") = static_cast<Uint64>(call);
            register Uint64 first __asm__("rdi") = arg0;
            register Uint64 second __asm__("rsi") = arg1;
            __asm__ volatile("syscall" : "+a"(result) : "D"(first), "S"(second) : "rcx", "r11", "cc", "memory");
            return result;
        }

        [[maybe_unused]]
        [[nodiscard]] Uint64 Invoke3(ABI::NativeSystemCall call, Uint64 arg0, Uint64 arg1, Uint64 arg2) noexcept {
            register Uint64 result __asm__("rax") = static_cast<Uint64>(call);
            register Uint64 first __asm__("rdi") = arg0;
            register Uint64 second __asm__("rsi") = arg1;
            register Uint64 third __asm__("rdx") = arg2;
            __asm__ volatile("syscall" : "+a"(result) : "D"(first), "S"(second), "d"(third) : "rcx", "r11", "cc", "memory");
            return result;
        }

        [[nodiscard]] Uint64 Invoke4(ABI::NativeSystemCall call, Uint64 arg0, Uint64 arg1, Uint64 arg2, Uint64 arg3) noexcept {
            register Uint64 result __asm__("rax") = static_cast<Uint64>(call);
            register Uint64 first __asm__("rdi") = arg0;
            register Uint64 second __asm__("rsi") = arg1;
            register Uint64 third __asm__("rdx") = arg2;
            register Uint64 fourth __asm__("r10") = arg3;
            __asm__ volatile("syscall" : "+a"(result) : "D"(first), "S"(second), "d"(third), "r"(fourth) : "rcx", "r11", "cc", "memory");
            return result;
        }
    }

    ProcessId GetProcessId() noexcept {
        return Invoke0(ABI::NativeSystemCall::GetProcessId);
    }

    Handle OpenCurrentProcess() noexcept {
        return Handle(Invoke0(ABI::NativeSystemCall::OpenCurrentProcess));
    }

    ProcessId GetProcessId(Handle process) noexcept {
        return Invoke1(ABI::NativeSystemCall::GetProcessIdFromHandle, process.Value());
    }

    Handle OpenCurrentThread() noexcept {
        return Handle(Invoke0(ABI::NativeSystemCall::OpenCurrentThread));
    }

    ThreadId GetThreadId(Handle thread) noexcept {
        return Invoke1(ABI::NativeSystemCall::GetThreadIdFromHandle, thread.Value());
    }

    bool CloseHandle(Handle handle) noexcept {
        return Invoke1(ABI::NativeSystemCall::CloseHandle, handle.Value()) == 0;
    }

    bool WaitForObject(Handle handle) noexcept {
        return Invoke1(ABI::NativeSystemCall::WaitForObject, handle.Value()) == 0;
    }

    bool SignalEvent(Handle event) noexcept {
        return Invoke1(ABI::NativeSystemCall::SignalEvent, event.Value()) == 0;
    }

    bool ResetEvent(Handle event) noexcept {
        return Invoke1(ABI::NativeSystemCall::ResetEvent, event.Value()) == 0;
    }

    bool ReleaseSemaphore(Handle semaphore, unsigned long long count) noexcept {
        return Invoke2(ABI::NativeSystemCall::ReleaseSemaphore, semaphore.Value(), count) == 0;
    }

    bool ReleaseMutex(Handle mutex) noexcept {
        return Invoke1(ABI::NativeSystemCall::ReleaseMutex, mutex.Value()) == 0;
    }

    void* MapSection(Handle section, unsigned long long section_page_offset, unsigned long long page_count, ABI::MemoryProtection protection) noexcept {
        const Uint64 address = Invoke4(ABI::NativeSystemCall::MapSection, section.Value(), section_page_offset, page_count, static_cast<Uint64>(protection));
        return address == ABI::InvalidMappingAddress ? nullptr : reinterpret_cast<void*>(address);
    }

    bool UnmapView(void* base) noexcept {
        if (base == nullptr) return false;
        return Invoke1(ABI::NativeSystemCall::UnmapView, reinterpret_cast<Uint64>(base)) == 0;
    }

    [[noreturn]] void ExitProcess(int status) noexcept {
        const auto encoded = static_cast<Uint64>(static_cast<unsigned int>(status));
        (void)Invoke1(ABI::NativeSystemCall::ExitProcess, encoded);

        __builtin_trap();
        __builtin_unreachable();
    }
}
