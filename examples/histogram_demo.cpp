// Adım 2 demo: gerçek ölçümleri histograma koyup yüzdelik raporu almak.
#include <lat/lat.hpp>
#include <cstdlib>
#include <memory>

int main() {
    auto conv = lat::calibrate();
    std::printf("Saat: %s, %.3f GHz\n\n", lat::Clock::name, conv.ghz());

    // Histogram ~58 KB: yığında (stack) değil heap'te tutuyoruz. Ama bu ayırma
    // ölçümden ÖNCE bir kez yapılır; döngü içinde hiç bellek ayırmıyoruz.
    auto empty_h = std::make_unique<lat::Histogram<>>();
    auto malloc_h = std::make_unique<lat::Histogram<>>();

    constexpr int N = 1000000;

    // 1) Boş ölçüm: saatin kendi maliyeti (taban gürültü).
    for (int i = 0; i < N; ++i) {
        auto t0 = lat::Clock::start();
        auto t1 = lat::Clock::stop();
        empty_h->record(t1 - t0);
    }

    // 2) malloc(64) + free: ortalaması düşük ama kuyruğu (tail) uzun bir işlem.
    //    volatile pointer: derleyici "bu malloc boşuna" deyip silmesin diye
    //    (4. adımda bunun düzgün aracı DoNotOptimize'ı yazacağız).
    for (int i = 0; i < N; ++i) {
        auto t0 = lat::Clock::start();
        void* volatile p = std::malloc(64);
        std::free(p);
        auto t1 = lat::Clock::stop();
        malloc_h->record(t1 - t0);
    }

    lat::print_header();
    lat::report("bos olcum", *empty_h, conv);
    lat::report("malloc(64)+free", *malloc_h, conv);
}
