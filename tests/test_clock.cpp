// Adım 1 testleri — bağımlılıksız, basit assert tabanlı.
#include <lat/clock.hpp>
#include <lat/diagnostics.hpp>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
    // 1) Sayaç monoton artmalı.
    lat::ticks_t prev = lat::Clock::start();
    bool monotonic = true;
    for (int i = 0; i < 1000000; ++i) {
        lat::ticks_t t = lat::Clock::start();
        if (t < prev) monotonic = false;
        prev = t;
    }
    CHECK(monotonic);

    // 2) Frekans makul aralıkta olmalı (1 MHz .. 10 GHz).
    const auto calibration = lat::calibrate_clock(std::chrono::milliseconds(50));
    auto conv = calibration.converter;
    CHECK(calibration.trials == (lat::Clock::needs_calibration ? 3 : 0));
    CHECK(calibration.lowest <= conv.ticks_per_ns());
    CHECK(calibration.highest >= conv.ticks_per_ns());
    CHECK(!lat::detail::scaling_frequency(-1));
    const auto caps = lat::clock_capabilities();
#if defined(LAT_CLOCK_X86)
    CHECK(caps.rdtscp.value_or(true));
#else
    CHECK(!caps.invariant_tsc.has_value() && !caps.rdtscp.has_value());
    CHECK(calibration.lowest == calibration.highest);
#endif
    CHECK(conv.ticks_per_ns() > 0.001 && conv.ticks_per_ns() < 10.0);

    // 3) 20 ms is a minimum wait. A preempted thread may wait longer.
    // Bracket both clock reads so scheduling delays are not calibration errors.
    using sc = std::chrono::steady_clock;
    const auto before = sc::now();
    const auto c0 = lat::Clock::start();
    const auto start = sc::now();
    auto stop = start;
    while (stop - start < std::chrono::milliseconds(20))
        stop = sc::now();
    const auto c1 = lat::Clock::stop();
    const auto after = sc::now();
    using Nanoseconds = std::chrono::duration<double, std::nano>;
    const double lower = Nanoseconds(stop - start).count();
    const double upper = Nanoseconds(after - before).count();
    const double ns = conv.to_ns(c1 - c0);
    std::printf("Clock %.3f ms, steady_clock %.3f to %.3f ms\n", ns / 1e6, lower / 1e6,
                upper / 1e6);
    CHECK(ns >= lower * 0.98 && ns <= upper * 1.02);

    // 4) to_ns / from_ns tutarlı olmalı ve negatif/sıfır kenar durumlarda güvenli kalmalı.
    CHECK(std::llabs(static_cast<long long>(conv.from_ns(conv.to_ns(lat::ticks_t{1000000}))) -
                     1000000) <= 1);
    CHECK(conv.from_ns(-5.0) == 0);
    CHECK(conv.from_ns(std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(conv.from_ns(1e300) == std::numeric_limits<lat::ticks_t>::max());
    CHECK(lat::TickConverter(-2.0).from_ns(100) == 0);
    CHECK(lat::TickConverter(std::numeric_limits<double>::infinity()).from_ns(100) == 0);
    CHECK(lat::TickConverter(0.0).to_ns(lat::ticks_t{10}) == 0.0);

    if (failures == 0) std::printf("OK: tüm clock testleri geçti (%s)\n", lat::Clock::name);
    return failures == 0 ? 0 : 1;
}
