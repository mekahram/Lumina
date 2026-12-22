// Adım 6 testleri: run_at_rate hızı tutuyor mu, takılmayı response'ta görüyor mu?
#include <lat/lat.hpp>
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
    auto conv = lat::calibrate(std::chrono::milliseconds(50));

    // 1) Takılma yok: gerçekleşen hız hedefe yakın olmalı.
    auto r1 = lat::run_at_rate("idle", 50000, 20000, [] {}, conv);
    std::printf("hedef 50000/s, gerceklesen %.0f/s\n", r1.achieved_per_sec);
    CHECK(r1.achieved_per_sec > 45000 && r1.achieved_per_sec < 55000);
    CHECK(r1.service->count() == 20000 && r1.response->count() == 20000);

    // 2) Tek bir 1 ms takılma, 10 µs aralık: arkasından ~100 istek geç kalır.
    //    service p99 küçük kalır, response p99 takılmayı göstermeli.
    long n = 0;
    auto r2 = lat::run_at_rate(
        "stall", 100000, 10000,
        [&] {
            if (++n == 5000) {
                auto until = lat::Clock::start() + conv.from_ns(1e6);
                while (lat::Clock::start() < until) {
                }
            }
        },
        conv);
    //    Geç kalan ~100 isteğin gecikmeleri 1000, 990, ..., 10 µs: en kötü
    //    %0.5'lik dilim (50 istek) en az ~500 µs beklemiş olmalı.
    double svc = conv.to_ns(r2.service->percentile(99.5));
    double rsp = conv.to_ns(r2.response->percentile(99.5));
    std::printf("p99.5: service %.0f ns, response %.0f ns\n", svc, rsp);
    CHECK(svc < 100e3);  // naive: takılmayı görmez
    CHECK(rsp > 300e3);  // doğru ölçüm: görür

    // 3) record_corrected: 10 birimlik aralıkla 100'lük değer -> 100,90,...,10 = 10 kayıt.
    lat::Histogram<> h;
    h.record_corrected(100, 10);
    CHECK(h.count() == 10 && h.min() == 10 && h.max() == 100);
    h.record_corrected(5, 10);  // aralıktan kısa: tek kayıt
    CHECK(h.count() == 11);

    // 4) Geçersiz hız / sıfır adet kenar durumları + overhead metadata aktarımı.
    lat::Overhead ov{7, 10, 20};
    auto r_bad = lat::run_at_rate("bad", 0.0, 100, [] {}, conv, ov);
    CHECK(r_bad.service->count() == 0 && r_bad.overhead_ticks == 7);
    auto r_zero = lat::run_at_rate("zero", 1000.0, 0, [] {}, conv, ov);
    CHECK(r_zero.service->count() == 0 && r_zero.response->count() == 0);

    int invalid_calls = 0;
    for (double rate : {std::numeric_limits<double>::quiet_NaN(),
                        std::numeric_limits<double>::infinity(), 1e-300, 1e-15}) {
        auto bad = lat::run_at_rate("invalid", rate, 10, [&] { ++invalid_calls; }, conv);
        CHECK(bad.service->count() == 0 && bad.response->count() == 0);
    }
    CHECK(invalid_calls == 0);

    if (failures == 0) std::printf("OK: rate testleri geçti\n");
    return failures == 0 ? 0 : 1;
}
