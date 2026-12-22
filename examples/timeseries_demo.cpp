// Zaman serisi ve 2D gecikme ısı haritası (heatmap) demosu.
//
// Senaryo (~1.2 saniye):
//   - İlk 150 ms: soğuk/ısınma dönemi (daha yavaş iş)
//   - Orta dönem: normal hızlı yol + her ~200 ms'de bir periyodik 40 µs takılma
//   - Son 300 ms: artan yük / iki modlu gecikme (bazı çağrılar 4x ağır)
//
// Kullanım:
//   LAT_OUTPUT=ts.json ./build/timeseries_demo
//   python3 tools/plot_profile.py ts.json -o ts.html
//   uv run --with matplotlib python3 tools/plot_profile.py ts.json --kind timeseries -o ts.png
#include <lat/lat.hpp>
#include <cstdint>

static void busy_work(int rounds) {
    std::uint64_t x = 1;
    lat::do_not_optimize(x);
    for (int i = 0; i < rounds; ++i)
        x = (x ^ (x >> 29)) * 6364136223846793005ULL;
    lat::do_not_optimize(x);
}

int main() {
    auto conv = lat::calibrate();
    auto ov = lat::measure_overhead();

    lat::TimeSeries<> ts("piyasa_akis", conv, 25.0 /*ms/dilim*/, 120 /*max 3 sn*/, ov);
    const lat::ticks_t start = lat::Clock::start();
    const lat::ticks_t total_dur = conv.from_ns(1.2e9);  // 1.2 saniye
    ts.start(start);

    long iter = 0;
    long last_spike_bucket = -1;
    while (true) {
        lat::ticks_t t0 = lat::Clock::start();
        double elapsed_ms = conv.to_ns(t0 - start) / 1e6;
        if (t0 - start >= total_dur) break;

        int rounds = 40;
        if (elapsed_ms < 150.0) {
            rounds = 220;  // soğuk / ısınma fazı
        } else if (elapsed_ms > 900.0 && (iter % 4 == 0)) {
            rounds = 180;  // son fazda ikinci mod (bimodal yük)
        }
        busy_work(rounds);

        // Her 200 ms'de bir kısa bir "log flush / GC" takılması (~40 µs)
        long spike_bucket = static_cast<long>(elapsed_ms / 200.0);
        if (spike_bucket > 0 && spike_bucket != last_spike_bucket) {
            last_spike_bucket = spike_bucket;
            lat::ticks_t until = lat::Clock::start() + conv.from_ns(40000.0);
            while (lat::Clock::start() < until) {
            }
        }

        lat::ticks_t t1 = lat::Clock::stop();
        ts.record(t1, t1 - t0);
        ++iter;
    }

    lat::report_timeseries(ts);
}
