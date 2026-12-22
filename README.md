# lat — öğrenme amaçlı C++17 latency ölçüm kütüphanesi

[![ci](https://github.com/mekahram/Lumina/actions/workflows/ci.yml/badge.svg)](https://github.com/mekahram/Lumina/actions/workflows/ci.yml)

Temel API başlık tabanlıdır. Mod B ve oturum kaydı için isteğe bağlı derlenen hedefler vardır.

## Oturum kaydı ve analiz

[Oturum kılavuzu](docs/sessions.md) CMake entegrasyonunu, zaman çizelgesini, gecikme bütçelerini, çağrı ağaçlarını, donanım sayaçlarını, örneklemeyi ve CI kontrollerini anlatır. [İki iş parçacıklı örnek](examples/trace_demo.cpp) JSON ve ikili kayıt üretir.

```sh
cmake -S . -B build -DLAT_BUILD_TRACE=ON
cmake --build build --target trace_demo
./build/trace_demo
python3 tools/plot_profile.py session.lat -o session.html
```

## Yol haritası
1. **Saat (clock)** — x86 `rdtsc`+`lfence`, ARM64 `cntvct_el0`+`isb`, `chrono` yedeği; TSC kalibrasyonu  ✅
2. **Histogram** — sabit bellekli (HdrHistogram benzeri), sıcak yolda `new` yok; p50/p99/p99.9/p99.99/max  ✅
3. **Overhead** — ölçüm maliyetini ölç ve raporla (istersen çıkar)  ✅
4. **İki ölçüm modu** — `LAT_SCOPE("isim")` (hassas, işaretlediğin yerler) ve `-finstrument-functions` (kodu değiştirmeden keşif haritası)  ✅
5. **Benchmark runner** — warm-up, `do_not_optimize` / `clobber_memory`, CPU pinning, çekirdek değişimi kontrolü  ✅
6. **Coordinated omission** — sabit hızlı (rate) yük üretip "olması gereken başlangıç"tan ölçmek  ✅
7. Raporlama (tablo / CSV / JSON + grafik), örnekler, testler, CI (Linux, macOS ve Windows x64 üzerinde CPU ve kapsam testleri)  ✅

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

## Ölçümden önce CPU seçimi

Tek iş parçacığında tekrarlanabilir bir ölçüm için izin verilen bir mantıksal CPU
seçebilirsin. Varsayılan olarak işletim sistemi CPU'yu seçer.

```cpp
lat::BenchOptions options;
options.pin_cpu = 2;
lat::Bench bench(options);  // Sabitleme, ardından kalibrasyon ve saat maliyeti
if (bench.pinned_cpu() != 2) return 1;
bench.run("lookup", [&] { lookup(); });
```

CPU'yu `Bench` oluşturulmadan önce seç. Kurucuyu ve `run()` çağrısını aynı
iş parçacığında çalıştır. Sabitleme başarısız olursa Lumina uyarı verir ve
mevcut CPU ayarını korur. Örnekteki kontrol böyle bir ölçümü durdurur.

Kodu değiştirmeden de seçim yapabilirsin.

```sh
LAT_PIN_CPU=2 ./build/bench_demo
LAT_PIN_CPU=current ./build/profile_demo_instr
```

Windows PowerShell'de `$env:LAT_PIN_CPU = "2"` ayarıyla uygulamayı başlatabilir,
ardından `Remove-Item Env:LAT_PIN_CPU` ile ayarı kaldırabilirsin.

`LAT_PIN_CPU=2` ölçüm yapan tüm iş parçacıklarını aynı CPU'ya yönlendirir.
`current` her iş parçacığını ilk ölçümde çalıştığı CPU'ya sabitlemeyi dener.
İş parçacıklarına farklı CPU atamak için her çalışanın başında
`lat::pin_to_cpu(id)` çağır. [Platform davranışı ve sınırlar](docs/architecture.md#cpu-sabitleme).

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
Rapor program bitince stderr'e yazılır. Tablodaki süreler alt çağrıları içerir.
Flame Graph ise her çağrının [kendi süresini](docs/architecture.md#iç-içe-çağrılar) kullanır.
Standart kütüphaneyi gizlemek ve ölçüm maliyetini azaltmak için yukarıdaki çağrıya
`EXCLUDE_STDLIB ON` ekleyebilirsin. GCC dosya filtresi kullanır. Clang destekliyorsa
CMake standart C++ başlıklarını otomatik olarak sarar.
[Mod B filtreleri](docs/integration.md#mod-b-filtreleri) kurulu pakette ve alt projelerde kullanılabilir.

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

### Mod B adreslerini fonksiyon adına çevirme

`?? +0x...` veya `?? 0x...` görünen kayıtlar için profili üreten programın
`-g` ile derlenmiş, sembolleri korunmuş kopyasını kullan.

```sh
python3 tools/resolve_symbols.py profil.json -e ./build/profile_demo_instr -o resolved.json
python3 tools/plot_profile.py resolved.json -o report.html
```

Betik ELF için `llvm-addr2line` veya `addr2line`, macOS'ta Mach-O için `atos` kullanır.
[Yükleme adresi ve çapraz derleyici ayarları](docs/integration.md#çevrimdışı-sembol-çözümleme)
ile hedef cihazdan aldığın JSON'u geliştirme bilgisayarında işleyebilirsin.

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

## Zaman Serisi & 2D Gecikme Isı Haritası (Heatmap)

Tek bir histogram sıçramanın *ne zaman* olduğunu gizler. `lat::TimeSeries` zamanı
sabit bellekli dilimlere böler (sıcak yolda `new` yok):
```cpp
lat::TimeSeries<> ts("piyasa_akis", conv, 25.0 /*ms/dilim*/, 120 /*max dilim*/, ov);
ts.start();
for (...) {
    auto t0 = lat::Clock::start();
    work();
    auto t1 = lat::Clock::stop();
    ts.record(t1, t1 - t0);
}
lat::report_timeseries(ts);   // LAT_OUTPUT=ts.json varsa JSON yazar
```

![zaman serisi ve heatmap](docs/timeseries_heatmap.png)

## Grafik, Etkileşimli HTML Rapor ve Flame Graph

```sh
LAT_OUTPUT=co.json ./build/co_demo

# Tek-dosya etkileşimli HTML dashboard (matplotlib GEREKTİRMEZ, çevrimdışı açılır):
python3 tools/plot_profile.py co.json -o rapor.html
python3 tools/plot_profile.py v0.json v1.json -o kiyas.html   # otomatik Speedup sekmesi

# Zaman Serisi + 2D Heatmap:
LAT_OUTPUT=ts.json ./build/timeseries_demo
python3 tools/plot_profile.py ts.json -o ts.html                        # etkileşimli TimeSeries + Heatmap
python3 tools/plot_profile.py ts.json --kind timeseries -o ts.png       # PNG (matplotlib)
python3 tools/plot_profile.py ts.json --kind heatmap -o heat.png        # sadece 2D Heatmap

# Mod B Flame Graph (namespace filtreleri, kısa template adları, en sıcak çağrı yolu):
LAT_FLAMEGRAPH=stacks.folded ./build/profile_demo_instr
python3 tools/plot_profile.py stacks.folded -o flame.html               # etkileşimli HTML Flame Graph
python3 tools/plot_profile.py stacks.folded -o flame.svg                # saf vektör SVG Flame Graph

# PNG / SVG / PDF grafikleri (pip install matplotlib veya: uv run --with matplotlib ...):
python3 tools/plot_profile.py co.json -o co.png                         # yüzdelik eğrisi (varsayılan)
python3 tools/plot_profile.py co.json --kind hist -o hist.png           # PDF dağılım histogramı (bimodal tepeler)
python3 tools/plot_profile.py co.json --kind summary -o summary.png     # min/p50/p90/p99/p99.9 aralıkları
python3 tools/plot_profile.py co.json --kind breakdown -o break.png     # darboğaz Pareto + çağrı/p99 haritası
python3 tools/plot_profile.py v0.json v1.json --kind diff -o diff.png   # sürüm hızlanma / regresyon
python3 tools/plot_profile.py v0.json v1.json --kind all -o pano.png    # 4 panelli özet pano
```

## Derleme
```sh
cmake -S . -B build && cmake --build build -j
./build/clock_demo
./build/profile_demo_scope      # Mod A
./build/profile_demo_instr      # Mod B
cd build && ctest --output-on-failure
```

## Kurulum ve Başka Bir CMake Projesinde Kullanım

### 1) Kurulum (`cmake --install`)
```sh
cmake -S . -B build-install -DLAT_BUILD_EXAMPLES=OFF -DLAT_BUILD_TESTS=OFF
cmake --build build-install -j
cmake --install build-install --prefix ~/.local    # ya da sistem geneli: sudo cmake --install build-install
```
Kurulanlar: `include/lat/*.hpp`, `lib/liblat_instrument.a`, `lib/cmake/lat/latConfig.cmake` ve `share/lat/tools/*.py`.

### 2) Başka bir CMake projesinden `find_package` ile bağlama
```cmake
cmake_minimum_required(VERSION 3.16)
project(benim_projem CXX)

find_package(lat CONFIG REQUIRED)

add_executable(uygulamam main.cpp)
target_link_libraries(uygulamam PRIVATE lat::lat)       # C++17 ve Threads otomatik gelir

# İsteğe bağlı: Mod B (-finstrument-functions) için tek satır
lat_enable_instrumentation(uygulamam)
```
Özel prefix'e kurduysan yapılandırırken `CMAKE_PREFIX_PATH` ver:
```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=~/.local
```

### 3) Alternatif: `FetchContent` (kurulum yapmadan)
```cmake
include(FetchContent)
FetchContent_Declare(lat GIT_REPOSITORY https://github.com/mekahram/Lumina.git GIT_TAG main)
FetchContent_MakeAvailable(lat)
target_link_libraries(uygulamam PRIVATE lat::lat)
```

### 4) Salt Header-Only / VxWorks Kurulumu
`<dlfcn.h>` ve `<symLib.h>` bulunmayan ortamlarda `LAT_BUILD_INSTRUMENT` otomatik `OFF` olur;
isteğe bağlı olarak elle de kapatılabilir (yalnızca `lat::lat` kurulur):
```sh
cmake -S . -B build-vx -DLAT_BUILD_INSTRUMENT=OFF -DLAT_BUILD_EXAMPLES=OFF -DLAT_BUILD_TESTS=OFF
cmake --install build-vx --prefix /hedef/prefix
```
VxWorks 7 üzerinde `cpu.hpp` SMP çekirdek sabitleme (`taskCpuAffinitySet` / `vxCpuIndexGet`),
Mod B ise DKM için `<symLib.h>` (`symFind`) ve sembolsüz hedefler için ham adres yedeği içerir.

## Dokümantasyon
- [Mimari ve Tasarım İlkeleri](docs/architecture.md) — saat arka uçları, histogram matematiği, Mod A vs Mod B, platform matrisi
- [Görselleştirme ve Grafik Okuma Rehberi](docs/visualization.md) — HTML rapor, 6 PNG grafik türü, 2D Heatmap ve Mod B Flame Graph
- [Kurulum ve Entegrasyon Rehberi](docs/integration.md) — `cmake --install`, `find_package`, `FetchContent` ve VxWorks 7 notları
