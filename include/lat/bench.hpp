// Per-call latency measurements with warmup and optional throughput batching.
// Independent calls can overlap in a batch, hiding individual tail latencies.
#pragma once
#include "detail/platform.hpp"

#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "clock.hpp"
#include "compiler.hpp"
#include "cpu.hpp"
#include "export.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "report.hpp"
#include "diagnostics.hpp"
#include "warmup.hpp"
#include "quality.hpp"

namespace lat {

/// Benchmark settings. The constructor applies pin_cpu before calibration.
struct BenchOptions {
    long iterations = 1000000;        // Measured call budget, subject to a minimum of 1000 samples.
    long warmup_iterations = 100000;  // Unrecorded warmup calls.
    int pin_cpu = -1;                 // -1: LAT_PIN_CPU, >= 0: logical CPU before calibration
    bool discard_migrated = true;     // Ignore samples that changed CPUs.
    long batch = 1;                   // Calls per sample. Zero selects automatic batching.
    long batch_target_ticks = 100;    // Minimum ticks per automatic batch.
    long max_batch = 1 << 16;         // Upper bound for automatic batching.
    WarmupOptions warmup{};
    bool collect_system_stats = false;  // CPUFreq and thread switches around the sample loop.
};

// Store milli-ticks to retain fractional per-call times after dividing a batch.
constexpr std::uint64_t kSubTicks = 1000;

/// One benchmark series. Use conv to convert the histogram from milli-ticks to nanoseconds.
struct BenchResult {
    std::string name;
    std::unique_ptr<Histogram<>> hist;  // Corrected milli-ticks per call.
    long migrated = 0;                  // Samples that changed CPU.
    long batch = 1;                     // Calls per sample.
    TickConverter conv{1.0};            // Converts milli-ticks to ns.
    WarmupResult warmup{};
    MeasurementQuality quality{};
};

/// Calibrate once and retain all benchmark results for later comparison.
class Bench {
public:
    explicit Bench(BenchOptions opt = {}) : opt_(opt) {
        pinned_cpu_ = prepare_measurement_thread(opt_.pin_cpu);
        prefer_performance_cores();
        const auto calibration = calibrate_clock(std::chrono::milliseconds(100));
        conv_ = calibration.converter;
        if (calibration.trials > 1 && conv_.ticks_per_ns() > 0) {
            const auto range = calibration.highest - calibration.lowest;
            spread_ = 100.0 * range / conv_.ticks_per_ns();
        }
        ov_ = measure_overhead();
    }

    int pinned_cpu() const noexcept { return pinned_cpu_; }

    /// Read CPU information on demand, outside the benchmark loop.
    ClockDiagnostics diagnostics() const {
        auto info = clock_diagnostics(conv_, ov_);
        info.pinned_cpu = pinned_cpu_;
        info.calibration_spread_pct = spread_;
        return info;
    }

    BenchOptions& options() noexcept { return opt_; }
    const TickConverter& converter() const noexcept { return conv_; }
    const Overhead& overhead() const noexcept { return ov_; }

    /// Double the batch until even the fastest of five trials reaches the target.
    template <class F> long choose_batch(F& fn) const {
        if (opt_.batch > 0) return opt_.batch;
        if (opt_.max_batch <= 1 || opt_.batch_target_ticks <= 0) return 1;
        for (long b = 1; b < opt_.max_batch; b *= 2) {
            ticks_t best = ~ticks_t{0};
            for (int trial = 0; trial < 5; ++trial) {
                ticks_t t0 = Clock::start();
                for (long k = 0; k < b; ++k)
                    fn();
                ticks_t t1 = Clock::stop();
                ticks_t d = ov_.correct(t1 - t0);
                if (d < best) best = d;
            }
            if (best >= static_cast<ticks_t>(opt_.batch_target_ticks)) return b;
            if (b > opt_.max_batch / 2) break;  // doubling must fit in long
        }
        return opt_.max_batch;
    }

    /// The returned reference remains valid across later runs on this Bench.
    template <class F> const BenchResult& run(std::string name, F&& fn) {
        const auto warm = detail::warmup(fn, opt_.warmup, opt_.warmup_iterations);

        const long batch = choose_batch(fn);
        BenchResult r{std::move(name), std::make_unique<Histogram<>>(), 0, batch,
                      TickConverter(conv_.ticks_per_ns() * static_cast<double>(kSubTicks))};
        r.warmup = warm;
        Histogram<>& h = *r.hist;

        // Collect at least 1000 samples even for a smaller iteration budget.
        long samples = opt_.iterations / batch;
        if (samples < 1000) samples = 1000;

        auto& q = r.quality;
        q.attempted = static_cast<std::uint64_t>(samples);
        q.discard_migrated = opt_.discard_migrated;
        q.calibration_spread_pct = spread_;
        const bool collect = opt_.collect_system_stats;
        std::optional<std::uint64_t> switches;
        if (collect) {
            q.cpu_before = current_cpu();
            q.scaling_before_khz = detail::scaling_frequency(q.cpu_before);
            switches = detail::thread_switches();
        }
        for (long i = 0; i < samples; ++i) {
            int cpu0 = current_cpu();
            ticks_t t0 = Clock::start();
            for (long k = 0; k < batch; ++k)
                fn();
#if defined(LAT_CLOCK_X86) && defined(LAT_PLATFORM_LINUX)
            // RDTSCP reads both the timestamp and the logical CPU.
            unsigned aux1 = 0;
            ticks_t t1 = Clock::stop(aux1);
            int cpu1 = static_cast<int>(aux1 & 0xFFF);
#else
            ticks_t t1 = Clock::stop();
            int cpu1 = current_cpu();
#endif
            if (cpu0 != cpu1) {
                ++r.migrated;
                if (q.discard_migrated) continue;
            }
            // Subtract the overhead once per batch before dividing.
            h.record(ov_.correct(t1 - t0) * kSubTicks / static_cast<std::uint64_t>(batch));
        }
        if (collect) {
            const auto end = detail::thread_switches();
            if (switches && end && *end >= *switches) q.context_switches = *end - *switches;
            q.cpu_after = current_cpu();
            q.scaling_after_khz = detail::scaling_frequency(q.cpu_after);
        }
        q.retained = h.count();
        q.migrated = static_cast<std::uint64_t>(r.migrated);
        q.discarded = q.attempted - q.retained;
        const double cost = static_cast<double>(ov_.min) * kSubTicks / batch;
        q.estimated_clock_fraction = detail::clock_fraction(h, cost);
        results_.push_back(std::move(r));
        return results_.back();
    }

    void report(std::FILE* out = stdout) {
        const auto affinity = pinned_cpu_ >= 0 ? "pinned to CPU " + std::to_string(pinned_cpu_)
                                               : "no pin applied by Bench";
        std::fprintf(out, "\n== lat bench | saat: %s, %.3f GHz | vergi %.1f ns dusuldu | %s ==\n",
                     Clock::name, conv_.ghz(), conv_.to_ns(ov_.min), affinity.c_str());
        const auto info = diagnostics();
        std::fprintf(out, "Clock tick %.4f ns | CPU at report %d", info.tick_ns, info.cpu);
        if (info.calibration_spread_pct)
            std::fprintf(out, " | calibration spread %.4f%%", *info.calibration_spread_pct);
        const auto invariant = info.capabilities.invariant_tsc;
        if (invariant) std::fprintf(out, " | invariant TSC %s", *invariant ? "yes" : "no");
        if (info.capabilities.rdtscp)
            std::fprintf(out, " | RDTSCP %s", *info.capabilities.rdtscp ? "yes" : "no");
        if (info.scaling_cur_khz)
            std::fprintf(out, " | CPUFreq policy %llu kHz", *info.scaling_cur_khz);
        std::fputc('\n', out);
        print_header(out);
        for (auto& r : results_) {
            std::string label =
                r.batch > 1 ? r.name + " [x" + std::to_string(r.batch) + "]" : r.name;
            print_row(label.c_str(), summarize(*r.hist, r.conv), out);
            if (r.warmup.status != WarmupStatus::Fixed) {
                const char* reason = "invalid options, skipped";
                if (r.warmup.status == WarmupStatus::Stable) reason = "stable";
                if (r.warmup.status == WarmupStatus::LimitReached) reason = "limit reached";
                std::fprintf(out, "  Warmup %ld calls (%s)\n", r.warmup.iterations, reason);
            }
            const auto& q = r.quality;
            std::fprintf(out, "  Quality %llu/%llu samples | %llu discarded | histogram <= %.5f%%",
                         static_cast<unsigned long long>(q.retained),
                         static_cast<unsigned long long>(q.attempted),
                         static_cast<unsigned long long>(q.discarded),
                         100 * q.histogram_max_relative_error);
            if (q.estimated_clock_fraction)
                std::fprintf(out, " | estimated clock %.1f%%", 100 * *q.estimated_clock_fraction);
            if (q.context_switches)
                std::fprintf(out, " | thread switches %llu",
                             static_cast<unsigned long long>(*q.context_switches));
            if (q.scaling_before_khz && q.scaling_after_khz)
                std::fprintf(out, " | CPUFreq CPU %d %llu -> CPU %d %llu kHz", q.cpu_before,
                             *q.scaling_before_khz, q.cpu_after, *q.scaling_after_khz);
            if (!q.retained)
                std::fprintf(out, " | no samples retained");
            else if (q.retained < 10000)
                std::fprintf(out, " | fewer than 10000 samples for p99.99");
            std::fputc('\n', out);
            if (r.migrated)
                std::fprintf(out, "%-26s ^ %ld ornek cekirdek degistirdi%s\n", "", r.migrated,
                             q.discard_migrated ? " (atildi)" : " (tutuldu)");
        }
        if (results_.empty()) return;
        // All results are already corrected and stored in milli-ticks.
        std::vector<ProfileEntry> entries;
        for (auto& r : results_) {
            auto copy = std::make_unique<Histogram<>>(*r.hist);
            std::string label =
                r.batch > 1 ? r.name + " [x" + std::to_string(r.batch) + "]" : r.name;
            entries.push_back({label, std::move(copy)});
            entries.back().quality = std::make_unique<MeasurementQuality>(r.quality);
        }
        write_profile_from_env(
            entries, results_.front().conv, 0,
            ProfileMeta{"bench", Clock::name, conv_.ghz(), conv_.to_ns(ov_.min)});
    }

    const std::deque<BenchResult>& results() const noexcept { return results_; }

private:
    BenchOptions opt_;
    TickConverter conv_{1.0};
    Overhead ov_;
    int pinned_cpu_ = -1;
    std::optional<double> spread_;
    std::deque<BenchResult> results_;
};

}  // namespace lat
