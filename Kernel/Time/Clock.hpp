#pragma once

#include <Kernel/Support/Types.hpp>

namespace Zos::Kernel::Architecture::AMD64 { class CpuInfo; }
namespace Zos::Kernel::Platform { class Hpet; }

namespace Zos::Kernel::Time {
    enum class MonotonicClockSource : Uint32 {
        Hpet,
        InvariantTsc,
    };

    enum class MonotonicClockInitializationError : Uint32 {
        Success,
        AlreadyInitialized,
        InvalidDependency,
        NoStableClockSource,
        ClockNotAdvancing,
    };

    class MonotonicClock final {
    public:
        constexpr MonotonicClock() noexcept = default;

        MonotonicClock(const MonotonicClock&) = delete;
        MonotonicClock& operator=(const MonotonicClock&) = delete;

        [[nodiscard]] MonotonicClockInitializationError Initialize(const Architecture::AMD64::CpuInfo& cpu, const Platform::Hpet& hpet) noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] MonotonicClockSource Source() const noexcept { return m_Source; }

        [[nodiscard]] Uint64 FrequencyHz() const noexcept { return m_FrequencyHz; }
        [[nodiscard]] Uint64 Ticks() const noexcept;

        [[nodiscard]] Uint64 Nanoseconds() const noexcept;
        [[nodiscard]] Uint64 Microseconds() const noexcept { return Nanoseconds() / 1'000ULL; }
        [[nodiscard]] Uint64 Milliseconds() const noexcept { return Nanoseconds() / 1'000'000ULL; }

        [[nodiscard]] static const char* SourceName(MonotonicClockSource source) noexcept;
        [[nodiscard]] static const char* Describe(MonotonicClockInitializationError error) noexcept;

    private:
        [[nodiscard]] bool CalibrateInvariantTsc(const Platform::Hpet& hpet, Uint64& frequency_hz) const noexcept;
        [[nodiscard]] Uint64 CurrentTicks() const noexcept;
        [[nodiscard]] Uint64 TscTicksToNanoseconds(Uint64 ticks) const noexcept;

        void Print(const Architecture::AMD64::CpuInfo& cpu, bool tsc_calibration_attempted) const noexcept;

        const Platform::Hpet* m_Hpet{};

        MonotonicClockSource m_Source{ MonotonicClockSource::Hpet };
        Uint64 m_FrequencyHz{};
        Uint64 m_InitialTicks{};

        bool m_Initialized{};
    };
}
