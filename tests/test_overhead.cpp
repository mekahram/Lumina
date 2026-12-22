#include <lat/lat.hpp>
#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                            \
            ++failures;                                                                            \
        }                                                                                          \
    } while (0)

int main() {
    auto conv = lat::calibrate(std::chrono::milliseconds(50));
    auto ov = lat::measure_overhead(200000, 20000);

    // Sıralama tutarlı olmalı ve vergi makul olmalı (< 1 µs).
    CHECK(ov.min <= ov.p50 && ov.p50 <= ov.p99);
    CHECK(conv.to_ns(ov.min) < 1000.0);

    // correct(): asla taşmamalı, asla min'den fazla çıkarmamalı.
    CHECK(ov.correct(0) == 0);
    CHECK(ov.correct(ov.min) == 0);
    CHECK(ov.correct(ov.min + 5) == 5);

    // Boş ölçümler düzeltildikten sonra çoğunlukla ~0 olmalı.
    lat::Histogram<> h;
    for (int i = 0; i < 100000; ++i) {
        auto a = lat::Clock::start();
        auto b = lat::Clock::stop();
        h.record(ov.correct(b - a));
    }
    std::printf(
        "vergi: min %.1f ns, p50 %.1f ns, p99 %.1f ns | düzeltilmiş boş ölçüm p50 = %.1f ns\n",
        conv.to_ns(ov.min), conv.to_ns(ov.p50), conv.to_ns(ov.p99), conv.to_ns(h.percentile(50)));
    // Düzeltilmiş en küçük değer, verginin kendi oynaklığından (p99 - min)
    // küçük olmalı. (== 0 beklemek gürültülü CI makinelerinde tutmuyor:
    // ikinci turun en iyi ölçümü ilk turunkine hiç denk gelmeyebilir.)
    CHECK(h.min() <= ov.p99 - ov.min);

    if (failures == 0) std::printf("OK: overhead testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
