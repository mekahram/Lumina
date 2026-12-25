// Console summaries for latency histograms.
#pragma once

#include <cstdio>
#include "clock.hpp"
#include "histogram.hpp"

namespace lat {

/// Sample count and latency distribution in nanoseconds.
struct Summary {
    std::uint64_t count;
    double min_ns, mean_ns, p50_ns, p90_ns, p99_ns, p999_ns, p9999_ns, max_ns;
};

/// Convert histogram statistics to nanoseconds.
template <unsigned S> Summary summarize(const Histogram<S>& h, const TickConverter& conv) {
    return Summary{h.count(),
                   conv.to_ns(h.min()),
                   conv.to_ns(h.mean()),
                   conv.to_ns(h.percentile(50.0)),
                   conv.to_ns(h.percentile(90.0)),
                   conv.to_ns(h.percentile(99.0)),
                   conv.to_ns(h.percentile(99.9)),
                   conv.to_ns(h.percentile(99.99)),
                   conv.to_ns(h.max())};
}

inline void print_header(std::FILE* out = stdout) {
    std::fprintf(out, "%-26s %10s %9s %9s %9s %9s %9s %9s %9s %10s\n", "isim", "adet", "min", "ort",
                 "p50", "p90", "p99", "p99.9", "p99.99", "max");
}

inline void print_row(const char* name, const Summary& s, std::FILE* out = stdout) {
    std::fprintf(out, "%-26s %10llu %9.1f %9.1f %9.1f %9.1f %9.1f %9.1f %9.1f %10.1f   (ns)\n",
                 name, static_cast<unsigned long long>(s.count), s.min_ns, s.mean_ns, s.p50_ns,
                 s.p90_ns, s.p99_ns, s.p999_ns, s.p9999_ns, s.max_ns);
}

template <unsigned S>
void report(const char* name, const Histogram<S>& h, const TickConverter& conv,
            std::FILE* out = stdout) {
    print_row(name, summarize(h, conv), out);
}

}  // namespace lat
