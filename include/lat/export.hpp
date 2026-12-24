// lat/export.hpp — profil sonuçlarını dosyaya yazmak (görselleştirme için).
//
//   .csv  -> her ölçüm noktası için bir özet satırı (Excel / pandas için ideal)
//   .json -> özet + histogramın boş olmayan kovaları (yüzdelik eğrisi,
//            dağılım grafiği çizmek için ham veri)
//
// İki yol:
//   1) Kodla:   lat::profile_save("sonuc.json");          (Mod A)
//   2) Ortam:   LAT_OUTPUT=sonuc.json,sonuc.csv ./program  (Mod A ve Mod B)
//      Mod B'de kodu değiştirmediğimiz için tek yol ortam değişkeni.
//
// Tüm süreler ns cinsinden ve saat vergisi düşülmüş halde yazılır;
// vergi miktarı da dosyaya yazılır ki sonradan geri eklenebilsin.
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

struct ProfileMeta {
    const char* mode;   // "scope" ya da "instrument"
    const char* clock;  // Clock::name
    double ghz;
    double overhead_ns;        // düşülen saat vergisi
    double hook_tax_ns = 0.0;  // sadece Mod B: alt çağrı başına ebeveyne eklenen vergi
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

// CSV: virgül ya da tırnak içeren isimleri (ör. "f(int, int)") tırnakla.
inline std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

// Vergi düşülünce sıfıra kırpılan kovaları tek bir satırda birleştir.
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

constexpr double kExportPercentiles[] = {50.0, 90.0, 99.0, 99.9, 99.99};

}  // namespace detail

inline bool write_profile_csv(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                              ticks_t ov, const ProfileMeta& meta, const char* path) {
    std::ofstream f(path);
    if (!f) return false;
    f.imbue(std::locale::classic());
    f << "# mode=" << meta.mode << " clock=" << meta.clock << " ghz=" << std::fixed
      << std::setprecision(4) << meta.ghz << " overhead_ns=" << std::setprecision(2)
      << meta.overhead_ns << " hook_tax_ns=" << meta.hook_tax_ns << '\n'
      << "name,calls,total_ns,mean_ns,min_ns,p50_ns,p90_ns,p99_ns,p999_ns,p9999_ns,max_ns\n";
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        const double total = detail::fixed_total_ns(h, conv, ov);
        f << detail::csv_escape(e.name) << ',' << h.count() << ',' << std::setprecision(1) << total
          << ',' << std::setprecision(2) << (h.count() ? total / h.count() : 0.0) << ','
          << detail::fixed_ns(h.min(), conv, ov);
        for (double p : detail::kExportPercentiles)
            f << ',' << detail::fixed_ns(h.percentile(p), conv, ov);
        f << ',' << detail::fixed_ns(h.max(), conv, ov) << '\n';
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
      << ",\n  \"hook_tax_ns\": " << meta.hook_tax_ns << ",\n  \"entries\": [";
    bool first = true;
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        const double total = detail::fixed_total_ns(h, conv, ov);
        if (!first) f << ',';
        first = false;
        f << "\n    {\n      \"name\": \"" << detail::json_escape(e.name)
          << "\",\n      \"calls\": " << h.count()
          << ",\n      \"total_ns\": " << std::setprecision(1) << total
          << ",\n      \"mean_ns\": " << std::setprecision(2)
          << (h.count() ? total / h.count() : 0.0)
          << ",\n      \"min_ns\": " << detail::fixed_ns(h.min(), conv, ov)
          << ",\n      \"max_ns\": " << detail::fixed_ns(h.max(), conv, ov)
          << ",\n      \"percentiles_ns\": {";
        bool pfirst = true;
        for (double p : detail::kExportPercentiles) {
            if (!pfirst) f << ", ";
            pfirst = false;
            f << '"' << std::defaultfloat << std::setprecision(6) << p << "\": " << std::fixed
              << std::setprecision(2) << detail::fixed_ns(h.percentile(p), conv, ov);
        }
        f << "},\n      \"buckets\": [";
        detail::write_buckets(f, h, conv, ov);
        f << ']';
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

// Uzantıya göre seç: .json ya da .csv (diğerleri: csv).
inline bool write_profile(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                          ticks_t ov, const ProfileMeta& meta, const std::string& path) {
    bool json = path.size() >= 5 && path.compare(path.size() - 5, 5, ".json") == 0;
    bool ok = json ? write_profile_json(entries, conv, ov, meta, path.c_str())
                   : write_profile_csv(entries, conv, ov, meta, path.c_str());
    std::fprintf(stderr, ok ? "lat: profil yazildi -> %s\n" : "lat: HATA, yazilamadi -> %s\n",
                 path.c_str());
    return ok;
}

// LAT_OUTPUT="a.json,b.csv" -> her birine yaz.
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
