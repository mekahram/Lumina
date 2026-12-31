// Per-run benchmark diagnostics. No system queries in the timed loop.
#pragma once
#include "histogram.hpp"
#include <optional>

namespace lat {
struct MeasurementQuality {
    std::uint64_t attempted = 0, retained = 0, migrated = 0, discarded = 0;
    bool discard_migrated = false;
    double histogram_max_relative_error = Histogram<>::kMaxRelativeError;
    std::optional<double> calibration_spread_pct;
    std::optional<double> estimated_clock_fraction;
    std::optional<std::uint64_t> context_switches;
    int cpu_before = -1, cpu_after = -1;
    std::optional<unsigned long long> scaling_before_khz, scaling_after_khz;
};

namespace detail {
// One pair of clock reads covers a batch. Correction clamps short samples at zero,
// so reconstructing the raw duration from the corrected mean is approximate.
inline std::optional<double> clock_fraction(const Histogram<>& h, double cost_per_call) {
    if (!h.count()) return {};
    const double total = h.mean() + cost_per_call;
    if (total <= 0) return {};
    return cost_per_call / total;
}
}  // namespace detail
}  // namespace lat
