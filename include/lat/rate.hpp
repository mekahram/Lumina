// Measure service time and response time against a fixed arrival schedule.
// Late requests run back to back so the response histogram includes queueing delay.
#pragma once

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#include "clock.hpp"
#include "cpu.hpp"
#include "export.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "report.hpp"

namespace lat {

/// Fixed-rate service time, end-to-end response time and schedule lag.
struct RateResult {
    std::string name;
    std::unique_ptr<Histogram<>> service;   // Execution time only.
    std::unique_ptr<Histogram<>> response;  // Includes queueing since the scheduled start.
    double target_per_sec = 0;
    double achieved_per_sec = 0;
    ticks_t max_lag = 0;  // Largest delay from the scheduled start.
    ticks_t overhead_ticks = 0;
};

/// Busy-wait for each scheduled start. Reject invalid schedules before the first callback.
template <class F>
RateResult run_at_rate(std::string name, double per_sec, long count, F&& fn,
                       const TickConverter& conv, const Overhead& ov = {}) {
    RateResult r{std::move(name),
                 std::make_unique<Histogram<>>(),
                 std::make_unique<Histogram<>>(),
                 per_sec,
                 0,
                 0,
                 ov.min};
    if (!std::isfinite(per_sec) || per_sec <= 0.0 || count <= 0 || conv.ticks_per_ns() <= 0.0)
        return r;
    const double interval_ticks = conv.ticks_per_ns() * 1e9 / per_sec;

    prepare_measurement_thread();
    const ticks_t t0 = Clock::start();
    // Reject unrepresentable schedules before running even the first callback.
    const double last_offset = static_cast<double>(count - 1) * interval_ticks;
    if (!std::isfinite(last_offset) ||
        last_offset >= static_cast<double>(std::numeric_limits<ticks_t>::max() - t0))
        return r;
    ticks_t end = t0;
    for (long i = 0; i < count; ++i) {
        // Compute each offset from the origin to avoid accumulated rounding error.
        const ticks_t intended = t0 + static_cast<ticks_t>(static_cast<double>(i) * interval_ticks);
        ticks_t now = Clock::start();
        while (now < intended)
            now = Clock::start();
        if (now - intended > r.max_lag) r.max_lag = now - intended;

        fn();
        end = Clock::stop();
        r.service->record(ov.correct(end > now ? end - now : 0));
        r.response->record(ov.correct(end > intended ? end - intended : 0));
    }
    double secs = conv.to_ns(end > t0 ? end - t0 : 0) / 1e9;
    r.achieved_per_sec = secs > 0 ? static_cast<double>(count) / secs : 0;
    return r;
}

inline void report_rate(const RateResult& r, const TickConverter& conv, std::FILE* out = stdout) {
    std::fprintf(out, "\n== %s | hedef %.0f/s, gerceklesen %.0f/s, en buyuk gecikme %.1f us ==\n",
                 r.name.c_str(), r.target_per_sec, r.achieved_per_sec, conv.to_ns(r.max_lag) / 1e3);
    print_header(out);
    print_row("service (naive, CO'lu)", summarize(*r.service, conv), out);
    print_row("response (planlanandan)", summarize(*r.response, conv), out);

    // Both histograms already include overhead correction.
    std::vector<ProfileEntry> entries;
    entries.push_back({r.name + " / service", std::make_unique<Histogram<>>(*r.service)});
    entries.push_back({r.name + " / response", std::make_unique<Histogram<>>(*r.response)});
    write_profile_from_env(
        entries, conv, 0,
        ProfileMeta{"rate", Clock::name, conv.ghz(), conv.to_ns(r.overhead_ticks)});
}

}  // namespace lat
