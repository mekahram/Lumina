# lat — öğrenme amaçlı C++17 latency ölçüm kütüphanesi

Header-only. Adım adım birlikte geliştiriyoruz.

## Yol haritası
1. **Saat (clock)** — x86 `rdtsc`+`lfence`, ARM64 `cntvct_el0`+`isb`, `chrono` yedeği; TSC kalibrasyonu  ✅
2. **Histogram** — sabit bellekli (HdrHistogram benzeri), sıcak yolda `new` yok; p50/p99/p99.9/p99.99/max  ✅
3. **Overhead** — ölçüm maliyetini ölç ve raporla (istersen çıkar)  ✅
4. **İki ölçüm modu** — `LAT_SCOPE("isim")` (hassas, işaretlediğin yerler) ve `-finstrument-functions` (kodu değiştirmeden keşif haritası)  ✅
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

## İki ölçüm modu

**Mod A — hassas, işaretlediğin yerler**
```cpp
#include <lat/lat.hpp>
void on_message(...) {
    LAT_FUNCTION();                 // tüm fonksiyon
    { LAT_SCOPE("risk"); ... }      // sadece bu blok
}
int main() { ...; lat::profile_report(); }
```
`-DLAT_DISABLE` ile tüm makrolar boşalır (sıfır maliyet).

**Mod B — kodu değiştirmeden keşif haritası**
```cmake
lat_enable_instrumentation(benim_programim)   # -finstrument-functions + kancalar
```
Rapor program bitince stderr'e basılır. Süreler kapsayıcıdır ve her alt çağrı
ebeveynine kanca vergisi ekler: kaba harita için iyi, nanosaniye hassasiyeti için Mod A.

## Derleme
```sh
cmake -S . -B build && cmake --build build -j
./build/clock_demo
./build/profile_demo_scope      # Mod A
./build/profile_demo_instr      # Mod B
cd build && ctest --output-on-failure
```
