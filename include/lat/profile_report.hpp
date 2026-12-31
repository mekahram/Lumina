// Shared, offline reporting for manual scopes and classic instrumentation.
#pragma once

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "clock.hpp"
#include "histogram.hpp"
#include "detail/nested.hpp"
#include "quality.hpp"

namespace lat {

/// Named histogram and optional retained samples in recording order.
struct ProfileEntry {
    std::string name;
    std::unique_ptr<Histogram<>> hist;
    std::vector<ticks_t> samples{};
    std::unique_ptr<Histogram<>> raw{};
    detail::TimingTotals timing{};
    std::unique_ptr<MeasurementQuality> quality{};
};

namespace detail {

// Lazy per-function storage shared by classic scopes and compiler hooks.
struct ClassicSamples {
    Histogram<> corrected, raw;
    TimingTotals totals;

    void record(const NestedTiming& frame, DurationSample sample) noexcept {
        corrected.record(sample.corrected);
        raw.record(sample.raw);
        totals.add(frame, sample);
    }
    void merge(const ClassicSamples& other) noexcept {
        corrected.merge(other.corrected);
        raw.merge(other.raw);
        totals.merge(other.totals);
    }
    void reset() noexcept {
        corrected.reset();
        raw.reset();
        totals = {};
    }
    ProfileEntry entry(const std::string& name) const {
        return {name,
                std::make_unique<Histogram<>>(corrected),
                {},
                std::make_unique<Histogram<>>(raw),
                totals};
    }
};

// Subtract at most the measured duration from each sample. Otherwise short
// samples cancel unrelated long calls when the overhead exceeds the minimum.
inline double fixed_total_ns(const Histogram<>& h, const TickConverter& conv, ticks_t ov) {
    if (h.max() <= ov) return 0.0;
    if (h.min() >= ov) {
        const double ticks = static_cast<double>(h.total()) - static_cast<double>(h.count()) * ov;
        return conv.to_ns(std::max(0.0, ticks));
    }

    // Below 2 * kSubCount every bucket represents one exact tick. Subtract
    // the raw values of clamped samples, then the full tax on the remainder.
    using H = Histogram<>;
    const auto cutoff = H::index_of(ov);
    if (ov < 2 * H::kSubCount) {
        auto total = h.total();
        auto remaining = h.count();
        for (std::size_t i = H::index_of(h.min()); i <= cutoff; ++i) {
            const auto count = h.count_at_index(i);
            total -= count * i;
            remaining -= count;
        }
        return conv.to_ns(total - remaining * ov);
    }

    // Coarser bins lose individual values. Use the same conservative upper
    // endpoints as percentile(), never exceeding the observed maximum.
    double total = 0;
    for (std::size_t i = cutoff; i <= H::index_of(h.max()); ++i) {
        const auto hi = std::min(h.max(), H::highest_of(i));
        total += static_cast<double>(hi - ov) * h.count_at_index(i);
    }
    return conv.to_ns(total);
}

}  // namespace detail

/// Sort by corrected total duration. Subtract constant clock overhead after ranking.
inline void print_profile(std::vector<ProfileEntry>& entries, const TickConverter& conv,
                          ticks_t overhead_ticks, std::FILE* out = stdout,
                          std::size_t max_rows = 40) {
    auto fix = [&](std::uint64_t v) {
        return conv.to_ns(v > overhead_ticks ? v - overhead_ticks : ticks_t{0});
    };
    auto total_ns = [&](const Histogram<>& h) {
        return detail::fixed_total_ns(h, conv, overhead_ticks);
    };
    std::sort(entries.begin(), entries.end(), [&](const ProfileEntry& a, const ProfileEntry& b) {
        return total_ns(*a.hist) > total_ns(*b.hist);
    });

    std::fprintf(out, "%-36s %10s %11s %9s %9s %9s %10s\n", "isim", "cagri", "toplam(ms)", "p50",
                 "p99", "p99.9", "max");
    std::size_t rows = 0;
    for (auto& e : entries) {
        if (rows++ == max_rows) {
            std::fprintf(out, "... (%zu satir daha)\n", entries.size() - max_rows);
            break;
        }
        const auto& h = *e.hist;
        std::string name = e.name.size() > 36 ? e.name.substr(0, 33) + "..." : e.name;
        std::fprintf(out, "%-36s %10llu %11.3f %9.1f %9.1f %9.1f %10.1f\n", name.c_str(),
                     static_cast<unsigned long long>(h.count()), total_ns(h) / 1e6,
                     fix(h.percentile(50)), fix(h.percentile(99)), fix(h.percentile(99.9)),
                     fix(h.max()));
    }
    if (!entries.empty() && entries.front().raw) {
        std::fprintf(out, "(ns, corrected for clock reads and nested recording overhead)\n");
        return;
    }
    std::fprintf(out, "(sureler ns; her olcumden saat vergisi %.1f ns dusuldu)\n",
                 conv.to_ns(overhead_ticks));
}

}  // namespace lat
