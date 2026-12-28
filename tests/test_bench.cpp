// Adım 5 testleri: Bench örnek sayısı, do_not_optimize'ın işi korması, pinning.
#include <lat/lat.hpp>
#include <algorithm>
#include <cstdio>
#include <limits>

static int failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                            \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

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
        for (int i = 0; i < 1000; ++i)
            x = (x ^ (x >> 29)) * 6364136223846793005ULL;
        lat::do_not_optimize(x);
    });
    CHECK(r.batch == 1);  // varsayılan: tek tek (latency)
    CHECK(r.hist->count() + static_cast<std::uint64_t>(r.migrated) == 20000);
    double p50 = r.conv.to_ns(r.hist->percentile(50));
    std::printf("chain p50 = %.1f ns\n", p50);
    CHECK(p50 > 300.0);  // 3000 cycle, 10 GHz'de bile 300 ns

    // Lambda'nın state'i değişebilmeli (sayaç).
    long calls = 0;
    b.options().warmup_iterations = 10;
    b.options().iterations = 100;
    b.options().batch = 1;
    b.run("counter", [&] { ++calls; });
    CHECK(calls == 10 + 1000);  // warm-up + en az 1000 örnek

    // One call can already reach the default target in a coverage build.
    // Check automatic sizing, sample accounting and units at every optimization level.
    b.options().batch = 0;
    b.options().iterations = 200000;
    std::uint64_t v = 1;
    const auto& rb = b.run("tiny", [&] {
        v = v * 3 + 1;
        lat::do_not_optimize(v);
    });
    std::printf("tiny: otomatik batch = %ld, p50 = %.2f ns\n", rb.batch,
                rb.conv.to_ns(rb.hist->percentile(50)));
    CHECK(rb.batch >= 1 && rb.batch <= b.options().max_batch);
    CHECK((rb.batch & (rb.batch - 1)) == 0);
    if (rb.batch > 0) {
        const auto expected = std::max(1000L, b.options().iterations / rb.batch);
        CHECK(rb.hist->count() + static_cast<std::uint64_t>(rb.migrated) ==
              static_cast<std::uint64_t>(expected));
    }
    CHECK(rb.conv.ticks_per_ns() == b.converter().ticks_per_ns() * lat::kSubTicks);
#ifdef NDEBUG
    // Performance expectations apply to optimized builds.
    CHECK(rb.batch > 1);
    CHECK(rb.conv.to_ns(rb.hist->percentile(50)) < 50.0);
#endif

    // Elle batch: 1000 örnek x 8 çağrı.
    b.options().batch = 8;
    b.options().iterations = 8000;
    long c2 = 0;
    const auto& r8 = b.run("batch8", [&] { ++c2; });
    CHECK(c2 == b.options().warmup_iterations + 8000);
    CHECK(r8.batch == 8 && r8.hist->count() + static_cast<std::uint64_t>(r8.migrated) == 1000);

    b.options().batch = 0;
    b.options().max_batch = 0;
    b.options().iterations = 1000;
    long fallback_calls = 0;
    const auto& fallback = b.run("fallback", [&] { ++fallback_calls; });
    CHECK(fallback.batch == 1);
    CHECK(fallback_calls == b.options().warmup_iterations + 1000);
    CHECK(&r == &b.results().front());
    CHECK(r.name == "chain" && r.batch == 1);
    CHECK(rb.name == "tiny" && r8.batch == 8);
    auto noop = [] {};
    b.options().max_batch = -1;
    CHECK(b.choose_batch(noop) == 1);
    b.options().max_batch = 8;
    b.options().batch_target_ticks = -1;
    CHECK(b.choose_batch(noop) == 1);
    // An unreachable target must respect a non-power-of-two batch limit.
    b.options().max_batch = 7;
    b.options().batch_target_ticks = std::numeric_limits<long>::max();
    CHECK(b.choose_batch(noop) == 7);

#if defined(__linux__)
    CHECK(!lat::pin_to_cpu(-1));
    CHECK(!lat::pin_to_cpu(CPU_SETSIZE));
    // A container's CPU set may exclude CPU 0. The running CPU is allowed.
    const int allowed = sched_getcpu();
    CHECK(allowed >= 0);
    if (allowed >= 0 && allowed < CPU_SETSIZE) {
        CHECK(lat::pin_to_cpu(allowed));
        CHECK(lat::current_cpu() == allowed);
    }
#endif

    if (failures == 0) std::printf("OK: bench testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
