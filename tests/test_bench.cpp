// Adım 5 testleri: Bench örnek sayısı, do_not_optimize'ın işi korması, pinning.
#include <lat/lat.hpp>
#include <cstdio>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

int main() {
    lat::BenchOptions opt;
    opt.iterations = 20000;
    opt.warmup_iterations = 1000;
    lat::Bench b(opt);

    // 1000 adımlık BAĞIMLI zincir: her adım bir öncekini bekler, en az
    // ~3 cycle x 1000 = ~3000 cycle. do_not_optimize sayesinde silinmemeli.
    // Not: sadece "x = x*a + 1" yazınca Clang bunu cebirsel olarak yeniden
    // düzenleyip (x*a^2 + (a+1) ...) zinciri kısaltıyordu! xor-shift adımı
    // bu dönüşümü imkânsız kılıyor.
    const auto& r = b.run("chain", [] {
        std::uint64_t x = 1;
        lat::do_not_optimize(x);  // başlangıç değeri derleyiciye opak
        for (int i = 0; i < 1000; ++i) x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
    });
    CHECK(r.hist->count() + static_cast<std::uint64_t>(r.migrated) == 20000);
    double p50 = b.converter().to_ns(r.hist->percentile(50));
    std::printf("chain p50 = %.1f ns\n", p50);
    CHECK(p50 > 300.0);   // 3000 cycle, 10 GHz'de bile 300 ns

    // Lambda'nın state'i değişebilmeli (sayaç).
    long calls = 0;
    b.options().warmup_iterations = 10;
    b.options().iterations = 100;
    b.run("counter", [&] { ++calls; });
    CHECK(calls == 110);

#if defined(__linux__)
    CHECK(lat::pin_to_cpu(0));
    CHECK(lat::current_cpu() == 0);
#endif

    if (failures == 0) std::printf("OK: bench testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
