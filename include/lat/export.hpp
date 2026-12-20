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
#include <string>
#include <vector>
#include "clock.hpp"
#include "histogram.hpp"
#include "profile_report.hpp"

namespace lat {

struct ProfileMeta {
    const char* mode;            // "scope" ya da "instrument"
    const char* clock;           // Clock::name
    double ghz;
    double overhead_ns;          // düşülen saat vergisi
    double hook_tax_ns = 0.0;    // sadece Mod B: alt çağrı başına ebeveyne eklenen vergi
};

namespace detail {

inline double fixed_ns(std::uint64_t v, const TickConverter& conv, ticks_t ov) {
    return conv.to_ns(v > ov ? v - ov : ticks_t{0});
}

inline double fixed_total_ns(const Histogram<>& h, const TickConverter& conv, ticks_t ov) {
    double t = static_cast<double>(h.total()) - static_cast<double>(h.count()) * static_cast<double>(ov);
    return conv.to_ns(t > 0 ? t : 0.0);
}

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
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
    for (char c : s) { if (c == '"') out += '"'; out += c; }
    return out + "\"";
}

constexpr double kExportPercentiles[] = {50.0, 90.0, 99.0, 99.9, 99.99};

}  // namespace detail

inline bool write_profile_csv(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                              ticks_t ov, const ProfileMeta& meta, const char* path) {
    std::FILE* f = std::fopen(path, "w");
    if (!f) return false;
    // Üst bilgi yorum satırı olarak (pandas: read_csv(..., comment='#')).
    std::fprintf(f, "# mode=%s clock=%s ghz=%.4f overhead_ns=%.2f hook_tax_ns=%.2f\n", meta.mode,
                 meta.clock, meta.ghz, meta.overhead_ns, meta.hook_tax_ns);
    std::fprintf(f, "name,calls,total_ns,mean_ns,min_ns,p50_ns,p90_ns,p99_ns,p999_ns,p9999_ns,max_ns\n");
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        double total = detail::fixed_total_ns(h, conv, ov);
        std::fprintf(f, "%s,%llu,%.1f,%.2f,%.2f", detail::csv_escape(e.name).c_str(),
                     static_cast<unsigned long long>(h.count()), total,
                     h.count() ? total / static_cast<double>(h.count()) : 0.0,
                     detail::fixed_ns(h.min(), conv, ov));
        for (double p : detail::kExportPercentiles)
            std::fprintf(f, ",%.2f", detail::fixed_ns(h.percentile(p), conv, ov));
        std::fprintf(f, ",%.2f\n", detail::fixed_ns(h.max(), conv, ov));
    }
    return std::fclose(f) == 0;
}

inline bool write_profile_json(const std::vector<ProfileEntry>& entries, const TickConverter& conv,
                               ticks_t ov, const ProfileMeta& meta, const char* path) {
    std::FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f,
                 "{\n  \"mode\": \"%s\",\n  \"clock\": \"%s\",\n  \"ghz\": %.4f,\n"
                 "  \"overhead_ns\": %.2f,\n  \"hook_tax_ns\": %.2f,\n  \"entries\": [",
                 detail::json_escape(meta.mode).c_str(), detail::json_escape(meta.clock).c_str(),
                 meta.ghz, meta.overhead_ns, meta.hook_tax_ns);
    bool first = true;
    for (const auto& e : entries) {
        const auto& h = *e.hist;
        double total = detail::fixed_total_ns(h, conv, ov);
        std::fprintf(f, "%s\n    {\n      \"name\": \"%s\",\n      \"calls\": %llu,\n"
                        "      \"total_ns\": %.1f,\n      \"mean_ns\": %.2f,\n      \"min_ns\": %.2f,\n"
                        "      \"max_ns\": %.2f,\n      \"percentiles_ns\": {",
                     first ? "" : ",", detail::json_escape(e.name).c_str(),
                     static_cast<unsigned long long>(h.count()), total,
                     h.count() ? total / static_cast<double>(h.count()) : 0.0,
                     detail::fixed_ns(h.min(), conv, ov), detail::fixed_ns(h.max(), conv, ov));
        first = false;
        bool pfirst = true;
        for (double p : detail::kExportPercentiles) {
            std::fprintf(f, "%s\"%g\": %.2f", pfirst ? "" : ", ", p,
                         detail::fixed_ns(h.percentile(p), conv, ov));
            pfirst = false;
        }
        // Kovalar: [kovanın üst sınırı (ns), adet]. Sadece boş olmayanlar.
        // Vergi düşülünce 0 ns'ye kırpılan kovalar tek [0.00, toplam] girişinde birleşir.
        std::fprintf(f, "},\n      \"buckets\": [");
        bool bfirst = true;
        std::uint64_t zero_count = 0;
        for (std::size_t i = 0; i < Histogram<>::kBucketCount; ++i) {
            std::uint64_t c = h.count_at_index(i);
            if (!c) continue;
            std::uint64_t hi = Histogram<>::highest_of(i);
            if (hi <= ov) {
                zero_count += c;
                continue;
            }
            if (zero_count) {
                std::fprintf(f, "[0.00, %llu]", static_cast<unsigned long long>(zero_count));
                zero_count = 0;
                bfirst = false;
            }
            std::fprintf(f, "%s[%.2f, %llu]", bfirst ? "" : ", ",
                         detail::fixed_ns(hi, conv, ov),
                         static_cast<unsigned long long>(c));
            bfirst = false;
        }
        if (zero_count) {
            std::fprintf(f, "%s[0.00, %llu]", bfirst ? "" : ", ",
                         static_cast<unsigned long long>(zero_count));
        }
        std::fprintf(f, "]\n    }");
    }
    std::fprintf(f, "\n  ]\n}\n");
    return std::fclose(f) == 0;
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
        std::string p = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!p.empty()) write_profile(entries, conv, ov, meta, p);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
}

}  // namespace lat
