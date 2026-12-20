# lat — öğrenme amaçlı C++17 latency ölçüm kütüphanesi

Header-only. Adım adım birlikte geliştiriyoruz.

## Yol haritası
1. **Saat (clock)** — x86 `rdtsc`+`lfence`, ARM64 `cntvct_el0`+`isb`, `chrono` yedeği; TSC kalibrasyonu  ✅
2. **Histogram** — sabit bellekli (HdrHistogram benzeri), sıcak yolda `new` yok; p50/p99/p99.9/p99.99/max  ✅
3. **Overhead** — ölçüm maliyetini ölç ve raporla (istersen çıkar)  ✅
4. **İki ölçüm modu** — `LAT_SCOPE("isim")` (hassas, işaretlediğin yerler) ve `-finstrument-functions` (kodu değiştirmeden keşif haritası)
5. **Benchmark runner** — warm-up, `DoNotOptimize` / `ClobberMemory`, CPU pinning, aux core-id kontrolü
6. **Coordinated omission** — sabit hızlı (rate) yük üretip "olması gereken başlangıç"tan ölçmek
7. Raporlama (tablo / CSV), örnekler, testler

## Hedef API (taslak)
```cpp
#include <lat/lat.hpp>

auto conv = lat::calibrate();
lat::Histogram h;                          // sabit bellek
for (...) {
    auto t0 = lat::Clock::start();
    work();
    h.record(lat::Clock::stop() - t0);     // ham tick kaydı, ucuz
}
lat::report(h, conv);                      // p50 p99 p99.9 p99.99 max (ns)

// ya da hepsini yapan runner:
lat::bench("map lookup", [&]{ lat::do_not_optimize(m.find(k)); });
```

## Derleme
```sh
cmake -S . -B build && cmake --build build -j
./build/clock_demo
cd build && ctest --output-on-failure
```
