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
//   3) MIGRATION KONTROLÜ: ölçüm öncesi ve sonrası çekirdek farklıysa o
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
    int pin_cpu = -1;                 // >= 0 ise bu çekirdeğe sabitle (Linux)
    bool discard_migrated = true;     // çekirdek değiştiren örnekleri at
};

struct BenchResult {
    std::string name;
    std::unique_ptr<Histogram<>> hist;  // vergi DÜŞÜLMÜŞ tick'ler
    long migrated = 0;                  // çekirdek değiştiren örnek sayısı
};

class Bench {
public:
    explicit Bench(BenchOptions opt = {}) : opt_(opt), conv_(calibrate()) {
        if (opt_.pin_cpu >= 0) {
            pinned_ = pin_to_cpu(opt_.pin_cpu);
            if (!pinned_)
                std::fprintf(stderr, "lat: cekirdek %d'e sabitlenemedi (bu platformda desteklenmiyor olabilir)\n",
                             opt_.pin_cpu);
        }
        prefer_performance_cores();  // macOS'ta P çekirdeği ipucu; diğerlerinde no-op
        ov_ = measure_overhead();    // sabitlemeden SONRA ölç: aynı çekirdekte
    }

    BenchOptions& options() noexcept { return opt_; }
    const TickConverter& converter() const noexcept { return conv_; }
    const Overhead& overhead() const noexcept { return ov_; }

    template <class F>
    const BenchResult& run(std::string name, F&& fn) {
        BenchResult r{std::move(name), std::make_unique<Histogram<>>(), 0};
        Histogram<>& h = *r.hist;   // ölçümden ÖNCE ayrıldı

        for (long i = 0; i < opt_.warmup_iterations; ++i) {
            fn();
            clobber_memory();
        }

        for (long i = 0; i < opt_.iterations; ++i) {
            int cpu0 = current_cpu();
            ticks_t t0 = Clock::start();
            fn();
            ticks_t t1 = Clock::stop();
            int cpu1 = current_cpu();
            if (cpu0 != cpu1) {
                ++r.migrated;
                if (opt_.discard_migrated) continue;
            }
            h.record(ov_.correct(t1 - t0));
        }
        results_.push_back(std::move(r));
        return results_.back();
    }

    void report(std::FILE* out = stdout) {
        std::fprintf(out, "\n== lat bench | saat: %s, %.3f GHz | vergi %.1f ns dusuldu | %s ==\n",
                     Clock::name, conv_.ghz(), conv_.to_ns(ov_.min),
                     pinned_ ? "sabitlendi" : "sabitlenmedi");
        print_header(out);
        for (auto& r : results_) {
            print_row(r.name.c_str(), summarize(*r.hist, conv_), out);
            if (r.migrated)
                std::fprintf(out, "%-24s ^ %ld ornek cekirdek degistirdi%s\n", "", r.migrated,
                             opt_.discard_migrated ? " (atildi)" : "");
        }
        // Dosyaya aktarım: histogramlar zaten vergi düşülmüş -> ov = 0.
        std::vector<ProfileEntry> entries;
        for (auto& r : results_) {
            auto copy = std::make_unique<Histogram<>>(*r.hist);
            entries.push_back({r.name, std::move(copy)});
        }
        write_profile_from_env(entries, conv_, 0,
                               ProfileMeta{"bench", Clock::name, conv_.ghz(), conv_.to_ns(ov_.min)});
    }

    const std::vector<BenchResult>& results() const noexcept { return results_; }

private:
    BenchOptions opt_;
    TickConverter conv_;
    Overhead ov_;
    bool pinned_ = false;
    std::vector<BenchResult> results_;
};

}  // namespace lat
