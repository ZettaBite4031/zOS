#pragma once

#include <Kernel/Architecture/AMD64/APIC.hpp>
#include <Kernel/Architecture/AMD64/ProcessorLocal.hpp>

#include <Kernel/Time/Clock.hpp>

namespace Zos::Kernel::Time {
    enum class LocalApicTimerInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        ActiveInstanceExists,
        CalibrationFailed,
        InvalidReloadCount,
        TimerConfigurationFailed,
        HandlerRegistrationFailed,
    };

    using TickWork = void(*)(void*) noexcept;

    class LocalApicTimer final {
    public:
        constexpr LocalApicTimer() noexcept = default;

        LocalApicTimer(const LocalApicTimer&) = delete;
        LocalApicTimer& operator=(const LocalApicTimer&) = delete;

        [[nodiscard]] LocalApicTimerInitializationError Initialize(Architecture::AMD64::LocalApic& apic, Architecture::AMD64::InterruptManager& interrupts,
            const MonotonicClock& clock, const Architecture::AMD64::ProcessorLocal& processor) noexcept;

        /*
         * Performs the first controlled STI in zOS, proves repeated timer
         * delivery and centralized LAPIC EOI, then leaves interrupts enabled
         * with the periodic timer running.
         */
        [[nodiscard]] bool EnableAndVerifyInterruptDelivery() noexcept;

        // One permanent, nonblocking publisher invoked in BSP IRQ context.
        // Only bind after initialization with IF clear; context must outlive timer.
        [[nodiscard]] bool BindTickWork(TickWork function, void* context) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] Uint64 FrequencyHz() const noexcept { return m_FrequencyHz; }
        [[nodiscard]] Uint32 ReloadCount() const noexcept { return m_ReloadCount; }
        [[nodiscard]] Uint64 InterruptCount() const noexcept { return m_InterruptCount; }
        [[nodiscard]] Uint64 ObservedRateHz() const noexcept { return m_ObservedRateHz; }
        [[nodiscard]] bool ProcessorLocalObservedInInterrupt() const noexcept { return m_ProcessorLocalObserved; }
        [[nodiscard]] bool UserModeObservedInInterrupt() const noexcept { return m_UserModeObserved; }

        [[nodiscard]] static const char* Describe(LocalApicTimerInitializationError error) noexcept;

    private:
        [[nodiscard]] bool Calibrate() noexcept;

        static void HandleInterrupt(Architecture::AMD64::InterruptContext&) noexcept;

        void Print() const noexcept;

        Architecture::AMD64::LocalApic* m_Apic{};
        const MonotonicClock* m_Clock{};
        const Architecture::AMD64::ProcessorLocal* m_Processor{};

        Uint64 m_FrequencyHz{};
        Uint64 m_ObservedRateHz{};
        Uint32 m_ReloadCount{};

        volatile Uint64 m_InterruptCount{};
        volatile Uint64 m_FirstInterruptNanoseconds{};
        volatile Uint64 m_LastInterruptNanoseconds{};
        volatile bool m_ProcessorLocalObserved{};
        volatile bool m_UserModeObserved{};

        TickWork m_TickWork{};
        void* m_TickWorkContext{};
        bool m_Initialized{};

        static LocalApicTimer* s_ActiveTimer;
    };
}
