# lat — öğrenme amaçlı C++17 latency ölçüm kütüphanesi

[![ci](https://github.com/mekahram/Lumina/actions/workflows/ci.yml/badge.svg)](https://github.com/mekahram/Lumina/actions/workflows/ci.yml)

Header-only. Adım adım birlikte geliştiriyoruz.

## Yol haritası
1. **Saat (clock)** — x86 `rdtsc`+`lfence`, ARM64 `cntvct_el0`+`isb`, `chrono` yedeği; TSC kalibrasyonu  ✅
2. **Histogram** — sabit bellekli (HdrHistogram benzeri), sıcak yolda `new` yok; p50/p99/p99.9/p99.99/max  ✅
3. **Overhead** — ölçüm maliyetini ölç ve raporla (istersen çıkar)  ✅
4. **İki ölçüm modu** — `LAT_SCOPE("isim")` (hassas, işaretlediğin yerler) ve `-finstrument-functions` (kodu değiştirmeden keşif haritası)  ✅
5. **Benchmark runner** — warm-up, `do_not_optimize` / `clobber_memory`, CPU pinning, çekirdek değişimi kontrolü  ✅
6. **Coordinated omission** — sabit hızlı (rate) yük üretip "olması gereken başlangıç"tan ölçmek  ✅
7. Raporlama (tablo / CSV / JSON + grafik), örnekler, testler, CI (Linux x86 + macOS ARM)  ✅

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
lat::Bench b;                                // kalibrasyon + vergi ölçümü
b.run("map lookup", [&]{ lat::do_not_optimize(m.find(k)); });
b.report();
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

## Sonuçları dosyaya aktarma (CSV / JSON)

```sh
LAT_OUTPUT=profil.json,profil.csv ./build/profile_demo_scope   # Mod A
LAT_OUTPUT=profil.json            ./build/profile_demo_instr   # Mod B
```
Mod A'da kodla da yazabilirsin: `lat::profile_save("profil.json");`

- **CSV**: her ölçüm noktası için bir satır (`name,calls,total_ns,mean_ns,min_ns,p50_ns,...,max_ns`).
  İlk satır `#` ile başlayan üst bilgi: `pandas.read_csv(f, comment='#')`.
- **JSON**: aynı özet + `buckets`: boş olmayan histogram kovaları `[üst sınır ns, adet]`.
  Dağılım grafiği ya da istediğin yüzdelik buradan hesaplanabilir.
- Tüm süreler ns ve saat vergisi düşülmüş; düşülen miktar `overhead_ns` alanında.

## Toplu (batch) ölçüm

Saat kabaysa (Apple Silicon: 1 tick = 41.7 ns) kısa işleri tek tek ölçmek anlamsızdır.
```cpp
b.options().batch = 0;     // otomatik: örnek başına >= 100 tick olacak kadar çağrı
b.options().batch = 64;    // ya da elle
```
İki bedeli var: (1) kuyruk ortalamaya karışır (p99.99 gizlenir), (2) ardışık çağrılar
bağımsızsa CPU onları üst üste çalıştırır ve **latency yerine throughput** ölçülür.
Bu yüzden varsayılan `batch = 1`. Bkz. `examples/batch_demo.cpp`.

## Coordinated omission

```cpp
auto r = lat::run_at_rate("feed", 100000 /*istek/s*/, 1000000, [&]{ on_message(); }, conv, ov);
lat::report_rate(r, conv);   // service (naive) ve response (planlanandan) yan yana
```
Eski veriyi kurtarmak için: `hist.record_corrected(sure, beklenen_aralik)`.

![coordinated omission](docs/coordinated_omission.png)

Aynı iş, aynı takılmalar: mavi (naive) p99'da 150 ns diyor, turuncu (doğru) 1 ms'ye yakın.

## Grafik

```sh
LAT_OUTPUT=co.json ./build/co_demo
python3 tools/plot_profile.py co.json -o co.png      # pip install matplotlib
```

## Derleme
```sh
cmake -S . -B build && cmake --build build -j
./build/clock_demo
./build/profile_demo_scope      # Mod A
./build/profile_demo_instr      # Mod B
cd build && ctest --output-on-failure
```
