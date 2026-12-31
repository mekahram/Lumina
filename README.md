# Lumina

[![ci](https://github.com/mekahram/Lumina/actions/workflows/ci.yml/badge.svg)](https://github.com/mekahram/Lumina/actions/workflows/ci.yml)

Lumina, C++17 uygulamalarında fonksiyonların ne kadar sürdüğünü, gecikmenin ne zaman yükseldiğini ve hangi iş parçacığının kilit beklediğini gösterir. CMake paketinin adı `lat`. İngilizce HTML raporlarını çevrimdışı açabilirsin.

[Hızlı başlangıç](#mod-b-ile-hızlı-başlangıç) · [Zaman noktaları](#zaman-noktaları-ve-iterasyonlar) · [TimePoint Correlation](#timepoint-correlation) · [Flame graph](#flame-graph) · [Kaynak kod](#fonksiyondan-kaynak-satırına-git) · [CMake](#cmake-bağlantısı) · [Mikrobenchmark](#mikrobenchmark-ve-zaman-serisi) · [Kurulum](#kurulum-ve-doğrulama)

![Primary üzerinde sekiz uzun günlük yazma çağrısı, Secondary üzerinde aynı anlarda sekiz kilit beklemesi](docs/images/lock-timeline.svg)

**Tek bir bekleme iki iş parçacığını nasıl etkiler?** [Mod B örneğinde](examples/mode_b/pipeline.cpp) `Primary` kilidi tutarken günlük yazımını taklit etmek için bekler. Mavi aralıklar 500 µs’yi aşan `flush_journal` çağrılarını, kırmızılar `Secondary` üzerindeki kilit beklemelerini gösterir. Bu koşuda 256 güncellemenin 16’sı 500 µs bütçesini aştı.

Zaman çizelgesi, çağrı ağacı, kaynak kod ve p99 karşılaştırması örnek kayıtlardan README için çizildi. [Görsellerin veri kaynaklarını incele](docs/visualization.md#mod-b-görsellerinin-veri-kaynakları). Süreler donanıma ve zamanlayıcıya göre değişir.

## Ölçüm yöntemini seç

| Ne ölçmek istiyorsun? | CMake bağlantısı | Sonuç |
|---|---|---|
| Ölçümden sonra seçeceğim iki aşama arasındaki gecikme | `lat::lat` | [`Timeline`](#timepoint-correlation), etkileşimli matris ve ham sayaçlar |
| Sakladığım zaman noktaları arasındaki süreler ve ardışık iterasyonlar | `lat::lat` | `lat::now()`, `Measurements` ve [timepoint_demo](examples/timepoint_demo.cpp) |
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

**`build/mode-b/index.html` dosyasını aç.** [Örnek uygulama](examples/mode_b) her tekrarda iki kayıt alır. `baseline` ve `candidate` iki iş parçacığıyla aynı emir defterine 256 güncelleme uygular. `candidate` kaydında `Primary` her 16. pakette kilidi tutarken 2 ms bekleme ister. Gerçekte geçen süre daha uzun olabilir.

### İç içe çağrıların maliyeti

**Inspect candidate** ile oturumu aç. **10 longest captured calls** bölümünde `Primary` üzerindeki bir `feed::process_packet` çağrısını genişlet.

![İlk paketin çağrı ağacında process_packet 3,042 ms sürüyor. Alt çağrılar çıkarıldığında kendi süresi 125 ns](docs/images/call-tree.svg)

**Inclusive** alt çağrıları içerir. **Self** görünür alt çağrıların sürelerini çıkarır. Bu pakette `process_packet` toplam 3,042 ms sürdü. Bunun 3,029 ms’si `flush_journal` içinde geçti. İki süreyi toplarsan aynı beklemeyi iki kez sayarsın.

`Secondary` iş parçacığını seç. **Lock contention** tablosunda `Order book` beklemesine, **Session totals** içinde `Update deadline` ihlallerine bak. Yukarıdaki zaman çizelgesinde gördüğün ikinci gecikmeyi burada bulabilirsin.

### Flame graph

`flame.html` içinde **Hide Standard Library** ve **Collapse Templates** filtrelerini aç. Bir kutuya tıklayarak o çağrı yoluna yakınlaş. **Clear filters** ile filtreleri temizle. [Tüm filtreleri incele](docs/visualization.md).

![Çağrı ağacının sol dalında flush_journal, sağ dalında Order book beklemesi baskın](docs/images/packet-flame.svg)

Grafiği aşağıdan yukarı oku. Kutunun genişliği o çağrı yolunda biriken süreyi gösterir. İki iş parçacığı aynı anda çalışabildiği için üstteki toplam, uygulamanın baştan sona geçen süresinden farklı olabilir.

**Hangi fonksiyon kilidi bekledi?** `reverse.html` içinde `Order book` ile başla ve yukarı doğru `feed::publish` ile `feed::process_packet` çağrılarına git.

![Ters flame graph üzerinde Order book beklemesinden publish ve process_packet çağrılarına giden yol](docs/images/packet-reverse.svg)

### İki sürümü karşılaştır

`index.html` tablosu üç koşunun her birinde hesaplanan p99 değerlerinin ortalamasını gösterir. Bu örnekte `Primary` üzerindeki `decode` benzer kalırken `Secondary` üzerindeki kilit beklemesi 143 ns’den 3,033 ms’ye çıktı.

![Üç tekrarın ortalama p99 değerleri. Mavi noktalar referansı, kırmızı noktalar aday sürümü gösteriyor](docs/images/regression.svg)

**Differential flame graph** bağlantısında son kayıt çiftini aç. `Normalized share` ile süre payını, `Absolute time` ile toplam süreyi karşılaştır. Kırmızı artışı, mavi azalışı gösterir. İş parçacığı başına 128 paketlik bu kısa koşuda birkaç örnek p99’u belirgin biçimde etkileyebilir.

<details>
<summary>Üretilen dosyalar ve kayıt dizinleri</summary>

| `build/mode-b/` altındaki çıktı | İçerik |
|---|---|
| `index.html`, `baseline.html`, `candidate.html` | Karşılaştırma, zaman çizelgesi, en yavaş 10 kayıt, CPU değişimleri, jitter ve ölçüm kalitesi |
| `comparison.html`, `flame.html`, `flame.svg`, `reverse.html` | Fark grafiği, filtrelenebilir flame graph, vektör çizimi ve ters çağrı ağacı |
| `candidate.perfetto.json`, `baseline.perfetto.json` | Perfetto ile açılabilen Chrome trace olayları |
| `run-1/`, `run-2/`, `run-3/` | Her çalıştırmanın ham JSON, ikili `.lat` ve sembol çözümlemesinden geçen `.resolved.json` dosyaları |
| `regression.json` | Koşular arası standart sapma, yaklaşık %95 güven aralığı ve eşik sonucu |
| `live.lat` | Son tamamlanan aday kaydının panel için atomik olarak yenilenen kopyası |

[run.py](examples/mode_b/run.py) olmadan `./build/mode-b-demo/mode_b_demo` çalıştırırsan geçerli dizine birer `baseline.json`, `baseline.lat`, `candidate.json` ve `candidate.lat` yazılır. Dosyalar sonraki çalıştırmada yenilenir. Raporları ayrı tutmak için betiğe `--out başka-bir-dizin` ver.

</details>

## Fonksiyondan kaynak satırına git

Hızlı başlangıçtaki derlemeyle [Source Code Correlation](docs/source-correlation.md) görünümünü çalıştır.

```sh
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo \
  --source-root . --github mekahram/Lumina --out build/source-demo
```

`build/source-demo/index.html` içinde **Source correlation** bağlantısını aç. `Primary` üzerinde `feed::flush_journal` fonksiyonunu seç. **10 longest captured calls** bölümünde kaynak eşleşmesi bulunan bir alt çağrıya tıklayarak da ilgili dosyaya geçebilirsin.

![pipeline.cpp içinde publish kilidi tutarken flush_journal çağrılıyor. Bu fonksiyonun son aday kaydındaki p99 değeri 3,029 ms](docs/images/source.svg)

[`pipeline.cpp`](examples/mode_b/pipeline.cpp#L22-L31) içinde 28. satırda kilit alınır. 30. satırda çağrılan `flush_journal`, 24. satırdaki beklemeyi kilit hâlâ tutulurken yapar. **Concurrent calls during lock contention** ile örtüşen çağrıları bulabilirsin. Kilidi hangi çağrının tuttuğunu koddan doğrula.

Buradaki p99 son kayıt çiftinde **fonksiyonun tamamını** kapsar. Satır bazında ısı haritası için [`--pc-samples` ile adres örnekleri](docs/source-correlation.md#adres-örnekleriyle-satır-ısı-haritası) ver.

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

Aynı süreçte ayrı kayıt dosyaları ve bağımsız başlatma, durdurma ve sıfırlama işlemleri için [`lat::Session` örneğini](docs/sessions.md#bağımsız-oturumlar) incele. [Bellek tahmini ve kayıtlı etiketler](docs/sessions.md#bellek-tahmini-ve-kayıtlı-etiketler) bölümünde kayıt öncesi RAM hesabını ve geçici adları nasıl saklayacağını bulabilirsin.

```sh
python3 tools/plot_profile.py session.lat -o session.html
python3 tools/plot_profile.py session.lat --kind perfetto -o perfetto.json
python3 tools/plot_profile.py session.lat --kind folded --thread MarketData -o market.folded
python3 tools/plot_profile.py market.folded -o market.html
```

**Otomatik ölçüm** derleyicinin kanca eklediği fonksiyonları, çağrı sırasını, giriş ve çıkış CPU'sunu, süreleri ve histogramları kapsar. Her fonksiyona `LAT_SCOPE` eklemek gerekmez.

### İç içe ölçümlerde kayıt maliyeti

`A` fonksiyonu `B` fonksiyonunu 10 kez çağırdığında Lumina her çağrının kayıt maliyetini ayrı hesaplar. Örneğin A'nın ham süresi 1.910 ns, her B'nin kayıt işlemleriyle birlikte süresi 140 ns ve düzeltilmiş süresi 100 ns olsun. A'nın kendi saat okuma maliyeti 10 ns ise sonuç şöyle olur.

| A için metrik | Hesap | Sonuç |
|---|---|---:|
| Kendi süresi (Self) | 1.910 − 10 × 140 − 10 | 500 ns |
| Düzeltilmiş kapsayıcı süre (Corrected) | 500 + 10 × 100 | 1.500 ns |
| Tahmini ölçüm maliyeti | 1.910 − 1.500 | 410 ns |

B de C'yi çağırırsa C'nin düzeltmesi B üzerinden A'ya taşınır. A'nın doğrudan çağrı sayısı 10, her B bir C çağırmışsa tüm alt çağrı sayısı 20 olur. Her örnekteki değişken maliyet histogramdan önce düşülür. Böylece p50, p99 ve p99.9 o örneklerin dağılımını yansıtır.

Klasik Mod A, Mod B ve oturum raporlarında **Timing** menüsünden **Corrected** ve **Raw** arasında geçiş yapabilirsin. Varsayılan görünüm düzeltilmiş süreleri kullanır. Zaman çizelgesi ve Perfetto ham zamanları korur. Süre bütçeleri düzeltilmiş süreyi kullanır. Eski sürümlerle karşılaştırma yaparken aynı ölçüm yöntemini kullandığından emin ol.

Bu düzeltme bir tahmindir. Ek saat okumaları ve ikinci histogram kayıt maliyetini ve bellek kullanımını artırır. Özellikle çok kısa fonksiyonları hedef donanımda doğrula. [Hesaplama ve çıktı alanları](docs/architecture.md#iç-içe-çağrılar).

**Uygulamanın sağladığı bilgiler** aşağıdaki API'lerle eklenir.

| Bilgi | Kullanım |
|---|---|
| İş parçacığı adı ve CPU seçimi | Her çalışanda `lat::set_thread_name("Primary")`, isteğe bağlı `LAT_PIN_CPU` veya `lat::pin_to_cpu(id)` |
| İş kuralına ait süre sınırı | `LAT_SCOPE_BUDGET("Update deadline", 500us)` ayrı bir kapsam açar. `LAT_DISABLE` bu makroyu da kapatır. |
| Periyodik işin zamanlama sapması | `lat::PeriodicMonitor period("Packet interval", 1ms)` oluştur ve her turda `period.tick()` çağır. İlk tik başlangıçtır. |
| Kilit beklemesi ve bellek hareketi | `lat::ProfiledMutex` kullanan kilitler ve `lat::TrackedAllocator<T>` kullanan kapsayıcılar izlenir. |
| Önbellek satırları | `lat::CachePadded<T>` ve `lat::shares_cache_line` ile çalışanların yazdığı alanları ayır ve kontrol et. |
| Donanım sayaçları | `lat::HardwareCounter` ile aynı iş parçacığında `start()` ve `stop()` çağır. Geçerli sonucu `value.record("Cycles")` ile açık oturuma ekle. [`lat::CounterScope`](docs/sessions.md#kapsam-süresi-ve-donanım-sayaçları) ile kapsam süresini, çevrimleri, komutları, IPC ve önbellek kaçırmalarını birlikte incele. |

### Oturum kuralları ve gerçek zamanlı kullanım

- `pause()` ile kaydı duraklat, `resume()` ile sürdür. Sınırı geçen açık çağrılar tamamlanmış ölçümlere girmez. `stop()` oturumu kapatır. Yeni `start()` eski veriyi temizlediği için önce `save()` çağır.
- Kontrolü tek bir iş parçacığından yürüt. `initialize()`, `start()`, `reset()` ve `save()` sırasında diğer çalışanların kayıt alanlarına erişmediğinden emin ol. Örnekte her oturum için yeni çalışanlar açıldığı için önceki oturum kapatıldıktan sonra yeniden `initialize()` çağrılır.
- `-DLAT_REALTIME_SAFE=ON` seçildiğinde kayıt dizileri önceden ayrılır, klasik Mod B kapanış raporu kapanır ve çalışanların önceden kaydedilmesi gerekir. Örnek uygulama kilit, bekleme ve bellek tahsisini bilerek gösterir. Gerçek zaman garantisi uygulamanın ve hedef donanımın ayrıca doğrulanmasını gerektirir.
- Olay tamponu dolduğunda mevcut histogramlar güncellenebilir. **10 longest captured calls** yalnızca saklanan olayları sıralar. `dropped`, `overflow`, `incomplete` ve `rejected` alanlarını kontrol et. [Recording capacity](docs/sessions.md#kayıp-nedenleri-ve-kapasite) tablosundan kaybın nedenini ve önerilen belleği kontrol et.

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

# Kaynak kodlu örnek için bunun yerine
python3 tools/serve_profile.py build/source-demo/live.source.json
```

[Paneli aç](http://127.0.0.1:8765/) ve ayrı bir terminalde aynı çıktı dizinine yazan `run.py` komutunu yeniden çalıştır. Sunucu tamamlanan kayıtları üç saniyede bir kontrol eder. Uzak makineye bağlanmak için `ssh -N -L 8765:127.0.0.1:8765 user@host` kullan.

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

### Fonksiyonların gecikme dağılımı

![Mod A örneğindeki dört fonksiyonun yüzdelikleri, süre payları ve çağrı sayıları](docs/dashboard_overview.png)

[`profile_demo_scope`](examples/profile_demo.cpp) iki iş parçacığında toplam iki milyon mesaj işler. `on_message` üst çağrıdır. Alt fonksiyonların süreleri de bu ölçüme dahildir. Panodaki süre paylarını okurken bu örtüşmeyi hesaba kat.

![İki milyon on_message çağrısının histogramında p50 yaklaşık 208 ns, p99 yaklaşık 333 ns](docs/images/message-histogram.png)

Histogramda `--only` ile tek bir fonksiyona odaklanabilirsin. **Above range** yatay eksenin dışında kalan örnek sayısını gösterir.

```sh
# Statik grafikler için Matplotlib gerekir
python3 tools/plot_profile.py scope.json --kind all -o overview.png
python3 tools/plot_profile.py scope.json --kind hist --only on_message -o messages.png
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

### Program boyunca CPU rezervasyonu

Ölçümü yapan iş parçacığı `main` ise kalibrasyondan ve çalışanları başlatmadan önce bir kez çağır.

```cpp
#include <lat/lat.hpp>

int main() {
    if (!lat::reserve_and_pin_cpu(3)) return 1;
    // Ölçümler burada çalışır.
    return 0;  // Normal süreç kapanışında rezervasyon bırakılır.
}
```

Ölçümü ayrı bir çalışan yapıyorsa `main` içinde yalnızca `lat::reserve_cpu(3)` çağır. Çalışanın başında `lat::pin_to_cpu(3)` kullan. Her iki çağrının sonucunu kontrol et. Rezervasyon başarısız olursa Lumina sessizce yalnızca sabitlemeye geçmez.

| API | Davranış |
|---|---|
| `lat::reserve_and_pin_cpu(id)` | CPU’yu ayırır ve çağıran iş parçacığını sabitler. Sabitleme başarısızsa rezervasyonu geri almayı dener. |
| `lat::reserve_cpu(id)` / `lat::unreserve_cpu(id)` | Normal çıkışa kadar ayırır veya daha erken bırakır. Sabitleme ayarını değiştirmez. |
| `lat::ScopedCpuReservation guard(id)` | `guard.valid()` ile kontrol et. Kapsam bitince veya `guard.release()` ile rezervasyonu bırakır. Sabitleme ayrıca yapılır. |
| `lat::supports_cpu_reservation()` | Rezervasyon mekanizmasının kullanılabilirliğini kontrol eder. Son kararı ayırma çağrısı verir. |
| `lat::reserved_cpus()`, `lat::available_cpus()`, `lat::is_cpu_reserved(id)` | Platformun bildirdiği ayrılmış ve kullanılabilir mantıksal CPU’ları sorgular. Bilgi alınamayan platformlarda listeler boş olabilir. |

**VxWorks SMP çekirdek modüllerinde** görev girişinde kapsamlı rezervasyon kullan. **Linux** için uygulamaya özel tek CPU’lu bir cgroup v2 ve `LAT_CPUSET_DIR` gerekir. Windows ve macOS üzerinde ayırma isteği `false` döndürür. [Platform kurulumu, yetkiler ve kapanış davranışı](docs/integration.md#cpu-rezervasyonu).

Örnek uygulamada rezervasyonu isteğe bağlı olarak `./build/timing/timepoint_demo --reserve-cpu 3` ile etkinleştirebilirsin. İstek başarısız olursa uygulama ölçüme başlamadan hata koduyla çıkar.

### Hata nedenini öğrenme

`lat::last_error()` çağıran iş parçacığındaki son CPU rezervasyonu isteğinin veya `initialize()`, `set_thread_name()`, `profiler::start()`, `profiler::save()` çağrısının sonucunu verir. Başarılı bir işlem değeri `ErrorCode::Success` yapar. Hata kodunu başka bir işlemden önce oku.

```cpp
if (!lat::initialize(config)) {
    if (lat::last_error() == lat::ErrorCode::MemoryLimitExceeded)
        std::fprintf(stderr, "Recording buffers exceed the memory limit.\n");
    return 1;
}
```

`ScopedCpuReservation::release()` başarısız olursa nesne yaşadığı sürece sahipliği korur. Nesne yok edilirken bırakma yine başarısız olursa aynı CPU için `lat::unreserve_cpu(id)` ile yeniden dene. [Hata kodları](include/lat/error.hpp) iş parçacığına özeldir. Ölçüm kayıplarını oturum sayaçlarından takip et.

### İş parçacığı belleği ve eksik çağrılar

- **Klasik Mod A** biten çalışanların histogramlarını tek bir toplamda birleştirir. `lat::profile_storage()` aktif çalışanları ve ortak toplamı sayar.
- **Klasik Mod B** biten çalışanların alanlarını ve birikmiş ölçümlerini yeniden kullanır. `lat::instrument_storage()` için `<lat/instrument.hpp>` ekle. `-DLAT_INSTRUMENT_MAX_THREADS=8` seçeneği ana iş parçacığı dahil sekiz eşzamanlı kayıt alanına izin verir. Varsayılan `0` sınırı kaldırır. Yer bulamayan çalışan klasik kayda o iş parçacığının ömrü boyunca alınmaz.
- Çalışanları birleştirdikten sonra `active_threads`, `retained_slots`, `storage_bytes` ve `rejected_threads` alanlarını oku. Bayt hesabı tablo, histogram ve çağrı yollarını kapsar. **Sınırlı oturumlarda** `Config::memory_limit`, `Config::max_threads` ve `profiler::storage_bytes()` kullan.
- **Mod B ve C++ istisnaları** için bazı derleyiciler çıkış kancasını atlayabilir. Kaydedici eşleşen üst çağrı döndüğünde yığını toparlar. Clang ile x86-64 ve ARM64 üzerinde `-finstrument-functions-after-inlining` kullanıldığında, aynı döngü içinde yakalanan istisnalardan sonra yeni fonksiyona girişte yığın konumu da kontrol edilir. Eksik çıkışların süreleri kesin olarak belirlenemez. Oturumda `incomplete`, klasik raporda atlanan ölçüm sayısını kontrol et. Aynı fonksiyonun özyinelemeli çağrılarında adres tek başına hangi seviyeden dönüldüğünü belirlemeye yetmeyebilir.

## Zaman noktaları ve iterasyonlar

[`timepoint_demo`](examples/timepoint_demo.cpp) 4.096 paketin her birinde dört zaman noktası saklar. Döngü bittikten sonra aynı noktalardan çözümleme, risk kontrolü, yayınlama ve toplam işlem sürelerini çıkarır. Ardışık paket başlangıçlarını karşılaştırarak **4.095 tam iterasyon aralığı** hesaplar.

```sh
cmake -S . -B build/timing -DCMAKE_BUILD_TYPE=Release -DLAT_BUILD_EXAMPLES=ON
cmake --build build/timing --target timepoint_demo -j
(cd build/timing && ./timepoint_demo)
python3 tools/plot_profile.py build/timing/timings.json -o build/timing/timings.html
python3 tools/plot_profile.py build/timing/timeline.json -o build/timing/timeline.html
```

`build/timing/timings.html` dosyasını aç. **Iterations** sekmesinden **Risk check** seç. Her 128. pakette daha uzun bir kontrol çalışır. İşaretçiyi çizgi üzerinde gezdirerek süreleri oku. **Previous** ve **Next** ile 256 ölçümlük sayfalar arasında geçebilirsin. Her sayfada kırmızı nokta o sayfanın en yüksek değerini gösterir.

![İlk 256 pakette 128 ve 256 numaralı uzun kontroller ile 213. paketteki ek gecikme](docs/images/iterations.svg)

Bu koşuda en uzun kontrol 213. pakette gerçekleşti. Bu ek gecikmenin nedenini tek başına süre grafiğinden belirleyemeyiz. Aynı sayfada **Packet** ve **Start to start** ölçümlerini seçerek gecikmenin toplam süreyi ve sonraki paketin başlangıcını nasıl etkilediğini incele.

| Çıktı | İçeriği |
|---|---|
| `timeline.json` | Tüm tamamlanmış iterasyonların adlandırılmış zaman noktaları, kayıp sayısı, saat ve dönüşüm oranı. `timeline.html` ile sonradan aralık seçebilirsin. |
| `points.csv` | Ham 64 bit sayaçlar, saat adı ve `ticks_per_ns`. İki sayacın tam sayı farkını alıp bu orana bölerek nanosaniyeyi bulabilirsin. |
| `timings.csv` | Her ölçümün çağrı sayısı, toplamı, ortalaması, en düşük ve en yüksek süresi ile yüzdelikleri |
| `timings.json` | Histogramlar ve saklanan sürelerin kayıt sırasını koruyan `samples_ns` dizileri |

### TimePoint Correlation

**Tek kayıtla istediğin iki aşama arasındaki süreyi incele.** Yukarıdaki komutlarla üretilen `build/timing/timeline.html` dosyasını aç. Tüm veriler HTML’in içindedir. VxWorks üzerinde kayıt alıyorsan yalnızca `timeline.json` dosyasını geliştirme makinesine taşıyıp `python3 tools/plot_profile.py timeline.json -o timeline.html` çalıştırabilirsin.

![Örnek kayıttaki dört noktanın altı p99 değeri ve en yavaş paketin üç aşaması](docs/images/correlation.svg)

Örnekteki bir koşuda `Received → Published` için p99 **39,875 µs** oldu. En yavaş paketin (3708) yaklaşık 900 µs’lik süresinin 899,5 µs’si `Received → Decoded` aralığında geçti. Bu, hangi aşamayı araştıracağını gösterir. Tek başına gecikmenin nedenini açıklamaz.

1. **From / To** ile `Decoded → Published` seç. İlk aşamayı dışarıda bırakarak risk kontrolü ve yayınlamanın toplam süresini incele.
2. **Latency matrix** tablosunda satır başlangıcı, sütun bitişi gösterir. Dört noktanın altı ileri yönlü çifti vardır. Hücreye tıkla veya **Metric** ile minimum, ortalama, p50, p90, p99, p99.9 ve maksimum arasında geçiş yap. Her çift için önce her iterasyondaki sayaç farkı alınır. Yüzdelik, bu farklar sıralandıktan sonra `ceil(p × N / 100)` sırasındaki değerdir. Aşama yüzdeliklerini toplamak farklı sonuç verebilir.
3. **Outlier analysis** seçilen aralıktaki en yavaş 10 iterasyonu sıralar. **Stage** sütunu kendi medyanının en fazla üzerine çıkan aşamayı gösterir. Artış yoksa hücrede çizgi görünür.
4. **Iteration explorer** için listedeki bir numaraya veya grafikteki bir tepeye tıkla. Geniş kayıtlarda grafiğin her sütunu en yavaş örneğe gider. Herhangi bir iterasyona numarasıyla da ulaşabilirsin. Aralık değişince seçilen iterasyon korunur.
5. **Raw ticks** bölümünde seçilen iterasyonun tüm sayaçlarını ve ilk noktaya uzaklıklarını karşılaştır. JSON sayaçları ondalık metin olarak taşır. Tarayıcı farkı `BigInt` ile alır ve ardından nanosaniyeye çevirir.

#### Kendi zaman çizelgeni kaydet

[`lat::Timeline<N, K>`](include/lat/timeline.hpp) her biri tam `N` nokta içeren en fazla `K` iterasyon tutar. [Örnek uygulama](examples/timepoint_demo.cpp) aynı noktaları `Measurements`, `Stopwatch` ve `Checkpoints` ile de kullanır.

```cpp
static lat::Timeline<4, 4096> timeline;
const auto& conv = lat::time_converter();
timeline.reset();
for (int i = 0; i < 4096; ++i) {
    const auto received = lat::now();
    if (!timeline.begin_iteration() || !timeline.mark("Received", received)) return 1;
    decode();
    if (!timeline.mark("Decoded")) return 1;
    check_risk();
    if (!timeline.mark("Checked")) return 1;
    publish();
    if (!timeline.mark("Published") || !timeline.end_iteration()) return 1;
}
if (!timeline.save("timeline.json", conv)) return 1;
const auto duration = timeline.duration(0, 1, 3);
if (duration.valid()) std::printf("Decoded to published = %.2f ns\n", duration.ns(conv));
```

- C++ indeksleri sıfırdan başlar. `duration(0, 1, 3)` ilk iterasyonda ikinci ve dördüncü noktaların farkıdır. `point(0, 1)` bir `std::optional<TimePoint>` döndürür. HTML’de ilk iterasyon `#1` olarak görünür.
- İlk tam satır adları ve sırayı belirler. Boş veya yinelenen adlar, değişen sıra, geriye giden sayaç, eksik veya fazla nokta satırı geçersiz kılar. Eşit sayaç değerleri geçerlidir. Her işlemde dönüş değerini kontrol et. `size()` tamamlanan satırları, `dropped()` atılan satırları sayar. Dolu kayıt yeni iterasyonu reddeder. Açık veya boş kayıtta `save()` başarısız olur.
- Her çalışan için ayrı kayıt kullan. Adlar `reset()` çağrısına veya son dışa aktarmaya kadar geçerli ve değişmez kalmalıdır. Sabit metinler uygundur. Sayaç dizisi `8 × N × K` bayt yer kaplar. Örnekte bu 128 KiB eder. Küçük görev yığınlarında diziyi önceden ayır. Kayıt sırasında dinamik bellek ayrılmaz. Dönüşüm ve dosya yazma işlemlerini ölçümün dışında yap.

### Kendi kodunda kullan

`lat::lat` hedefine bağlanıp `#include <lat/lat.hpp>` ekle. [Zaman noktaları](include/lat/timepoint.hpp) ve [ölçüm araçları](include/lat/measurements.hpp) Mod A ve Mod B ile kullanılabilir. Manuel ölçümleri `save()` ile ayrıca kaydet. Mod B kancalarının çalıştığı aralıklar kancaların maliyetini de içerir.

```cpp
const auto& conv = lat::time_converter();
lat::Measurements work("Processing", 1000);
lat::Stopwatch timer("Iteration", 1000);
timer.start();
for (int i = 0; i < 1000; ++i) {
    const lat::TimePoint begin = lat::now();
    process_packet();
    const auto end = lat::now();
    const lat::Duration duration = end - begin;
    if (!work.record(duration) || !timer.lap(end).valid()) return 1;
}
timer.stop();
lat::print_header();
work.report();
timer.report();
const auto p99 = work.summary(conv).p99_ns;
std::printf("Processing p99 = %.2f ns\n", p99);
if (!lat::save_measurements("run.json", {&work, &timer.laps()})) return 1;
```

`work` yalnızca `begin` ile `end` arasını ölçer. İlk tur `timer.start()` ile başlar, sonraki turlar bir önceki `end` noktasından itibaren geçen süreyi içerir. `timer.stop()` toplam süreyi sabitler. Yalnızca `lap()` çağrıları histograma örnek ekler. Yeni `start()` eski turları temizler.

```cpp
lat::Checkpoints<3> stages;
stages.mark("Received");
decode();
stages.mark("Decoded");
publish();
stages.mark("Published");
stages.report();

const auto publish_ns = stages.previous(2).ns();
const auto packet_us = stages.total(2).us();
```

- **Ham zaman noktası.** `lat::now()` 8 baytlık bir `TimePoint` döndürür. `point.ticks()` değerini saklayıp `lat::TimePoint(raw)` ile geri yükleyebilirsin. Aynı sayaç ve zaman tabanındaki noktaları karşılaştır. Bunlar takvim zamanı değildir. Kaydedilmiş bir ölçümün dönüşümünde o kaydın `lat::TickConverter(ticks_per_ns)` değerini kullan.
- **Süre.** `Duration` için `ticks()`, `ns()`, `us()` ve `ms()` kullanılabilir. Varsayılan dönüşüm ilk kullanımda bir kez kalibre edilir. Gerçek zamanlı döngüden önce `lat::time_converter()` çağır. Saat okuma maliyeti otomatik düşülmez. Ters sıralı noktalar geçersiz süre üretir. `valid()` ile kontrol et. Sıfır süre geçerlidir.
- **Bellek.** `Measurements("Work")` tüm örnekleri histogramda sayar. `Measurements("Work", 1000)` ayrıca ilk 1.000 süreyi saklar ve HTML’de **Iterations** sekmesini açar. `record(start, end)` veya `record(duration)` geçersiz süreyi reddeder. `sample(i)` ve `retained()` ile geçmişi okuyabilir, `save("work.json")` ile tek seriyi yazabilirsin. `reset()` kapasiteyi korur.
- **Aşama ve iş parçacığı sınırları.** `Checkpoints<N>` sabit kapasitelidir. `mark(name, point)` önceden alınmış bir noktayı da kabul eder. Kapasite dolduğunda veya zaman geriye gittiğinde `false` döner. Adlar için ömrü yeterli metinler kullan. Her çalışan için ayrı nesneler oluştur. Her `Measurements` ve `Stopwatch` yaklaşık 58 KiB histogram içerir. Küçük görev yığınlarında örnekteki gibi depolamayı önceden ayır. Kayıt sırasında ek bellek ayrılmaz. Dosya yazma ve raporlamayı ölçüm döngüsü dışında yap.

## Mikrobenchmark ve zaman serisi

`Bench::run()` tarafından döndürülen referans, aynı nesne üzerinde başka ölçümler eklendiğinde geçerli kalır. `results()` artık `const std::deque<BenchResult>&` döndürür. Dönüş türünü açıkça `std::vector` olarak yazdıysan `const auto& results = bench.results();` kullan. Zaman serisinde `slice_ms` ve `t_ms` alanları sayacın gerçek adımına göre yazılır ve mikrosaniyeden kısa dilimleri korur.

| Araç | Örnek | Kullanım |
|---|---|---|
| Saat kalibrasyonu ve okuma maliyeti | [clock_demo](examples/clock_demo.cpp), [overhead_demo](examples/overhead_demo.cpp) | `lat::calibrate()` ve `lat::measure_overhead()` ile saat çözünürlüğünü ve ölçüm maliyetini incele. |
| Histogram | [histogram_demo](examples/histogram_demo.cpp) | `lat::Histogram<>` ile sabit bellekte dağılım ve yüzdelikler hesapla. |
| Benchmark | [bench_demo](examples/bench_demo.cpp) | `lat::Bench` ile ısınma, iterasyon, CPU sabitleme ve çekirdek değiştiren örnekleri yönet. |
| Toplu ölçüm | [batch_demo](examples/batch_demo.cpp) | `batch = 1` tek çağrı, `0` otomatik, daha büyük değerler sabit grup boyutudur. Gruplama kısa işleri ölçmeyi kolaylaştırır, kuyruk gecikmelerini ortalamaya katabilir. |
| Sabit hızda trafik | [co_demo](examples/co_demo.cpp) | `lat::run_at_rate` ile hizmet süresini planlanan başlangıçtan itibaren yanıt süresiyle karşılaştır. `record_corrected` ile bilinen aralığa göre histogramı düzeltebilirsin. |
| Zaman serisi | [timeseries_demo](examples/timeseries_demo.cpp) | `lat::TimeSeries<>` ve `lat::report_timeseries` ile gecikmedeki sıçramaları zaman dilimlerine ayır. |

### Saat bilgisi ve adaptif ısınma

```cpp
#include <lat/lat.hpp>

int main() {
    lat::BenchOptions options;
    options.warmup.mode = lat::WarmupMode::Adaptive;
    options.warmup.min_iterations = 10000;
    options.warmup.max_iterations = 200000;
    lat::Bench bench(options);
    std::uint64_t x = 1;
    const auto& result = bench.run("step", [&] {
        x = x * 3 + 1;
        lat::do_not_optimize(x);
    });
    bench.report();
    return result.warmup.status == lat::WarmupStatus::InvalidOptions;
}
```

Varsayılan `Fixed` modunda `warmup_iterations` geçerlidir. `Adaptive` modunda her pencere dokuz bloğun ortanca süresini kullanır. Varsayılan ayarlarda blok başına 128 çağrı yapılır. En az 10.000 çağrı sonrasında arka arkaya beş pencerenin en büyük ve en küçük medyanı arasındaki fark en küçüğün %2’sini aşmıyorsa ısınma biter. Bu kontrol iş yükünün sürelerini izler. CPU frekansı veya sıcaklığı yine değişebilir.

`result.warmup.iterations` sadece ısınma çağrılarını sayar. Otomatik grup boyutu seçimi ve ölçüm ayrıca çalışır. `Stable` kararlılığı, `LimitReached` üst sınıra ulaşıldığını gösterir. Geçersiz ayarlarda `InvalidOptions` döner, ısınma atlanır ve ölçüm devam eder.

`bench.diagnostics()` saat kaynağını, bir tikin süresini, sayaç hızını, minimum okuma maliyetini ve sabitlenen CPU’yu verir. Kalibrasyon yapıldığında `calibration_spread_pct` en yüksek ve en düşük hız farkının medyana oranını yüzde olarak gösterir. `clock_ghz` zaman sayacına aittir. Linux'ta okunabilirse `scaling_cur_khz` rapor anındaki CPU için CPUFreq değerini verir. Bu değer ölçüm boyunca gerçekleşen çekirdek hızından farklı olabilir. Desteklenmeyen alanlar boş kalır.

x86 üzerinde `lat::clock_capabilities()` ile `Bench` oluşturmadan önce invariant TSC ve RDTSCP desteğini sorgulayabilirsin. Kontrol saat seçimini değiştirmez. RDTSCP desteklenmiyorsa tüm hedefleri `LAT_FORCE_CHRONO` ile derle.

### Benchmark ölçüm kalitesi

`Bench::run()` her seri için `result.quality` değerini saklar. `bench.report()` sonuçları konsola ve `LAT_OUTPUT=bench.json` ayarlandığında JSON dosyasında her serinin `quality` alanına yazar. CSV sütunları değişmez.

```cpp
#include <lat/lat.hpp>
#include <cstdio>

int main() {
    lat::BenchOptions options;
    options.collect_system_stats = true;
    options.discard_migrated = false;
    lat::Bench bench(options);
    std::uint64_t n = 0;
    const auto& result = bench.run("increment", [&] {
        ++n;
        lat::do_not_optimize(n);
    });
    bench.options().discard_migrated = true;  // Applies to future runs.
    bench.report();
    const auto& q = result.quality;
    std::printf("%llu migrations, %llu discarded\n",
                static_cast<unsigned long long>(q.migrated),
                static_cast<unsigned long long>(q.discarded));
}
```

| Alan | Nasıl yorumlanır? |
|---|---|
| `attempted`, `retained`, `discarded` | Denenen, histogramda tutulan ve atılan örnek sayılarıdır. Toplu ölçümde bir grup tek örnektir. Isınma ve grup boyutu seçimi sayılmaz. Hiç örnek kalmadıysa yüzdelikleri yorumlama. |
| `migrated`, `discard_migrated` | Giriş ve çıkış CPU’su farklı örnekler ve koşuda uygulanan eleme ayarıdır. Örneğin 1.000 denemede 3 geçiş olduysa eleme açıkken 997, kapalıyken 1.000 örnek tutulur. Sonraki ayar değişiklikleri eski sonuçları etkilemez. |
| `histogram_max_relative_error` | Histogramın bağıl hata üst sınırıdır. Varsayılan değer 0,0078125 yani %0,78125’tir. Örnek sayısı azsa özellikle yüksek yüzdelikler değişken olabilir. |
| `estimated_clock_fraction` | Bir grup için minimum saat okuma maliyetinin, bu maliyet ile düzeltilmiş ortalama grup süresi toplamına oranıdır. Çok kısa süreler sıfıra kırpılabildiğinden sonuç yaklaşık bir değerdir. |
| `calibration_spread_pct` | Saat kalibrasyonu denemelerinin yüzde cinsinden yayılımıdır. Saat kaynağı ve okuma maliyeti rapor başlığındadır. |
| `context_switches` | Desteklenen Linux sistemlerinde ölçüm döngüsü boyunca çağıran iş parçacığının gönüllü ve zorunlu bağlam değişimlerinin toplamıdır. |
| `cpu_before`, `cpu_after`, `scaling_before_khz`, `scaling_after_khz` | Döngü öncesinde ve sonrasında okunan CPU kimlikleri ve varsa Linux CPUFreq değerleridir. İki okuma arasındaki değişimleri göstermez. |

Son iki satır için `collect_system_stats = true` gerekir. Bu sorgular ölçüm döngüsünün dışında yapılır. Ulaşılamayan isteğe bağlı değerler C++ tarafında boş kalır ve JSON’a eklenmez. Sıfır ölçüldüğünde sıfır raporlanır.

[Ölçüm kalitesi eşikleri](docs/sessions.md#ölçüm-kalitesi-eşikleri) ile karşılaştırmadan önce her koşuyu denetle. Örneğin `--min-samples 10000 --max-discard-ratio 0.01` en az 10.000 tutulmuş örnek ister ve %1’den fazla örnek kaybını reddeder. `--strict` artık aday benchmark’ın bildirdiği atılmış örnekleri de kontrol eder.

### Sırada bekleme süresi

![Saniyede 100 bin istekte planlanan başlangıca göre yanıt süresi, yüksek yüzdeliklerde hizmet süresinden ayrılıyor](docs/coordinated_omission.png)

`co_demo` her 20.000 çağrıda bir 2 ms duraklar. Mavi `service` eğrisi işlem süresini, kırmızı `response` eğrisi planlanan başlangıçtan bitişe kadar geçen süreyi gösterir. Bu koşuda p99.9 hizmet süresi 208 ns iken beklemeyi de içeren yanıt süresi 1,81 ms oldu.

### Zaman serisi ve ısı haritası

![25 ms dilimlerde ilk 150 ms ısınma ve son 300 ms içinde iki ayrı gecikme bandı](docs/timeseries_heatmap.png)

`timeseries_demo` ölçümleri 25 ms’lik dilimlere ayırır. Son 300 ms’de üst panelde p50 ile p99 ayrılır. Alt paneldeki iki parlak yatay şerit aynı zaman aralığında iki farklı hızda çalışan işleri gösterir.

```sh
LAT_OUTPUT=co.json ./build/co_demo
LAT_OUTPUT=ts.json ./build/timeseries_demo
python3 tools/plot_profile.py co.json -o summary.html
python3 tools/plot_profile.py ts.json -o timeseries.html

# Matplotlib gerektiren statik grafikler
python3 tools/plot_profile.py co.json --kind percentile -o response.png
python3 tools/plot_profile.py ts.json --kind timeseries -o timeseries.png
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

### Kalite kontrolleri

```sh
cmake -S . -B build/quality -DLAT_BUILD_TESTS=ON
cmake --build build/quality --target lat_check_headers -j
# Doxygen kuruluysa build/quality/html/index.html oluşturur
cmake --build build/quality --target lat_api_docs
```

[Kalite iş akışı](.github/workflows/quality.yml) bağımsız başlık derlemelerini, biçimlendirmeyi, statik analizi ve sanitizer testlerini çalıştırır. Kapsama ölçümü için Ubuntu üzerinde örnek uygulamaları kapatır, klasik Mod B'yi tek kayıt alanıyla derler ve bu yapılandırmadaki tüm CTest testlerini çalıştırır. GitHub Actions'taki `cpp-coverage` arşivini açıp `coverage.html` üzerinden dosya ve satır bazında çalışmayan dalları inceleyebilirsin. Derleyicilerin ürettiği dallar farklı olabildiği için oranları aynı platform ve derleyiciyle karşılaştır.

Aynı GCC çalışmasında iki ayrı dal kapsamı gösterilir. **Branches** önceki sürümlerle karşılaştırabileceğin tüm dalları içerir (`coverage.html`, `coverage.json`). **Branches excluding exception edges** yalnızca GCC'nin istisna geçişi olarak işaretlediği dalları `gcovr --exclude-throw-branches` ile çıkarır (`coverage.no-throw.html`, `coverage.no-throw.json`). İki rapor da aynı kaynak dosyalarını ve test sayaçlarını kullanır. İkinci oranı karşılaştırırken aynı filtreyi kullanan bir sürümü esas al.

PR denetimi aynı makinede taban sürümünü ve adayı beşer kez dönüşümlü ölçer. Toplu histogram ve manuel kapsam ölçümlerinin ortalama p50 değeri taban değerin 1,30 katını 10 ns'den fazla aşarsa denetim başarısız olur. Bunlar paylaşımlı CI makineleri için başlangıç eşikleridir.

### Sürüm kalite raporu

GitHub Releases üzerinden bir sürüm veya ön sürüm yayımlandığında [Release quality](.github/workflows/release-quality.yml) o etiketteki commit için CI ve Quality kontrollerini çalıştırır. Yalnızca etiket oluşturmak raporu yayımlamaz. Tüm kontroller geçince sürüm notlarına İngilizce bir **Quality report** bölümü eklenir. Bu bölümde commit ve Actions bağlantıları, Ubuntu 24.04/GCC üzerinde satır, fonksiyon ve dal kapsamı ile yapılandırma başına geçen ve atlanan CTest testleri yer alır. Farklı yapılandırmalarda tekrarlanan testler ayrı sayılır.

Dosya ve satır ayrıntıları için sürümdeki `lumina-coverage-<commit>.zip` arşivini çıkarıp `coverage.html` dosyasını aç. Arşivde her iki kapsam raporunun HTML ve JSON dosyaları bulunur. Değiştirilemez sürümlerde (immutable releases) arşiv yalnızca Actions çalışmasının saklama süresi boyunca indirilebilir.

- **Önizleme** için Actions → Release quality → Run workflow yolunu izle. Bu işlem özeti ve arşivi üretir, sürüm oluşturmaz ve sürüm notlarını değiştirmez.
- **Yeniden çalıştırmak** için ilgili sürümün Actions çalışmasını kullan. Otomatik bölüm güncellenir, elle yazdığın notlar korunur ve aynı commit için mevcut arşivin üzerine yazılmaz. Etiket başka bir commit'e taşınmışsa güncelleme durur.

## Ayrıntılı kılavuzlar

- [Kaynak kod eşleştirme](docs/source-correlation.md) derleme yollarını eşlemeyi, kod parçalarını rapora eklemeyi ve satır ısı haritası oluşturmayı anlatır.
- [Oturumlar ve analiz](docs/sessions.md) gerçek zamanlı kayıt sınırlarını, veri biçimini, istatistikleri ve platform sayaçlarını açıklar.
- [Kurulum ve entegrasyon](docs/integration.md) `find_package`, `FetchContent`, `add_subdirectory`, Mod B filtreleri ve VxWorks ayarlarını içerir.
- [Mimari](docs/architecture.md) saatleri, histogramları ve iç içe çağrıların ölçümünü açıklar.
- [Görselleştirme](docs/visualization.md) klasik raporları ve grafik seçeneklerini gösterir.
