// lat/overhead.hpp — Adım 3: ölçüm maliyeti ("ölçüm vergisi").
//
// Her  t0 = start(); KOD; t1 = stop();  ölçümü aslında
//   KOD süresi + (start/stop'un kendi süresi + çitlerin beklettiği süre)
// döndürür. KOD çok kısaysa (ör. 5 ns) bu vergi (~20 ns) sonucu domine eder.
//
// Bu dosya:
//   1) measure_overhead(): arada hiçbir şey yokken start->stop farkının
//      dağılımını ölçer (min, p50, p99).
//   2) Overhead::correct(): ölçümden vergiyi GÜVENLE çıkarır.
//
// Neden min'i çıkarıyoruz, p50'yi değil?
//   Vergi de değişken bir sayı. p50 çıkarırsak, verginin şanslı (düşük) olduğu
//   ölçümlerde gerçek koddan da yemiş oluruz -> sonuç olduğundan iyi görünür.
//   min ise "verginin en az bu kadar olduğu" kesin alt sınır: hiçbir ölçümü
//   fazladan küçültmez. Kural: latency'yi asla olduğundan iyi gösterme.
#pragma once

#include <memory>
#include "clock.hpp"
#include "histogram.hpp"

namespace lat {

struct Overhead {
    ticks_t min = 0;   // çıkarılan değer
    ticks_t p50 = 0;   // bilgi amaçlı
    ticks_t p99 = 0;   // bilgi amaçlı: vergi de kuyruk yapabilir

    // Ölçülen süreden vergiyi çıkar. Negatif olamaz (unsigned taşmasına dikkat!).
    ticks_t correct(ticks_t measured) const noexcept {
        return measured > min ? measured - min : 0;
    }
};

// warmup: önce bir süre "boşa" ölçüm yap. Neden?
//   - İlk çağrılarda kod/veri cache'te değil, branch predictor eğitilmemiş.
//   - CPU güç tasarrufu modundan çıkıp frekansını yükseltmesi zaman alır.
// Bu ilk ölçümleri histograma katarsak vergiyi olduğundan yüksek buluruz.
inline Overhead measure_overhead(int iterations = 1000000, int warmup = 100000) {
    for (int i = 0; i < warmup; ++i) {
        ticks_t a = Clock::start();
        ticks_t b = Clock::stop();
        (void)a; (void)b;
    }
    auto h = std::make_unique<Histogram<>>();
    for (int i = 0; i < iterations; ++i) {
        ticks_t a = Clock::start();
        ticks_t b = Clock::stop();
        h->record(b - a);
    }
    return Overhead{h->min(), h->percentile(50.0), h->percentile(99.0)};
}

}  // namespace lat
