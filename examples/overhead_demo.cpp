// Adım 3 demo: çok kısa bir işi ölçünce vergi ne kadar yanıltır?
#include <lat/lat.hpp>
#include <memory>

int main() {
    auto conv = lat::calibrate();
    auto ov = lat::measure_overhead();
    std::printf("Saat: %s | ölçüm vergisi: min %.1f ns, p50 %.1f ns, p99 %.1f ns\n\n",
                lat::Clock::name, conv.to_ns(ov.min), conv.to_ns(ov.p50), conv.to_ns(ov.p99));

    auto raw = std::make_unique<lat::Histogram<>>();
    auto fixed = std::make_unique<lat::Histogram<>>();

    // Ölçülen iş: ~birkaç ns'lik bir hesap (64 adımlık bağımlı çarpma zinciri).
    volatile std::uint64_t seed = 12345;
    for (int i = 0; i < 1000000; ++i) {
        std::uint64_t x = seed;
        auto t0 = lat::Clock::start();
        for (int k = 0; k < 64; ++k)
            x = x * 6364136223846793005ULL + 1;
        auto t1 = lat::Clock::stop();
        seed = x;  // sonucu kullan ki derleyici silmesin
        raw->record(t1 - t0);
        fixed->record(ov.correct(t1 - t0));
    }

    lat::print_header();
    lat::report("ham", *raw, conv);
    lat::report("vergi dusulmus", *fixed, conv);
    // Dikkat: TSC çekirdeğin GERÇEK frekansında değil, sabit "nominal" frekansta
    // sayar (constant_tsc). CPU turbo'ya çıkınca 192 çekirdek cycle'ı daha az
    // TSC tick'i tutar. Yani TSC "duvar saati" zamanı ölçer, cycle sayısı değil.
    double ns = fixed->percentile(50.0) ? conv.to_ns(fixed->percentile(50.0)) : 0.0;
    std::printf("\n64 bagimli carpma x 3 cycle = 192 cekirdek cycle'i.\n"
                "Duzeltilmis p50 = %.1f ns  ->  tahmini cekirdek frekansi ~%.2f GHz "
                "(TSC nominal: %.2f GHz)\n",
                ns, ns > 0 ? 192.0 / ns : 0.0, conv.ghz());
}
