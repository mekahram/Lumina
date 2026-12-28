#pragma once
#include <limits>
#include "../clock.hpp"

namespace lat::detail {

struct DurationSample {
    ticks_t raw, corrected, raw_self, self;
};

// Accumulate only immediate children. A child's outer interval includes its own
// bookkeeping and its entire subtree. Adding back the corrected child preserves
// useful work without charging grandchildren twice.
struct NestedTiming {
    ticks_t outer_start = 0;
    ticks_t child_raw = 0, child_outer = 0, child_corrected = 0;
    std::uint64_t children = 0, descendants = 0;

    static constexpr ticks_t difference(ticks_t end, ticks_t start) noexcept {
        return end > start ? end - start : 0;
    }

    static constexpr ticks_t sum(ticks_t a, ticks_t b) noexcept {
        const auto limit = std::numeric_limits<ticks_t>::max();
        return b > limit - a ? limit : a + b;
    }

    void add_child(DurationSample child, ticks_t outer, std::uint64_t nested) noexcept {
        ++children;
        descendants += 1 + nested;
        child_raw = sum(child_raw, child.raw);
        child_outer = sum(child_outer, outer > child.raw ? outer : child.raw);
        child_corrected = sum(child_corrected, child.corrected);
    }

    DurationSample finish(ticks_t raw, ticks_t clock) const noexcept {
        const auto self = difference(difference(raw, child_outer), clock);
        // Clamp inconsistent timestamps (e.g. migration across unsynchronised clocks).
        const auto useful = child_corrected > raw - self ? raw - self : child_corrected;
        return {raw, useful + self, difference(raw, child_raw), self};
    }
};

struct TimingTotals {
    std::uint64_t children = 0, descendants = 0;
    ticks_t raw_self = 0, self = 0;

    void add(const NestedTiming& frame, DurationSample sample) noexcept {
        children += frame.children;
        descendants += frame.descendants;
        raw_self += sample.raw_self;
        self += sample.self;
    }

    void merge(const TimingTotals& other) noexcept {
        children += other.children;
        descendants += other.descendants;
        raw_self += other.raw_self;
        self += other.self;
    }
};

}  // namespace lat::detail
