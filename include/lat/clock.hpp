// Select x86 TSC, ARM64 virtual counter or steady_clock at compile time.
// Define LAT_FORCE_CHRONO consistently across all translation units to use steady_clock.
#pragma once

#include <chrono>
#include <cmath>
#include <limits>
#include <cstdint>
#include <thread>

#if !defined(LAT_FORCE_CHRONO) && (defined(__x86_64__) || defined(_M_X64))
#define LAT_CLOCK_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
// Native MSVC ARM64 does not accept GNU inline assembly. Use steady_clock there.
#elif !defined(LAT_FORCE_CHRONO) && defined(__aarch64__) && !defined(_MSC_VER)
#define LAT_CLOCK_ARM64 1
#else
#define LAT_CLOCK_CHRONO 1
#endif

namespace lat {

using ticks_t = std::uint64_t;

/// Read raw ticks with ordering barriers around the measured region.
struct Clock {
#if defined(LAT_CLOCK_X86)
    static constexpr const char* name = "x86 rdtsc";

    static inline ticks_t start() noexcept {
        _mm_lfence();
        ticks_t t = __rdtsc();
        _mm_lfence();
        return t;
    }
    static inline ticks_t stop() noexcept {
        unsigned aux;  // Linux encodes CPU information in TSC_AUX.
        ticks_t t = __rdtscp(&aux);
        _mm_lfence();
        return t;
    }
    // Read TSC_AUX at the same instant as the end timestamp.
    static inline ticks_t stop(unsigned& aux) noexcept {
        ticks_t t = __rdtscp(&aux);
        _mm_lfence();
        return t;
    }
    // Estimate the TSC frequency against steady_clock.
    static constexpr bool needs_calibration = true;
    static double known_ticks_per_ns() noexcept { return 0.0; }

#elif defined(LAT_CLOCK_ARM64)
    static constexpr const char* name = "arm64 cntvct_el0";

    // Use newlines between instructions. Apple assemblers can treat a semicolon
    // as a comment and silently discard the counter read.
    static inline ticks_t read() noexcept {
        ticks_t t;
        asm volatile("isb\n\tmrs %0, cntvct_el0\n\tisb" : "=r"(t)::"memory");
        return t;
    }
    static inline ticks_t start() noexcept { return read(); }
    static inline ticks_t stop() noexcept { return read(); }
    static inline ticks_t stop(unsigned& aux) noexcept {
        aux = 0;
        return read();
    }

    // CNTFRQ_EL0 reports ticks per second. Some ARM timers have coarse resolution.
    static constexpr bool needs_calibration = false;
    static double known_ticks_per_ns() noexcept {
        ticks_t f;
        asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
        return static_cast<double>(f) / 1e9;
    }

#else
    static constexpr const char* name = "std::chrono::steady_clock";

    static inline ticks_t now() noexcept {
        auto d = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<ticks_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(d).count());
    }
    static inline ticks_t start() noexcept { return now(); }
    static inline ticks_t stop() noexcept { return now(); }
    static inline ticks_t stop(unsigned& aux) noexcept {
        aux = 0;
        return now();
    }

    static constexpr bool needs_calibration = false;
    static double known_ticks_per_ns() noexcept { return 1.0; }  // tick == ns
#endif
};

/// Convert raw ticks to nanoseconds outside the measured region.
class TickConverter {
public:
    explicit TickConverter(double ticks_per_ns) noexcept
        : ticks_per_ns_(ticks_per_ns > 0.0 && std::isfinite(ticks_per_ns) ? ticks_per_ns : 0.0),
          ns_per_tick_(ticks_per_ns_ > 0.0 ? 1.0 / ticks_per_ns_ : 0.0) {}

    double to_ns(ticks_t ticks) const noexcept { return static_cast<double>(ticks) * ns_per_tick_; }
    double to_ns(double ticks) const noexcept { return ticks * ns_per_tick_; }
    ticks_t from_ns(double ns) const noexcept {
        const double ticks = ns * ticks_per_ns_;
        if (!(ticks > 0.0)) return 0;
        constexpr auto limit = std::numeric_limits<ticks_t>::max();
        return ticks >= static_cast<double>(limit) ? limit : static_cast<ticks_t>(ticks);
    }

    double ticks_per_ns() const noexcept { return ticks_per_ns_; }
    double ghz() const noexcept { return ticks_per_ns_; }  // tick/ns == GHz

private:
    double ticks_per_ns_;
    double ns_per_tick_;
};

/// Frequency range of the calibration trials, in ticks per nanosecond.
struct Calibration {
    TickConverter converter;
    double lowest, highest;
    int trials;
};

inline Calibration calibrate_clock(std::chrono::milliseconds duration, int rounds = 3) {
    if (!Clock::needs_calibration) {
        const auto rate = Clock::known_ticks_per_ns();
        return {TickConverter(rate), rate, rate, 0};
    }

    using sc = std::chrono::steady_clock;
    double results[16];
    if (duration < std::chrono::milliseconds(1)) duration = std::chrono::milliseconds(1);
    if (rounds < 1) rounds = 1;
    if (rounds > 16) rounds = 16;

    for (int r = 0; r < rounds; ++r) {
        auto t0 = sc::now();
        ticks_t c0 = Clock::start();
        // Spin to avoid a sleep and wakeup during the calibration interval.
        while (sc::now() - t0 < duration) {
        }
        auto t1 = sc::now();
        ticks_t c1 = Clock::stop();
        double dns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        double dt = c1 >= c0 ? static_cast<double>(c1 - c0) : 0.0;
        results[r] = dns > 0.0 ? dt / dns : 0.0;
    }
    // Insertion sort the small sample set.
    for (int i = 1; i < rounds; ++i)
        for (int j = i; j > 0 && results[j] < results[j - 1]; --j) {
            double tmp = results[j];
            results[j] = results[j - 1];
            results[j - 1] = tmp;
        }
    return {TickConverter(results[rounds / 2]), results[0], results[rounds - 1], rounds};
}

/// Use the hardware frequency when available, otherwise take the median of up to 16 trials.
inline TickConverter calibrate(std::chrono::milliseconds duration = std::chrono::milliseconds(100),
                               int rounds = 3) {
    return calibrate_clock(duration, rounds).converter;
}

}  // namespace lat
