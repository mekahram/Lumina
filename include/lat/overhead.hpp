// Measure the cost of a pair of timer reads after warming up the clock.
#pragma once

#include <memory>
#include "clock.hpp"
#include "histogram.hpp"

namespace lat {

/// Clock overhead in ticks. Only the minimum is used for correction.
struct Overhead {
    ticks_t min = 0;  // Lower bound used for correction.
    ticks_t p50 = 0;
    ticks_t p99 = 0;

    /// Subtract the minimum overhead, saturating at zero.
    ticks_t correct(ticks_t measured) const noexcept { return measured > min ? measured - min : 0; }
};

/// Estimate the minimum, median and p99 clock overhead in ticks.
inline Overhead measure_overhead(int iterations = 1000000, int warmup = 100000) {
    for (int i = 0; i < warmup; ++i) {
        ticks_t a = Clock::start();
        ticks_t b = Clock::stop();
        (void)a;
        (void)b;
    }
    auto h = std::make_unique<Histogram<>>();
    for (int i = 0; i < iterations; ++i) {
        ticks_t a = Clock::start();
        ticks_t b = Clock::stop();
        h->record(b - a);
    }
    return Overhead{h->min(), h->percentile(50.0), h->percentile(99.0)};
}

}  // namespace lat
