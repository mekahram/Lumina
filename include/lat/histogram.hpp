// Fixed-space log-linear histogram. Each octave has 2^S sub-buckets.
// The relative error bound is 2^-S. At S=7 the counters occupy 58 KiB.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace lat {

namespace detail {
class PagedHistogram;

// Index of the most significant bit. Requires v > 0.
inline unsigned msb_index(std::uint64_t v) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long idx;
    _BitScanReverse64(&idx, v);
    return static_cast<unsigned>(idx);
#else
    return 63u - static_cast<unsigned>(__builtin_clzll(v));
#endif
}
}  // namespace detail

/// Fixed-space histogram for one writer. Merge only after that writer stops.
template <unsigned SubBucketBits = 7> class Histogram {
    static_assert(SubBucketBits >= 1 && SubBucketBits <= 16, "SubBucketBits must be in [1, 16]");

public:
    static constexpr unsigned kS = SubBucketBits;
    static constexpr std::uint64_t kSubCount = std::uint64_t{1} << kS;  // buckets per octave
    static constexpr std::size_t kBucketCount = (65 - kS) * kSubCount;
    static constexpr double kMaxRelativeError = 1.0 / static_cast<double>(kSubCount);

    /// Record a sample without allocating memory.
    void record(std::uint64_t v) noexcept { record_n(v, 1); }

    void record_n(std::uint64_t v, std::uint64_t n) noexcept {
        if (n == 0) return;
        counts_[index_of(v)] += n;
        count_ += n;
        sum_ += v * n;  // Wraps after 2^64 accumulated units.
        if (v < min_) min_ = v;
        if (v > max_) max_ = v;
    }

    /// Estimate omitted samples at v - interval, v - 2 * interval and so on.
    /// Prefer run_at_rate when the intended arrival schedule is known.
    void record_corrected(std::uint64_t v, std::uint64_t interval) noexcept {
        record(v);
        if (interval == 0 || v <= interval) return;
        for (std::uint64_t missing = v - interval; missing >= interval; missing -= interval)
            record(missing);
    }

    // Below 2^S the value is the index. Otherwise shift = floor(log2(v)) - S
    // and the index is (shift << S) + (v >> shift).
    static std::size_t index_of(std::uint64_t v) noexcept {
        if (v < kSubCount) return static_cast<std::size_t>(v);
        unsigned shift = detail::msb_index(v) - kS;
        return static_cast<std::size_t>((std::uint64_t{shift} << kS) + (v >> shift));
    }
    // Inclusive lower and upper bucket endpoints.
    static std::uint64_t lowest_of(std::size_t idx) noexcept {
        if (idx < kSubCount) return idx;
        std::uint64_t shift = idx / kSubCount - 1;
        std::uint64_t sub = idx - shift * kSubCount;
        return sub << shift;
    }
    static std::uint64_t highest_of(std::size_t idx) noexcept {
        if (idx < kSubCount) return idx;
        std::uint64_t shift = idx / kSubCount - 1;
        std::uint64_t sub = idx - shift * kSubCount;
        return ((sub + 1) << shift) - 1;  // Unsigned wrap gives UINT64_MAX in the final bucket.
    }

    /// Nearest rank for p in [0,100]. The bucket upper bound is capped at the observed maximum.
    std::uint64_t percentile(double p) const noexcept {
        if (count_ == 0) return 0;
        if (!(p > 0.0)) return min_;  // Includes NaN.
        if (p >= 100.0) return max_;
        // Multiply first to avoid rounding the 99.9th percentile of 1000 samples up to rank 1000.
        const double exact = p * static_cast<double>(count_) / 100.0;
        if (exact >= static_cast<double>(count_)) return max_;
        std::uint64_t rank = static_cast<std::uint64_t>(exact);
        if (static_cast<double>(rank) < exact) ++rank;
        if (rank == 0) rank = 1;

        std::uint64_t seen = 0;
        for (std::size_t i = 0; i < kBucketCount; ++i) {
            seen += counts_[i];
            if (seen >= rank) {
                std::uint64_t v = highest_of(i);
                return v > max_ ? max_ : (v < min_ ? min_ : v);
            }
        }
        return max_;
    }

    std::uint64_t count() const noexcept { return count_; }
    std::uint64_t total() const noexcept { return sum_; }
    std::uint64_t min() const noexcept { return count_ ? min_ : 0; }
    std::uint64_t max() const noexcept { return max_; }
    double mean() const noexcept {
        return count_ ? static_cast<double>(sum_) / static_cast<double>(count_) : 0.0;
    }
    std::uint64_t count_at_index(std::size_t i) const noexcept { return counts_[i]; }

    /// Merge another worker's histogram after recording has stopped.
    void merge(const Histogram& o) noexcept {
        for (std::size_t i = 0; i < kBucketCount; ++i)
            counts_[i] += o.counts_[i];
        count_ += o.count_;
        sum_ += o.sum_;
        if (o.count_) {
            if (o.min_ < min_) min_ = o.min_;
            if (o.max_ > max_) max_ = o.max_;
        }
    }

    void reset() noexcept {
        // Histogram<16> can exceed the thread stack even when allocated on the heap.
        counts_.fill(0);
        count_ = sum_ = max_ = 0;
        min_ = std::numeric_limits<std::uint64_t>::max();
    }

private:
    friend class detail::PagedHistogram;
    std::array<std::uint64_t, kBucketCount> counts_{};
    std::uint64_t count_ = 0;
    std::uint64_t sum_ = 0;
    std::uint64_t min_ = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t max_ = 0;
};

}  // namespace lat
