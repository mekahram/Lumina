// Toplu (batch) ölçüm demosu: ne kazandırır, neyi gizler?
//
// Bu programı hem x86'da (TSC ~0.4 ns/tick) hem Apple Silicon'da
// (24 MHz, 41.7 ns/tick) çalıştırıp karşılaştırmak öğretici.
#include <lat/lat.hpp>
#include <cstdint>

int main() {
    lat::BenchOptions opt;
    opt.iterations = 2000000;
    lat::Bench b(opt);
    std::printf("Saat: %s, 1 tick = %.2f ns\n", lat::Clock::name,
                b.converter().to_ns(lat::ticks_t{1}));

    // Çok kısa bir iş (~birkaç ns): bir limit kontrolü.
    std::int64_t px = 1000;
    auto tiny = [&] {
        lat::do_not_optimize(px);
        bool ok = px > 0 && px < 1000000;
        lat::do_not_optimize(ok);
    };

    // Kısa iş + nadir takılma: her 10 000 çağrıda bir ~2 µs.
    long n = 0;
    lat::ticks_t stall = lat::calibrate().from_ns(2000);
    auto spiky = [&] {
        std::uint64_t x = static_cast<std::uint64_t>(n);
        lat::do_not_optimize(x);
        for (int i = 0; i < 10; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
        if (++n % 10000 == 0) {
            lat::ticks_t until = lat::Clock::start() + stall;
            while (lat::Clock::start() < until) {
            }
        }
    };

    b.options().batch = 1;
    b.run("tiny (tek tek)", tiny);
    b.options().batch = 0;
    b.run("tiny (otomatik)", tiny);
    b.options().batch = 1;
    b.run("spiky (tek tek)", spiky);
    b.options().batch = 0;
    b.run("spiky (otomatik)", spiky);
    b.options().batch = 256;
    b.run("spiky (256)", spiky);
    b.report();

    std::printf(
        "\nOkuma rehberi:\n"
        " - tiny: tek tek olcumde p50 saatin cozunurlugune takilir; batch gercek degeri verir.\n"
        " - spiky: 2 us'lik takilma tek tek olcumde p99.99'da gorunur, buyuk batch'te\n"
        "   ortalamaya karisip kaybolur. Batch = ortalama icin iyi, kuyruk icin kor.\n"
        " - DIKKAT: batch'te ardisik cagrilar bagimsizsa CPU onlari ust uste calistirir;\n"
        "   olculen sey latency degil THROUGHPUT olur (spiky tek tek ~17 ns, batch'te ~4 ns).\n");
}
