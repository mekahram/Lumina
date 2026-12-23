// Adım 6 demo: coordinated omission'ı gözle görmek.
//
// İşimiz normalde ~100 ns sürüyor ama her 20 000 çağrıda bir 2 ms takılıyor
// (GC, page fault, log flush, context switch... gerçek hayatta bolca var).
// Saniyede 100 000 istek gönderiyoruz (her 10 µs'de bir).
#include <lat/lat.hpp>
#include <cstdint>

int main() {
    auto conv = lat::calibrate();
    auto ov = lat::measure_overhead();

    long call = 0;
    auto work = [&] {
        std::uint64_t x = static_cast<std::uint64_t>(call);
        lat::do_not_optimize(x);
        for (int i = 0; i < 100; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
        if (++call % 20000 == 0) {  // nadir takılma: 2 ms
            lat::ticks_t until = lat::Clock::start() + conv.from_ns(2e6);
            while (lat::Clock::start() < until) {
            }
        }
    };

    constexpr double kRate = 100000;  // istek/sn
    constexpr long kCount = 1000000;  // 10 saniye

    // 1) Naive döngü: "çağır, ölç, hemen sonrakini çağır" (hız sınırı yok).
    auto naive = std::make_unique<lat::Histogram<>>();
    for (long i = 0; i < kCount; ++i) {
        auto t0 = lat::Clock::start();
        work();
        naive->record(ov.correct(lat::Clock::stop() - t0));
    }

    // 2) Aynı naive veriye HdrHistogram tarzı sonradan düzeltme.
    //    (Gerçek naive döngüde her ölçümü yeniden yazmak gerekirdi; burada
    //    histogramdan değil, örnekleri tekrar üreterek gösteriyoruz.)
    auto corrected = std::make_unique<lat::Histogram<>>();
    const lat::ticks_t interval = conv.from_ns(1e9 / kRate);
    call = 0;
    for (long i = 0; i < kCount; ++i) {
        auto t0 = lat::Clock::start();
        work();
        corrected->record_corrected(ov.correct(lat::Clock::stop() - t0), interval);
    }

    // 3) Doğrusu: sabit hızlı yük, planlanan başlangıçtan ölçüm.
    call = 0;
    auto r = lat::run_at_rate("sabit hiz 100k/s", kRate, kCount, work, conv, ov);

    std::printf("Is: ~100 ns, her 20 000 cagrida bir 2 ms takilma. Hedef hiz: 100 000 istek/s\n\n");
    lat::print_header();
    lat::report("1) naive dongu", *naive, conv);
    lat::report("2) naive + record_corr.", *corrected, conv);
    lat::report_rate(r, conv);
    std::printf("\nToplam surenin %%%.2f'i takilmada gecti, ama naive p99.9 bunu hic gormuyor.\n",
                100.0 * (kCount / 20000) * 2e6 / (kCount * 1e9 / kRate));
}
