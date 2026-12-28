#pragma once

// Host-only substitute for local IF control. The scheduler and wait queue
// are compiled unchanged; this header is never in an OS image include path.
namespace Zos::Kernel::Architecture::AMD64 {
    inline bool HostInterruptsEnabled{};
    [[nodiscard]] inline bool InterruptsEnabled() noexcept { return HostInterruptsEnabled; }

    class ScopedInterruptDisable final {
    public:
        ScopedInterruptDisable() noexcept : m_WasEnabled(HostInterruptsEnabled) { HostInterruptsEnabled = false; }
        ScopedInterruptDisable(const ScopedInterruptDisable&) = delete;
        ScopedInterruptDisable& operator=(const ScopedInterruptDisable&) = delete;
        ~ScopedInterruptDisable() noexcept { HostInterruptsEnabled = m_WasEnabled; }
    private:
        bool m_WasEnabled{};
    };
}
