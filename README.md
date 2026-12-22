# Lumina

[![ci](https://github.com/mekahram/Lumina/actions/workflows/ci.yml/badge.svg)](https://github.com/mekahram/Lumina/actions/workflows/ci.yml)

Lumina, C++17 uygulamalarında fonksiyon sürelerini, gecikme dağılımlarını ve iş parçacıkları arasındaki beklemeleri ölçer. CMake paketinin adı `lat`. HTML raporları İngilizcedir ve çevrimdışı açılır.

| Ne ölçmek istiyorsun? | CMake bağlantısı | Sonuç |
|---|---|---|
| Seçtiğim bloklar veya bir mikrobenchmark | `lat::lat` | Mod A, `LAT_SCOPE`, `lat::Bench`, histogram ve zaman serisi |
| Kod değiştirmeden fonksiyonların maliyeti | `lat_enable_instrumentation(app)` | Klasik Mod B, kapanışta tablo ve isteğe bağlı JSON, CSV, folded |
| Belirli bir zaman aralığındaki otomatik çağrılar | `lat_enable_instrumentation(app)` ve `lat::trace` | Oturumlu Mod B, zaman çizelgesi, çağrı ağacı, iş parçacığı ve CPU analizi |
| Derleyici kancaları olmadan aynı oturum araçları | `lat::trace` | Elle işaretlenen kapsamlar ve metrikler, [trace_demo](examples/trace_demo.cpp) |

## Mod B ile hızlı başlangıç

GCC veya Clang, CMake 3.16+ ve Python 3 ile depo kökünde çalıştır. Örnek Linux ve macOS üzerinde test edilir. Bu örneğin HTML, SVG ve Perfetto çıktıları için ek Python paketi gerekmez.

```sh
cmake -S . -B build/mode-b-demo -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLAT_BUILD_INSTRUMENT=ON -DLAT_BUILD_TRACE=ON
cmake --build build/mode-b-demo --target mode_b_demo -j
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo --runs 3
```

**`build/mode-b/index.html` dosyasını aç.** [Örnek uygulama](examples/mode_b) iki iş parçacığıyla aynı emir defterine 256 güncelleme uygular. `baseline` ve `candidate` aynı hesaplamayı yapar. İkinci koşuda `Primary` her 16. pakette kilit altındayken 2 ms bekler. Böylece tek bir beklemenin diğer iş parçacığının bütçesini nasıl etkilediğini izleyebilirsin.

1. **Inspect candidate** ile oturumu aç. **10 longest captured calls** bölümünde bir `feed::process_packet` çağrısını genişlet. `Update deadline → feed::publish → feed::flush_journal` yolundaki süreyi incele.
2. `Secondary` iş parçacığını seç. **Lock contention** bölümünde `Order book` kilidinin bekleme süresini, **Session totals** bölümünde 500 µs bütçesini aşan çağrıları karşılaştır. Zamanlayıcıya bağlı olarak ihlal sayıları değişebilir.
3. **Differential flame graph** üzerinde `Normalized share` ile süre payını, `Absolute time` ile toplam süreyi karşılaştır. Kırmızı artışı, mavi azalışı gösterir. Bir çerçeveye tıklayarak yakınlaş.
4. Ana sayfadaki tablo, üç tekrarın her birinde hesaplanan p99 değerlerinin ortalamasını gösterir. Grafikler son kayıt çiftini gösterir. 128 paketlik kısa bir koşu, çok yüksek yüzdelikler için sınırlı veri sağlar.

| `build/mode-b/` altındaki çıktı | İçerik |
|---|---|
| `index.html`, `baseline.html`, `candidate.html` | Karşılaştırma, zaman çizelgesi, en yavaş 10 kayıt, CPU değişimleri, jitter ve ölçüm kalitesi |
| `comparison.html`, `flame.html`, `flame.svg`, `reverse.html` | Fark grafiği, filtrelenebilir flame graph, vektör çizimi ve ters çağrı ağacı |
| `candidate.perfetto.json`, `baseline.perfetto.json` | Perfetto ile açılabilen Chrome trace olayları |
| `run-1/`, `run-2/`, `run-3/` | Her çalıştırmanın ham JSON, ikili `.lat` ve sembol çözümlemesinden geçen `.resolved.json` dosyaları |
| `regression.json` | Koşular arası standart sapma, yaklaşık %95 güven aralığı ve eşik sonucu |
| `live.lat` | Son tamamlanan aday kaydının panel için atomik olarak yenilenen kopyası |

[run.py](examples/mode_b/run.py) olmadan `./build/mode-b-demo/mode_b_demo` çalıştırırsan geçerli dizine birer `baseline.json`, `baseline.lat`, `candidate.json` ve `candidate.lat` yazılır. Dosyalar sonraki çalıştırmada yenilenir. Raporları ayrı tutmak için betiğe `--out başka-bir-dizin` ver.

## Fonksiyondan kaynak satırına git

Hızlı başlangıçtaki derlemeyle [Source Code Correlation](docs/source-correlation.md) görünümünü çalıştır.

```sh
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo \
  --source-root . --github mekahram/Lumina --out build/source-demo
```

`build/source-demo/index.html` içinde **Source correlation** bağlantısını aç. `feed::flush_journal` fonksiyonunu seçerek p99 değişimini ve kaynak satırını gör. **10 longest captured calls** bölümünde bir alt çağrıya tıklayarak ilgili dosyaya geçebilirsin. Süreler fonksiyona aittir. Satır ısı haritası için ayrıca `--pc-samples` ile gerçek adres örneklerini ver.

Kendi uygulamanda `python3 tools/plot_profile.py session.lat -e ./my_app --source-root . -o source.html` kullan. Klasik Mod B JSON dosyası da desteklenir. **Kaynak paylaşımı** için dikkatli ol. `--source-root` seçilen dizindeki C++ satırlarını HTML ve çözülmüş JSON içine kopyalar. `--github` isteğe bağlıdır.

## Kendi uygulamanda Mod B

### CMake bağlantısı

```cmake
find_package(lat CONFIG REQUIRED COMPONENTS instrument trace)

add_executable(my_app main.cpp pipeline.cpp)
lat_enable_instrumentation(my_app EXCLUDE_STDLIB ON)
target_link_libraries(my_app PRIVATE lat::trace)
```

Kaynak ağacını kullanıyorsan `find_package` yerine `add_subdirectory(third_party/Lumina)` kullan. Derleyici kancaları yalnızca `lat_enable_instrumentation` uygulanan hedefte derlenen kodu izler. Önceden derlenmiş bir bağımlılığın içini izlemek için bağımlılığın kendi hedefine de kancaları ekle.

[Örneğin CMake dosyası](examples/mode_b/CMakeLists.txt) iş yükünü ayrı bir statik kütüphanede tutar. `mode_b_pipeline` hedefi kancalarla derlenir ve `lat::trace` bağlantısını `PUBLIC` olarak uygulamaya iletir. [main.cpp](examples/mode_b/main.cpp) iş parçacıklarını ve kaydı yönetir. [pipeline.cpp](examples/mode_b/pipeline.cpp) otomatik ölçülen fonksiyonları içerir.

### Kaydı yönetme

```cpp
#include <lat/lat.hpp>
using namespace std::chrono_literals;

void process_packet();  // Enstrümante edilen hedefte tanımlı.

int main() {
    lat::Config config;
    config.memory_limit = 16 * 1024 * 1024;
    if (!lat::initialize(config) || !lat::set_thread_name("MarketData")) return 1;
    if (!lat::profiler::start()) return 1;

    process_packet();        // Isınma
    lat::profiler::reset();  // Isınma ölçümlerini temizle

    for (int i = 0; i < 1000; ++i) {
        LAT_SCOPE_BUDGET("Packet deadline", 500us);
        process_packet();
    }

    lat::profiler::stop();
    return !lat::profiler::save("session.lat");
}
```

```sh
python3 tools/plot_profile.py session.lat -o session.html
python3 tools/plot_profile.py session.lat --kind perfetto -o perfetto.json
python3 tools/plot_profile.py session.lat --kind folded --thread MarketData -o market.folded
python3 tools/plot_profile.py market.folded -o market.html
```

**Otomatik ölçüm** derleyicinin kanca eklediği fonksiyonları, çağrı sırasını, giriş ve çıkış CPU'sunu, süreleri ve histogramları kapsar. Her fonksiyona `LAT_SCOPE` eklemek gerekmez. İç içe çağrılarda üst çağrının kapsayıcı süresi alt çağrıları içerir. Örneğin 100 µs süren bir fonksiyon 60 µs süren tek alt fonksiyon çağırıyorsa kendi süresi 40 µs olur. Flame graph bu süreleri birer kez toplar. [Hesaplama ayrıntıları](docs/architecture.md#iç-içe-çağrılar).

**Uygulamanın sağladığı bilgiler** aşağıdaki API'lerle eklenir.

| Bilgi | Kullanım |
|---|---|
| İş parçacığı adı ve CPU seçimi | Her çalışanda `lat::set_thread_name("Primary")`, isteğe bağlı `LAT_PIN_CPU` veya `lat::pin_to_cpu(id)` |
| İş kuralına ait süre sınırı | `LAT_SCOPE_BUDGET("Update deadline", 500us)` ayrı bir kapsam açar. `LAT_DISABLE` bu makroyu da kapatır. |
| Periyodik işin zamanlama sapması | `lat::PeriodicMonitor period("Packet interval", 1ms)` oluştur ve her turda `period.tick()` çağır. İlk tik başlangıçtır. |
| Kilit beklemesi ve bellek hareketi | `lat::ProfiledMutex` kullanan kilitler ve `lat::TrackedAllocator<T>` kullanan kapsayıcılar izlenir. |
| Önbellek satırları | `lat::CachePadded<T>` ve `lat::shares_cache_line` ile çalışanların yazdığı alanları ayır ve kontrol et. |
| Donanım sayaçları | `lat::HardwareCounter` ile aynı iş parçacığında `start()` ve `stop()` çağır. Geçerli sonucu `value.record("Cycles")` ile açık oturuma ekle. |

### Oturum kuralları ve gerçek zamanlı kullanım

- `pause()` ile kaydı duraklat, `resume()` ile sürdür. Sınırı geçen açık çağrılar tamamlanmış ölçümlere girmez. `stop()` oturumu kapatır. Yeni `start()` eski veriyi temizlediği için önce `save()` çağır.
- Kontrolü tek bir iş parçacığından yürüt. `initialize()`, `start()`, `reset()` ve `save()` sırasında diğer çalışanların kayıt alanlarına erişmediğinden emin ol. Örnekte her oturum için yeni çalışanlar açıldığı için önceki oturum kapatıldıktan sonra yeniden `initialize()` çağrılır.
- `-DLAT_REALTIME_SAFE=ON` seçildiğinde kayıt dizileri önceden ayrılır, klasik Mod B kapanış raporu kapanır ve çalışanların önceden kaydedilmesi gerekir. Örnek uygulama kilit, bekleme ve bellek tahsisini bilerek gösterir. Gerçek zaman garantisi uygulamanın ve hedef donanımın ayrıca doğrulanmasını gerektirir.
- Olay tamponu dolduğunda mevcut histogramlar güncellenebilir. **10 longest captured calls** yalnızca saklanan olayları sıralar. `dropped`, `overflow`, `incomplete` ve `rejected` alanlarını kontrol et. [Bellek sınırları ve oturum biçimi](docs/sessions.md).

### Filtreler ve semboller

```cmake
# Yukarıdaki lat_enable_instrumentation çağrısının filtreli hali
lat_enable_instrumentation(my_app
  EXCLUDE_STDLIB ON
  INCLUDE_NAMESPACES feed
  EXCLUDE_NAMESPACES feed::detail
)
```

Ad alanlarını kendi koduna göre değiştir. GCC desteklediğinde `EXCLUDE_FILES` ile kaynak yolu parçalarını derleme sırasında dışlayabilir. Clang için standart başlık sarmalayıcıları ve rapor filtreleri kullanılır. Ad alanı filtreleri dışa aktarma sırasında çalışır. Özellikle ham adresleri sonradan çözeceksen `INCLUDE_NAMESPACES` kullanma, adı bilinmeyen fonksiyonlar kayıttan çıkarılabilir. [Filtrelerin ayrıntıları](docs/integration.md#mod-b-filtreleri).

```sh
python3 tools/plot_profile.py session.lat --kind json -o session.json
python3 tools/resolve_symbols.py session.json -e ./my_app -o resolved.json
python3 tools/plot_profile.py resolved.json -o resolved.html
```

`?? +0x...` ve `?? 0x...` etiketleri için ölçümü üreten `-g` veya `RelWithDebInfo` derlemesinin sembolleri korunmuş kopyasını kullan. Betik ELF için `llvm-addr2line` veya `addr2line`, macOS'ta Mach-O için `atos` kullanır. [Çapraz derleme ve yükleme adresi](docs/integration.md#çevrimdışı-sembol-çözümleme).

## Canlı panel, örnekleme ve CI

```sh
python3 tools/serve_profile.py build/mode-b/live.lat
```

[Paneli aç](http://127.0.0.1:8765/) ve ayrı bir terminalde `run.py` komutunu yeniden çalıştır. Sunucu tamamlanan kayıtları üç saniyede bir kontrol eder. Uzak makineye bağlanmak için `ssh -N -L 8765:127.0.0.1:8765 user@host` kullan.

- **Linux** üzerinde `--perf --hz 997` ile ayrı bir örnekleme koşusu ekleyebilirsin. `perf` kurulu olmalı ve sistem bu ölçüme izin vermeli. Örnek, `Primary` üzerinde çevrim, komut, önbellek kaçırma ve yanlış dal tahmini sayaçlarını dener. Erişilemeyen sayaçlar `unavailable` görünür.
- **macOS** üzerinde Clang ile Mod B kullanılabilir. Örnekte yerleşik donanım sayaçları ve CPU kimliği mevcut değildir.
- **Windows MSVC** üzerinde `-DLAT_BUILD_INSTRUMENT=OFF -DLAT_BUILD_TRACE=ON` ile `trace_demo` kullan. MSVC bu Mod B kancalarını desteklemez. İş parçacığı çevrim sayacı ve WPR ile örnekleme kullanılabilir.
- **VxWorks** üzerinde derleyici ve BSP desteğine göre kancaları, kartın sayaç okuyucusunu ve `lat::SampleBuffer` ile adres kaydını bağla. Örnekleyiciyi ve kesme kaynağını hedefe göre yapılandır. [WPR, Linux perf ve kart örnekleri](docs/sessions.md#örnekleme).

```sh
# İsteğe bağlı Linux örneklemesi
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo --perf --hz 997

# Kayıtlı yığınları rapora eklemek için örnekleme frekansını kaynağa göre ayarla
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo --samples stacks.csv --hz 1000

# CI denemesi. Yapay gecikme nedeniyle çıkış kodu 1 beklenir.
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo --gate
```

CSV'de `Stack` sütunu kökten yaprağa noktalı virgülle ayrılmış adları içerir. `Count` ve `CPU` isteğe bağlıdır. Adresler için `--sample-binary app.elf` ekle. Örneklenen süreler tahminidir. `--gate` ile fonksiyonlar, kapsamlar, kilitler ve periyot sapmaları için ortalama p99 referansın %105'i artı 1 µs sınırını aşarsa işlem başarısız olur. Kendi verilerin için [check_regression.py](tools/check_regression.py) kullan.

## Klasik Mod A ve Mod B

`lat::lat` ile `LAT_FUNCTION()` veya `LAT_SCOPE("risk")` eklediğin yerleri ölçebilir, `lat::profile_report()` ve `lat::profile_save("profile.json")` ile sonuç alabilirsin. Klasik Mod B için hedefe `lat_enable_instrumentation(my_app EXCLUDE_STDLIB ON)` ekle. `initialize()` veya `profiler::start()` çağırmadan uygulamanı çalıştır. Kapanışta tablo standart hata akışına yazılır.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
LAT_OUTPUT=scope.json,scope.csv ./build/profile_demo_scope
LAT_OUTPUT=profile.json LAT_FLAMEGRAPH=stacks.folded ./build/profile_demo_instr
python3 tools/plot_profile.py profile.json -o profile.html
python3 tools/plot_profile.py stacks.folded -o flame.html
```

Klasik JSON özet ve histogram kovalarını, CSV ölçüm başına bir satır içerir. Klasik rapor saat okuma maliyetini düzeltir. Oturum ölçümleri bu maliyeti içerir. **Oturum moduna geçtiğinde `LAT_OUTPUT` ve `LAT_FLAMEGRAPH` yerine `lat::profiler::save()` ve `plot_profile.py` kullan.**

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

## Mikrobenchmark ve zaman serisi

| Araç | Örnek | Kullanım |
|---|---|---|
| Saat kalibrasyonu ve okuma maliyeti | [clock_demo](examples/clock_demo.cpp), [overhead_demo](examples/overhead_demo.cpp) | `lat::calibrate()` ve `lat::measure_overhead()` ile saat çözünürlüğünü ve ölçüm maliyetini incele. |
| Histogram | [histogram_demo](examples/histogram_demo.cpp) | `lat::Histogram<>` ile sabit bellekte dağılım ve yüzdelikler hesapla. |
| Benchmark | [bench_demo](examples/bench_demo.cpp) | `lat::Bench` ile ısınma, iterasyon, CPU sabitleme ve çekirdek değiştiren örnekleri yönet. |
| Toplu ölçüm | [batch_demo](examples/batch_demo.cpp) | `batch = 1` tek çağrı, `0` otomatik, daha büyük değerler sabit grup boyutudur. Gruplama kısa işleri ölçmeyi kolaylaştırır, kuyruk gecikmelerini ortalamaya katabilir. |
| Sabit hızda trafik | [co_demo](examples/co_demo.cpp) | `lat::run_at_rate` ile hizmet süresini planlanan başlangıçtan itibaren yanıt süresiyle karşılaştır. `record_corrected` ile bilinen aralığa göre histogramı düzeltebilirsin. |
| Zaman serisi | [timeseries_demo](examples/timeseries_demo.cpp) | `lat::TimeSeries<>` ve `lat::report_timeseries` ile gecikmedeki sıçramaları zaman dilimlerine ayır. |

<details>
<summary>Coordinated omission ve ısı haritası örnekleri</summary>

![Planlanan ve gerçek başlangıca göre gecikme](docs/coordinated_omission.png)

![Zaman serisi ve gecikme ısı haritası](docs/timeseries_heatmap.png)

</details>

```sh
LAT_OUTPUT=co.json ./build/co_demo
LAT_OUTPUT=ts.json ./build/timeseries_demo
python3 tools/plot_profile.py co.json -o summary.html
python3 tools/plot_profile.py ts.json -o timeseries.html

# Matplotlib gerektiren statik grafikler
python3 tools/plot_profile.py co.json --kind all -o summary.png
python3 tools/plot_profile.py ts.json --kind heatmap -o heatmap.png
python3 tools/plot_profile.py v0.json v1.json --kind diff -o difference.svg
```

`plot_profile.py --help` tüm çıktı türlerini listeler. [Görselleştirme rehberi](docs/visualization.md) klasik histogram, yüzdelik, darboğaz ve karşılaştırma grafiklerini açıklar.

## Kurulum ve doğrulama

```sh
cmake -S . -B build/package-source -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLAT_BUILD_INSTRUMENT=ON -DLAT_BUILD_TRACE=ON \
  -DLAT_BUILD_EXAMPLES=OFF -DLAT_BUILD_TESTS=OFF
cmake --build build/package-source -j
cmake --install build/package-source --prefix "$PWD/build/lat-package"

# Örneği bağımsız bir tüketici olarak derle
cmake -S examples/mode_b -B build/installed-demo -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_PREFIX_PATH="$PWD/build/lat-package"
cmake --build build/installed-demo -j
python3 examples/mode_b/run.py --app build/installed-demo/mode_b_demo --out build/installed-reports
```

Kurulum `include/lat` başlıklarını, seçilen statik kütüphaneleri, CMake paketini ve `share/lat/tools` altındaki Python araçları ile HTML şablonunu içerir. Yalnızca başlıkları kullanmak için `LAT_BUILD_INSTRUMENT` ve `LAT_BUILD_TRACE` seçeneklerini kapat. `LAT_REALTIME_SAFE=ON` oturum hedefini etkinleştirir.

```sh
# Hızlı başlangıçta oluşturulan dizinde tüm testler
cmake --build build/mode-b-demo -j
(cd build/mode-b-demo && ctest --output-on-failure)

# Yeni örneği depo kökündeki .clang-format ayarlarıyla doğrula
clang-format --dry-run --Werror examples/mode_b/*.cpp examples/mode_b/*.hpp
```

macOS üzerinde `clang-format` komutu PATH içinde bulunmuyorsa `xcrun clang-format` kullan. Dosyaları biçimlendirmek için `--dry-run --Werror` yerine `-i` ver. Yapılandırma C++17, dört boşluk ve 100 sütun kullanır.

## Ayrıntılı kılavuzlar

- [Oturumlar ve analiz](docs/sessions.md) gerçek zamanlı kayıt sınırlarını, veri biçimini, istatistikleri ve platform sayaçlarını açıklar.
- [Kurulum ve entegrasyon](docs/integration.md) `find_package`, `FetchContent`, `add_subdirectory`, Mod B filtreleri ve VxWorks ayarlarını içerir.
- [Mimari](docs/architecture.md) saatleri, histogramları ve iç içe çağrıların ölçümünü açıklar.
- [Görselleştirme](docs/visualization.md) klasik raporları ve grafik seçeneklerini gösterir.
