// Adım 1 demo: hangi saat seçildi, frekansı ne, boş ölçümün maliyeti ne?
#include <lat/clock.hpp>
#include <cstdio>

int main() {
    std::printf("Saat arka ucu : %s\n", lat::Clock::name);

    auto conv = lat::calibrate();
    std::printf("Frekans       : %.4f GHz (1 tick = %.3f ns)\n", conv.ghz(),
                conv.to_ns(lat::ticks_t{1}));

    // Ölçüm maliyeti (overhead): arada HİÇBİR şey yokken start->stop farkı.
    // Bu, her ölçümüne eklenen "taban" gürültüdür. (Adım 3'te düzgününü yapacağız.)
    constexpr int N = 100000;
    lat::ticks_t min_t = ~lat::ticks_t{0}, sum = 0;
    for (int i = 0; i < N; ++i) {
        lat::ticks_t a = lat::Clock::start();
        lat::ticks_t b = lat::Clock::stop();
        lat::ticks_t d = b - a;
        sum += d;
        if (d < min_t) min_t = d;
    }
    std::printf("Boş ölçüm     : min %.1f ns, ortalama %.1f ns (%d tekrar)\n", conv.to_ns(min_t),
                conv.to_ns(static_cast<double>(sum) / N), N);

    // aux kontrolü: start ve stop aynı çekirdekte mi?
    unsigned aux1 = 0, aux2 = 0;
    lat::Clock::stop(aux1);
    lat::Clock::stop(aux2);
    std::printf("Core id (aux) : %u -> %u%s\n", aux1, aux2,
                aux1 == aux2 ? "" : "  (çekirdek değişti!)");
}
