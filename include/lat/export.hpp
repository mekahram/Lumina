// CSV summaries and JSON histogram exports use overhead-corrected nanoseconds.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <locale>
#include <string>
#include <vector>
#include "clock.hpp"
#include "histogram.hpp"
#include "profile_report.hpp"

namespace lat {

/// Clock, recording mode and overhead metadata for a classic export.
struct ProfileMeta {
    const char* mode;   // Capture mode.
    const char* clock;  // Clock::name
    double ghz;
    double overhead_ns;        // Subtracted clock overhead.
    double hook_tax_ns = 0.0;  // Mode B overhead per child call.
    std::uint64_t rejected = 0;
    std::uint64_t dropped = 0;
    std::uint64_t dropped_stacks = 0;
};

namespace detail {

inline double fixed_ns(std::uint64_t v, const TickConverter& conv, ticks_t ov) {
    return conv.to_ns(v > ov ? v - ov : ticks_t{0});
}

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

// Quote CSV symbols containing delimiters or line breaks.
inline std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

// Combine all buckets clamped to zero after overhead correction.
template <unsigned S>
inline void write_buckets(std::ostream& out, const Histogram<S>& h, const TickConverter& conv,
                          ticks_t ov) {
    const char* separator = "";
    std::uint64_t zeros = 0;
    for (std::size_t i = 0; i < Histogram<S>::kBucketCount; ++i) {
        const auto count = h.count_at_index(i);
        if (!count) continue;
        const auto hi = Histogram<S>::highest_of(i);
        if (hi <= ov) {
            zeros += count;
            continue;
        }
        if (zeros) {
            out << "[0.00, " << zeros << "], ";
            zeros = 0;
        }
        out << separator << '[' << fixed_ns(hi, conv, ov) << ", " << count << ']';
        separator = ", ";
    }
    if (zeros) out << "[0.00, " << zeros << ']';
}

inline void write_quality(std::ostream& out, const MeasurementQuality& q) {
    const auto precision = out.precision();
    out << std::setprecision(9) << ",\n      \"quality\": {\"attempted\": " << q.attempted
        << ", \"retained\": " << q.retained << ", \"migrated\": " << q.migrated
        << ", \"discarded\": " << q.discarded
        << ", \"discard_migrated\": " << (q.discard_migrated ? "true" : "false")
        << ", \"histogram_max_relative_error\": " << q.histogram_max_relative_error;
    if (q.estimated_clock_fraction)
        out << ", \"estimated_clock_fraction\": " << *q.estimated_clock_fraction;
    if (q.calibration_spread_pct)
        out << ", \"calibration_spread_pct\": " << *q.calibration_spread_pct;
    if (q.context_switches) out << ", \"context_switches\": " << *q.context_switches;
    if (q.cpu_before >= 0) out << ", \"cpu_before\": " << q.cpu_before;
    if (q.cpu_after >= 0) out << ", \"cpu_after\": " << q.cpu_after;
    if (q.scaling_before_khz) out << ", \"scaling_before_khz\": " << *q.scaling_before_khz;
    if (q.scaling_after_khz) out << ", \"scaling_after_khz\": " << *q.scaling_after_khz;
    out << '}';
    out.precision(precision);
}

constexpr double kExportPercentiles[] = {50.0, 90.0, 99.0, 99.9, 99.99};

}  // namespace detail

inline bool write_profile_csv(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                              ticks_t ov, const ProfileMeta& meta, const char* path) {
    std::ofstream f(path);
    if (!f) return false;
    f.imbue(std::locale::classic());
    const bool nested =
        std::any_of(entries.begin(), entries.end(), [](const auto& e) { return bool(e.raw); });
    f << "# mode=" << meta.mode << " clock=" << meta.clock << " ghz=" << std::fixed
      << std::setprecision(4) << meta.ghz << " overhead_ns=" << std::setprecision(2)
      << meta.overhead_ns << " hook_tax_ns=" << meta.hook_tax_ns << " rejected=" << meta.rejected
      << " dropped=" << meta.dropped << " dropped_stacks=" << meta.dropped_stacks << '\n'
      << "name,calls,total_ns,mean_ns,min_ns,p50_ns,p90_ns,p99_ns,p999_ns,p9999_ns,max_ns";
    if (nested)
        f << ",raw_total_ns,raw_p50_ns,raw_p99_ns,raw_p999_ns,raw_self_ns,self_ns,child_calls,"
             "descendant_calls,instrumentation_overhead_ns,overhead_ratio";
    f << '\n';
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        const double total = detail::fixed_total_ns(h, conv, ov);
        f << detail::csv_escape(e.name) << ',' << h.count() << ',' << std::setprecision(1) << total
          << ',' << std::setprecision(2) << (h.count() ? total / h.count() : 0.0) << ','
          << detail::fixed_ns(h.min(), conv, ov);
        for (double p : detail::kExportPercentiles)
            f << ',' << detail::fixed_ns(h.percentile(p), conv, ov);
        f << ',' << detail::fixed_ns(h.max(), conv, ov);
        if (e.raw) {
            const auto raw = conv.to_ns(e.raw->total());
            const auto cost = std::max(0., raw - total);
            f << ',' << raw << ',' << conv.to_ns(e.raw->percentile(50)) << ','
              << conv.to_ns(e.raw->percentile(99)) << ',' << conv.to_ns(e.raw->percentile(99.9))
              << ',' << conv.to_ns(e.timing.raw_self) << ',' << conv.to_ns(e.timing.self) << ','
              << e.timing.children << ',' << e.timing.descendants << ',' << cost << ','
              << std::setprecision(6) << (raw ? cost / raw : 0.);
        } else if (nested) {
            f << ",,,,,,,,,,";
        }
        f << '\n';
    }
    f.close();
    return !f.fail();
}

inline bool write_profile_json(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                               ticks_t ov, const ProfileMeta& meta, const char* path) {
    std::ofstream f(path);
    if (!f) return false;
    f.imbue(std::locale::classic());
    f << "{\n  \"mode\": \"" << detail::json_escape(meta.mode) << "\",\n  \"clock\": \""
      << detail::json_escape(meta.clock) << "\",\n  \"ghz\": " << std::fixed << std::setprecision(4)
      << meta.ghz << ",\n  \"overhead_ns\": " << std::setprecision(2) << meta.overhead_ns
      << ",\n  \"hook_tax_ns\": " << meta.hook_tax_ns << ",\n  \"rejected\": " << meta.rejected
      << ",\n  \"dropped\": " << meta.dropped << ",\n  \"dropped_stacks\": " << meta.dropped_stacks
      << ",\n  \"entries\": [";
    bool first = true;
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        const double total = detail::fixed_total_ns(h, conv, ov);
        if (!first) f << ',';
        first = false;
        f << "\n    {\n      \"name\": \"" << detail::json_escape(e.name)
          << "\",\n      \"calls\": " << h.count() << ",\n      ";
        const auto write_stats = [&](const auto& h, double total, ticks_t cost) {
            f << "\"total_ns\": " << std::setprecision(1) << total
              << ",\n      \"mean_ns\": " << std::setprecision(2)
              << (h.count() ? total / h.count() : 0.0)
              << ",\n      \"min_ns\": " << detail::fixed_ns(h.min(), conv, cost)
              << ",\n      \"max_ns\": " << detail::fixed_ns(h.max(), conv, cost)
              << ",\n      \"percentiles_ns\": {";
            bool pfirst = true;
            for (double p : detail::kExportPercentiles) {
                if (!pfirst) f << ", ";
                pfirst = false;
                f << '"' << std::defaultfloat << std::setprecision(6) << p << "\": " << std::fixed
                  << std::setprecision(2) << detail::fixed_ns(h.percentile(p), conv, cost);
            }
            f << "},\n      \"buckets\": [";
            detail::write_buckets(f, h, conv, cost);
            f << ']';
        };
        write_stats(h, total, ov);
        if (e.quality) detail::write_quality(f, *e.quality);
        if (e.raw) {
            const auto raw = conv.to_ns(e.raw->total());
            const auto cost = std::max(0., raw - total);
            f << ",\n      \"child_calls\": " << e.timing.children
              << ",\n      \"descendant_calls\": " << e.timing.descendants
              << ",\n      \"self_ns\": " << conv.to_ns(e.timing.self)
              << ",\n      \"instrumentation_overhead_ns\": " << cost
              << ",\n      \"overhead_ratio\": " << std::setprecision(6) << (raw ? cost / raw : 0.)
              << ",\n      \"raw\": {\"self_ns\": " << conv.to_ns(e.timing.raw_self) << ", ";
            write_stats(*e.raw, raw, 0);
            f << '}';
        }
        if (!e.samples.empty()) {
            f << ",\n      \"samples_ns\": [";
            const char* separator = "";
            for (auto ticks : e.samples) {
                f << separator << detail::fixed_ns(ticks, conv, ov);
                separator = ", ";
            }
            f << ']';
        }
        f << "\n    }";
    }
    f << "\n  ]\n}\n";
    f.close();
    return !f.fail();
}

/// Write JSON for a .json suffix and CSV otherwise.
inline bool write_profile(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                          ticks_t ov, const ProfileMeta& meta, const std::string& path) {
    bool json = path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0;
    bool ok = json ? write_profile_json(entries, conv, ov, meta, path.c_str())
                   : write_profile_csv(entries, conv, ov, meta, path.c_str());
    std::fprintf(stderr, ok ? "lat: profil yazildi -> %s\n" : "lat: HATA, yazilamadi -> %s\n",
                 path.c_str());
    return ok;
}

// LAT_OUTPUT accepts comma-separated paths.
inline void write_profile_from_env(const std::vector<ProfileEntry>& entries,
                                   const TickConverter& conv, ticks_t ov, const ProfileMeta& meta) {
    const char* env = std::getenv("LAT_OUTPUT");
    if (!env || !*env) return;
    std::string list = env;
    std::size_t start = 0;
    while (start <= list.size()) {
        std::size_t comma = list.find(',', start);
        std::string p =
            list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!p.empty()) write_profile(entries, conv, ov, meta, p);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
}

}  // namespace lat
