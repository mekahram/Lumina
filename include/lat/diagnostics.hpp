// Snapshot for reporting outside the measured region.
#pragma once
#include "cpu.hpp"
#include "overhead.hpp"
#include <cstdio>
#include <optional>
#if defined(LAT_PLATFORM_LINUX)
#include <sys/resource.h>
#endif

#if defined(LAT_CLOCK_X86) && !defined(_MSC_VER) && __has_include(<cpuid.h>)
#include <cpuid.h>
#define LAT_DIAGNOSTICS_CPUID 1
#endif

namespace lat {
struct ClockCapabilities {
    std::optional<bool> invariant_tsc;
    std::optional<bool> rdtscp;
};

/// Can be queried before using the native clock. Empty flags mean unknown.
inline ClockCapabilities clock_capabilities() noexcept {
    ClockCapabilities caps;
#if defined(LAT_CLOCK_X86) && (defined(_MSC_VER) || defined(LAT_DIAGNOSTICS_CPUID))
    const auto edx = [](unsigned leaf) -> unsigned {
#if defined(_MSC_VER)
        int regs[4];
        __cpuid(regs, static_cast<int>(leaf));
        return static_cast<unsigned>(regs[3]);
#else
        unsigned a, b, c, d;
        __cpuid(leaf, a, b, c, d);
        return d;
#endif
    };
#if defined(_MSC_VER)
    int regs[4];
    __cpuid(regs, static_cast<int>(0x80000000u));
    const auto highest = static_cast<unsigned>(regs[0]);
#else
    const auto highest = __get_cpuid_max(0x80000000u, nullptr);
#endif
    if (highest >= 0x80000001u) caps.rdtscp = (edx(0x80000001u) & (1u << 27)) != 0;
    if (highest >= 0x80000007u) caps.invariant_tsc = (edx(0x80000007u) & (1u << 8)) != 0;
#endif
    return caps;
}

struct ClockDiagnostics {
    const char* source = Clock::name;
    int cpu = -1;
    int pinned_cpu = -1;
    double tick_ns = 0;
    double clock_ghz = 0;
    double overhead_ns = 0;
    std::optional<double> calibration_spread_pct;
    std::optional<unsigned long long> scaling_cur_khz;
    ClockCapabilities capabilities;
};

namespace detail {
inline std::optional<std::uint64_t> thread_switches() noexcept {
#if defined(LAT_PLATFORM_LINUX) && defined(RUSAGE_THREAD)
    struct rusage usage {};
    if (getrusage(RUSAGE_THREAD, &usage) == 0 && usage.ru_nvcsw >= 0 && usage.ru_nivcsw >= 0)
        return static_cast<std::uint64_t>(usage.ru_nvcsw) + usage.ru_nivcsw;
#endif
    return {};
}

// Linux CPUFreq reports a policy value which may differ from effective frequency.
inline std::optional<unsigned long long> scaling_frequency(int cpu) noexcept {
#if defined(LAT_PLATFORM_LINUX)
    if (cpu < 0) return {};
    char path[128];
    const char* pattern = "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq";
    std::snprintf(path, sizeof(path), pattern, cpu);
    auto* file = std::fopen(path, "r");
    if (!file) return {};
    unsigned long long khz = 0;
    const auto read = std::fscanf(file, "%llu", &khz);
    std::fclose(file);
    if (read == 1 && khz) return khz;
#else
    (void)cpu;
#endif
    return {};
}
}  // namespace detail

/// Report the timebase separately from the CPU frequency snapshot.
inline ClockDiagnostics clock_diagnostics(const TickConverter& conv, const Overhead& cost) {
    ClockDiagnostics d;
    d.cpu = current_cpu();
    d.tick_ns = conv.to_ns(1.0);
    d.clock_ghz = conv.ghz();
    d.overhead_ns = conv.to_ns(cost.min);
    d.capabilities = clock_capabilities();
    d.scaling_cur_khz = detail::scaling_frequency(d.cpu);
    return d;
}
}  // namespace lat
