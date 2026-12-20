// lat/timeseries.hpp — Sabit bellekli zaman-dilimli gecikme kaydı (Time Series & Heatmap).
//
// Tek bir Histogram tüm ölçümleri tek sepette toplar; "o 2 ms'lik sıçrama
// 1. saniyede mi oldu, ısınmada mı, yoksa her 500 ms'de bir periyodik mi?"
// sorusunu yanıtlayamaz.
//
// Çözüm: zamanı eşit genişlikli dilimlere (ör. 50 ms) böl ve her dilim için
// önceden ayrılmış küçük bir Histogram<SubBucketBits> tut:
//   - SubBucketBits = 4 -> 976 kova ≈ 7.8 KB/dilim (max göreli hata %6.25).
//   - 256 dilim ≈ 2 MB, kurucuda BİR kez ayrılır; sıcak yolda `new` YOK.
//   - JSON çıktısı hem zaman çizgisi (p50/p90/p99/p99.9) hem 2D ısı haritası
//     (Brendan Gregg tarzı latency heatmap) için ham kovaları içerir.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "clock.hpp"
#include "export.hpp"
#include "histogram.hpp"
#include "overhead.hpp"

namespace lat {

template <unsigned SubBucketBits = 4>
class TimeSeries {
public:
    using SliceHist = Histogram<SubBucketBits>;

    TimeSeries(std::string name, const TickConverter& conv, double slice_ms = 50.0,
               std::size_t max_slices = 256, const Overhead& ov = {})
        : name_(std::move(name)),
          conv_(conv),
          ov_(ov),
          slice_ms_(slice_ms > 0.0 ? slice_ms : 50.0),
          slice_ticks_(std::max<ticks_t>(1, conv.from_ns(slice_ms_ * 1e6))),
          slices_(std::max<std::size_t>(1, max_slices)) {}

    // Zaman ekseninin başlangıç noktasını sabitle (çağrılmazsa ilk kayıtta başlar).
    void start(ticks_t t0 = Clock::start()) noexcept {
        t0_ = t0;
        started_ = true;
    }

    // Sıcak yol: caller zaten Clock::stop() okuduysa ek saat okuması yapmaz.
    void record(ticks_t now, ticks_t duration) noexcept {
        if (!started_) {
            t0_ = now;
            started_ = true;
        }
        ticks_t elapsed = now > t0_ ? (now - t0_) : 0;
        std::size_t idx = static_cast<std::size_t>(elapsed / slice_ticks_);
        if (idx >= slices_.size()) {
            ++dropped_;
            return;
        }
        slices_[idx].record(ov_.correct(duration));
        if (idx + 1 > active_slices_) active_slices_ = idx + 1;
    }

    void record(ticks_t duration) noexcept { record(Clock::stop(), duration); }

    void reset() noexcept {
        for (std::size_t i = 0; i < active_slices_; ++i) slices_[i].reset();
        active_slices_ = 0;
        dropped_ = 0;
        started_ = false;
        t0_ = 0;
    }

    const std::string& name() const noexcept { return name_; }
    const TickConverter& converter() const noexcept { return conv_; }
    const Overhead& overhead() const noexcept { return ov_; }
    double slice_ms() const noexcept { return slice_ms_; }
    std::size_t slice_count() const noexcept { return active_slices_; }
    std::size_t max_slices() const noexcept { return slices_.size(); }
    std::uint64_t dropped() const noexcept { return dropped_; }
    const SliceHist& slice(std::size_t i) const noexcept { return slices_[i]; }

    // Tüm dilimleri tek bir toplam histograma indirger (toplam çağrı kontrolü vb.).
    std::uint64_t total_calls() const noexcept {
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < active_slices_; ++i) sum += slices_[i].count();
        return sum;
    }

private:
    std::string name_;
    TickConverter conv_;
    Overhead ov_;
    double slice_ms_;
    ticks_t slice_ticks_;
    std::vector<SliceHist> slices_;
    std::size_t active_slices_ = 0;
    std::uint64_t dropped_ = 0;
    ticks_t t0_ = 0;
    bool started_ = false;
};

template <unsigned S>
inline bool write_timeseries_json(const TimeSeries<S>& ts, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return false;

    const auto& conv = ts.converter();
    std::fprintf(f,
                 "{\n  \"mode\": \"timeseries\",\n  \"name\": \"%s\",\n"
                 "  \"clock\": \"%s\",\n  \"ghz\": %.4f,\n  \"overhead_ns\": %.2f,\n"
                 "  \"slice_ms\": %.3f,\n  \"dropped\": %llu,\n  \"slices\": [",
                 detail::json_escape(ts.name()).c_str(),
                 detail::json_escape(Clock::name).c_str(), conv.ghz(),
                 conv.to_ns(ts.overhead().min), ts.slice_ms(),
                 static_cast<unsigned long long>(ts.dropped()));

    for (std::size_t i = 0; i < ts.slice_count(); ++i) {
        const auto& h = ts.slice(i);
        double t_ms = static_cast<double>(i) * ts.slice_ms();
        std::fprintf(f,
                     "%s\n    {\n      \"t_ms\": %.3f,\n      \"calls\": %llu,\n"
                     "      \"min_ns\": %.2f,\n      \"mean_ns\": %.2f,\n"
                     "      \"p50_ns\": %.2f,\n      \"p90_ns\": %.2f,\n"
                     "      \"p99_ns\": %.2f,\n      \"p999_ns\": %.2f,\n"
                     "      \"max_ns\": %.2f,\n      \"buckets\": [",
                     i == 0 ? "" : ",", t_ms, static_cast<unsigned long long>(h.count()),
                     conv.to_ns(h.min()), conv.to_ns(h.mean()),
                     conv.to_ns(h.percentile(50.0)), conv.to_ns(h.percentile(90.0)),
                     conv.to_ns(h.percentile(99.0)), conv.to_ns(h.percentile(99.9)),
                     conv.to_ns(h.max()));

        bool bfirst = true;
        for (std::size_t b = 0; b < TimeSeries<S>::SliceHist::kBucketCount; ++b) {
            std::uint64_t c = h.count_at_index(b);
            if (!c) continue;
            std::fprintf(f, "%s[%.2f, %llu]", bfirst ? "" : ", ",
                         conv.to_ns(TimeSeries<S>::SliceHist::highest_of(b)),
                         static_cast<unsigned long long>(c));
            bfirst = false;
        }
        std::fprintf(f, "]\n    }");
    }
    std::fprintf(f, "\n  ]\n}\n");
    bool ok = std::fclose(f) == 0;
    std::fprintf(stderr, ok ? "lat: zaman serisi yazildi -> %s\n" : "lat: HATA, yazilamadi -> %s\n",
                 path.c_str());
    return ok;
}

template <unsigned S>
inline void report_timeseries(const TimeSeries<S>& ts, std::FILE* out = stdout) {
    const auto& conv = ts.converter();
    std::fprintf(out,
                 "\n== lat zaman serisi: %s | %zu dilim (%.1f ms) | toplam %llu olcum ==\n",
                 ts.name().c_str(), ts.slice_count(), ts.slice_ms(),
                 static_cast<unsigned long long>(ts.total_calls()));
    std::fprintf(out, "%10s %10s %10s %10s %10s %10s\n", "t(ms)", "adet", "p50", "p99", "p99.9", "max");
    std::size_t step = ts.slice_count() > 20 ? (ts.slice_count() + 19) / 20 : 1;
    for (std::size_t i = 0; i < ts.slice_count(); i += step) {
        const auto& h = ts.slice(i);
        std::fprintf(out, "%10.1f %10llu %10.1f %10.1f %10.1f %10.1f   (ns)\n",
                     static_cast<double>(i) * ts.slice_ms(),
                     static_cast<unsigned long long>(h.count()),
                     conv.to_ns(h.percentile(50.0)), conv.to_ns(h.percentile(99.0)),
                     conv.to_ns(h.percentile(99.9)), conv.to_ns(h.max()));
    }
    if (ts.dropped()) {
        std::fprintf(out, "(%llu olcum max_slices siniri nedeniyle atlandi)\n",
                     static_cast<unsigned long long>(ts.dropped()));
    }
    const char* env = std::getenv("LAT_OUTPUT");
    if (env && *env) write_timeseries_json(ts, env);
}

}  // namespace lat
