// lat/bench.hpp — Adım 5: küçük bir benchmark çalıştırıcı.
//
//   lat::Bench b;                              // kalibrasyon + vergi ölçümü (bir kez)
//   b.run("map.find", [&] { lat::do_not_optimize(m.find(k)); });
//   b.run("umap.find", [&] { lat::do_not_optimize(u.find(k)); });
//   b.report();                                // tablo (+ LAT_OUTPUT varsa dosya)
//
// Her run() şunları yapar:
//   1) WARM-UP: fonksiyonu kaydetmeden N kez çalıştır (cache, branch
//      predictor, CPU frekansı, lazy init, page fault'lar ısınsın).
//   2) ÖLÇÜM: her çağrıyı tek tek ölç (ortalama değil, DAĞILIM istiyoruz),
//      saat vergisini düş, histograma yaz.
//   3) TOPLU ÖLÇÜM (batch): saat kabaysa (Apple Silicon: 1 tick = 41.7 ns)
//      15 ns'lik bir işi tek tek ölçmek anlamsız: sonuç ya 0 ya 41.7 çıkar.
//      Çözüm: B çağrıyı tek seferde ölç, süreyi B'ye böl. Saat hatası (±1 tick)
//      B'ye bölünür. Bedeli: tek tek çağrıların kuyruğu ORTALAMAYA KARIŞIR;
//      B=64 iken bir çağrının 1 µs takılması örneğe sadece ~16 ns ekler.
//      Yani batch ortalamayı/p50'yi iyileştirir, p99.99'u GİZLER.
//      batch = 0 -> otomatik: bir örnek en az `batch_target_ticks` sürsün.
//
//      !!! DAHA BÜYÜK TUZAK: batch, LATENCY değil THROUGHPUT ölçer. Ardışık
//      çağrılar birbirinden bağımsızsa CPU (out-of-order) onları ÜST ÜSTE
//      çalıştırır: 17 ns'lik bir unordered_map::find, x8 batch'te 5.6 ns
//      görünür. Bu yüzden varsayılan batch = 1; batch'i bilerek aç.
//      Batch'te gerçek latency istiyorsan her çağrıyı bir öncekinin
//      sonucuna bağımlı yap (ör. bir sonraki anahtarı önceki sonuçtan türet).
//   4) MIGRATION KONTROLÜ: ölçüm öncesi ve sonrası çekirdek farklıysa o
//      örneği say (ve istenirse at). Linux'ta pinning açıkken 0 olmalı.
#pragma once

#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "clock.hpp"
#include "compiler.hpp"
#include "cpu.hpp"
#include "export.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "report.hpp"

namespace lat {

struct BenchOptions {
    long iterations = 1000000;        // ölçülen çağrı sayısı
    long warmup_iterations = 100000;  // kaydedilmeyen ısınma çağrıları
    int pin_cpu = -1;                 // >= 0 ise kalibrasyondan önce bu mantıksal CPU’ya sabitle
    bool discard_migrated = true;     // çekirdek değiştiren örnekleri at
    long batch = 1;                   // örnek başına çağrı; 1 = tek tek (latency), 0 = otomatik
    long batch_target_ticks = 100;    // otomatik batch: örnek >= 100 tick (~%1 saat hatası)
    long max_batch = 1 << 16;        // otomatik modda en az 1
};

// Histogramlar tam sayı tutuyor; batch'e bölünce kesir kaybolmasın diye
// değerleri "mili-tick" (tick * 1000) cinsinden kaydediyoruz.
constexpr std::uint64_t kSubTicks = 1000;

struct BenchResult {
    std::string name;
    std::unique_ptr<Histogram<>> hist;  // ÇAĞRI BAŞINA mili-tick, vergi düşülmüş
    long migrated = 0;                  // çekirdek değiştiren örnek sayısı
    long batch = 1;                     // örnek başına çağrı sayısı
    TickConverter conv{1.0};            // hist değerlerini ns'ye çevirir
};

class Bench {
public:
    explicit Bench(BenchOptions opt = {}) : opt_(opt) {
        if (opt_.pin_cpu >= 0) {
            if (pin_to_cpu(opt_.pin_cpu)) pinned_cpu_ = opt_.pin_cpu;
            else std::fprintf(stderr, "lat: could not pin this thread to CPU %d, continuing with existing affinity\n",
                              opt_.pin_cpu);
        }
        prefer_performance_cores();
        conv_ = calibrate();
        ov_ = measure_overhead();
    }

    int pinned_cpu() const noexcept { return pinned_cpu_; }

    BenchOptions& options() noexcept { return opt_; }
    const TickConverter& converter() const noexcept { return conv_; }
    const Overhead& overhead() const noexcept { return ov_; }

    // Otomatik batch: B'yi ikiye katlayarak, B çağrı en az hedef tick sürene
    // kadar büyüt. (5 denemenin en küçüğü: bir kesinti yanıltmasın.)
    template <class F>
    long choose_batch(F& fn) const {
        if (opt_.batch > 0) return opt_.batch;
        if (opt_.max_batch <= 1 || opt_.batch_target_ticks <= 0) return 1;
        for (long b = 1; b < opt_.max_batch; b *= 2) {
            ticks_t best = ~ticks_t{0};
            for (int trial = 0; trial < 5; ++trial) {
                ticks_t t0 = Clock::start();
                for (long k = 0; k < b; ++k) fn();
                ticks_t t1 = Clock::stop();
                ticks_t d = ov_.correct(t1 - t0);
                if (d < best) best = d;
            }
            if (best >= static_cast<ticks_t>(opt_.batch_target_ticks)) return b;
            if (b > opt_.max_batch / 2) break;  // doubling must fit in long
        }
        return opt_.max_batch;
    }

    template <class F>
    const BenchResult& run(std::string name, F&& fn) {
        for (long i = 0; i < opt_.warmup_iterations; ++i) {
            fn();
            clobber_memory();
        }

        const long batch = choose_batch(fn);
        BenchResult r{std::move(name), std::make_unique<Histogram<>>(), 0, batch,
                      TickConverter(conv_.ticks_per_ns() * static_cast<double>(kSubTicks))};
        Histogram<>& h = *r.hist;   // ölçümden ÖNCE ayrıldı

        // iterations = toplam çağrı bütçesi; örnek sayısı = iterations / batch
        // (yine de en az 1000 örnek alalım ki yüzdelikler anlamlı olsun).
        long samples = opt_.iterations / batch;
        if (samples < 1000) samples = 1000;

        for (long i = 0; i < samples; ++i) {
            int cpu0 = current_cpu();
            ticks_t t0 = Clock::start();
            for (long k = 0; k < batch; ++k) fn();
#if defined(LAT_CLOCK_X86) && defined(__linux__)
            // rdtscp hem zamanı hem çekirdek kimliğini tek komutta verir.
            unsigned aux1 = 0;
            ticks_t t1 = Clock::stop(aux1);
            int cpu1 = static_cast<int>(aux1 & 0xFFF);
#else
            ticks_t t1 = Clock::stop();
            int cpu1 = current_cpu();
#endif
            if (cpu0 != cpu1) {
                ++r.migrated;
                if (opt_.discard_migrated) continue;
            }
            // Vergi örnek başına BİR kez ödenir: önce düş, sonra böl.
            h.record(ov_.correct(t1 - t0) * kSubTicks / static_cast<std::uint64_t>(batch));
        }
        results_.push_back(std::move(r));
        return results_.back();
    }

    void report(std::FILE* out = stdout) {
        const auto affinity = pinned_cpu_ >= 0 ? "pinned to CPU " + std::to_string(pinned_cpu_)
                                               : "no pin applied by Bench";
        std::fprintf(out, "\n== lat bench | saat: %s, %.3f GHz | vergi %.1f ns dusuldu | %s ==\n",
                     Clock::name, conv_.ghz(), conv_.to_ns(ov_.min), affinity.c_str());
        print_header(out);
        for (auto& r : results_) {
            std::string label = r.batch > 1 ? r.name + " [x" + std::to_string(r.batch) + "]" : r.name;
            print_row(label.c_str(), summarize(*r.hist, r.conv), out);
            if (r.migrated)
                std::fprintf(out, "%-26s ^ %ld ornek cekirdek degistirdi%s\n", "", r.migrated,
                             opt_.discard_migrated ? " (atildi)" : "");
        }
        if (results_.empty()) return;
        // Dosyaya aktarım: histogramlar zaten vergi düşülmüş -> ov = 0.
        // Tüm sonuçlar mili-tick cinsinden, yani aynı dönüştürücü geçerli.
        std::vector<ProfileEntry> entries;
        for (auto& r : results_) {
            auto copy = std::make_unique<Histogram<>>(*r.hist);
            std::string label = r.batch > 1 ? r.name + " [x" + std::to_string(r.batch) + "]" : r.name;
            entries.push_back({label, std::move(copy)});
        }
        write_profile_from_env(entries, results_.front().conv, 0,
                               ProfileMeta{"bench", Clock::name, conv_.ghz(), conv_.to_ns(ov_.min)});
    }

    const std::vector<BenchResult>& results() const noexcept { return results_; }

private:
    BenchOptions opt_;
    TickConverter conv_{1.0};
    Overhead ov_;
    int pinned_cpu_ = -1;
    std::vector<BenchResult> results_;
};

}  // namespace lat
