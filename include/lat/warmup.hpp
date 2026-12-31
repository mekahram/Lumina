#pragma once
#include "clock.hpp"
#include "compiler.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace lat {
enum class WarmupMode { Fixed, Adaptive };
enum class WarmupStatus { Fixed, Stable, LimitReached, InvalidOptions };

struct WarmupOptions {
    WarmupMode mode = WarmupMode::Fixed;
    long min_iterations = 10000;
    long max_iterations = 1000000;
    long block_iterations = 128;  // Each window contains nine timed blocks.
    int stable_windows = 5;
    double stability_threshold = 0.02;  // Relative range of window medians.
};

struct WarmupResult {
    long iterations = 0;
    WarmupStatus status = WarmupStatus::Fixed;
};

namespace detail {
// A range test prevents a slow drift from passing pairwise comparisons.
class WarmupTracker {
    ticks_t low_ = 0, high_ = 0;
    int consecutive_ = 0;

public:
    bool observe(ticks_t median, const WarmupOptions& options) noexcept {
        if (!median) {
            consecutive_ = 0;
            return false;
        }
        if (!consecutive_) low_ = high_ = median;
        low_ = std::min(low_, median);
        high_ = std::max(high_, median);
        if (static_cast<double>(high_ - low_) > options.stability_threshold * low_) {
            low_ = high_ = median;
            consecutive_ = 0;
        }
        if (consecutive_ < options.stable_windows) ++consecutive_;
        return consecutive_ >= options.stable_windows;
    }
};

template <class Timer = Clock, class F>
WarmupResult warmup(F& fn, const WarmupOptions& options, long fixed) {
    auto calls = [&](long n) {
        for (long i = 0; i < n; ++i) {
            fn();
            clobber_memory();
        }
    };
    if (options.mode == WarmupMode::Fixed) {
        calls(fixed);
        return {std::max(0L, fixed), WarmupStatus::Fixed};
    }
    if (options.min_iterations < 0 || options.max_iterations < options.min_iterations ||
        options.block_iterations <= 0 || options.stable_windows < 2 ||
        !std::isfinite(options.stability_threshold) || options.stability_threshold < 0)
        return {0, WarmupStatus::InvalidOptions};

    WarmupTracker tracker;
    long done = 0;
    std::array<ticks_t, 9> blocks{};
    while (done < options.max_iterations) {
        for (auto& duration : blocks) {
            const auto remaining = options.max_iterations - done;
            if (remaining < options.block_iterations) {
                calls(remaining);
                return {options.max_iterations, WarmupStatus::LimitReached};
            }
            const auto start = Timer::start();
            calls(options.block_iterations);
            const auto end = Timer::stop();
            duration = end > start ? end - start : 0;
            done += options.block_iterations;
        }
        std::sort(blocks.begin(), blocks.end());
        if (tracker.observe(blocks[blocks.size() / 2], options) && done >= options.min_iterations)
            return {done, WarmupStatus::Stable};
    }
    return {done, WarmupStatus::LimitReached};
}
}  // namespace detail
}  // namespace lat
