# `lat` Mimarisi ve Tasarım İlkeleri

`lat` (Lumina), yüksek hassasiyetli gecikme (*latency*) ölçümü için tasarlanmış, çekirdeği **header-only** (C++17) bir ölçüm ve profilleme kütüphanesidir.

---

## 1. Temel Sıcak Yol (Hot Path) Kuralları

Ölçüm kodunun kendisi ölçtüğü işi bozmamalıdır:
1. **Ham tick kaydı.** Oturum kaydedicisi tamponda sakladığı olayların sürelerini tick olarak tutar. Dışa aktarırken nanosaniyeye çevirir. Tampon dolunca sonraki çağrıları doğrudan özetlere ekler. Bu durumda kayıt sırasında da dönüşüm yapılır.
2. **Bellek ayırma.** `Histogram<S>`, `TimeSeries<S>` ve oturum tamponları ölçümden önce hazırlanır. Klasik Mod A ve B ihtiyaç duydukça bellek ayırabilir.
3. **İş parçacığı başına kayıt.** Klasik Mod A, çalışan çıkarken histogramları ortak toplamda birleştirir. Klasik Mod B, biten çalışanın çağrı yığınını sıfırlar ve birikmiş histogramları ile çağrı yollarını koruyarak alanı yeniden kullanır. Her alan en fazla 4096 fonksiyon ve 4096 ayrı yol tutar. Sınırlı oturum kaydedicisi çalışan alanlarını yeni bir `initialize()` çağrısına kadar korur.
4. **Karamsar (conservative) raporlama:**
   - Histogram tabanlı yüzdelikler gözlenen maksimumla sınırlı kova üst sınırını kullanır. Tam saklanan oturum serilerinde sıralı örneklerden kesin yüzdelikler hesaplanır.
   - Saat vergisi düzeltmesinde `p50` değil **`min`** çıkarılır; vergi altında kalan örnekler sıfıra kırpılır. Profil toplamında bu örnekler diğer çağrıların süresinden düşülmez. Vergi 256 tick veya üzerindeyse ve minimum ölçümü aşıyorsa, ham örnekler tek tek saklanmadığından toplam ve ortalama için kova üst sınırları kullanılır. Bu sınırlar gözlenen maksimumu aşmaz.

---

## 2. Bileşen Haritası

| Başlık / Dosya | Görev | Bellek / Maliyet Notu |
|---|---|---|
| `include/lat/clock.hpp` | Taşınabilir sayaç (`rdtsc`+`lfence`, `cntvct_el0`+`isb`, `steady_clock`) + `calibrate()` | x86 kalibrasyon ister; ARM64 `cntfrq_el0` okur |
| `include/lat/histogram.hpp` | Sabit bellekli log-lineer histogram (`Histogram<S>`) | `S=7` → 7.424 kova ≈ 58 KB, max göreli hata ≤ %0.78 |
| `include/lat/overhead.hpp` | Boş `start()->stop()` vergisi ölçümü ve güvenli alt-sınır çıkarma | `correct(v)` taşmasız (`uint64_t`) |
| `include/lat/compiler.hpp` | `do_not_optimize` ve `clobber_memory` | Yalnızca derleyici engeli (0 ek CPU komutu) |
| `include/lat/cpu.hpp` | Çekirdek sabitleme (`pin_to_cpu`), P-core QoS, `current_cpu` | Linux, Windows, macOS, VxWorks 7 SMP/DKM |
| `include/lat/bench.hpp` | Benchmark runner: warm-up, migration kontrolü, otomatik/elle batch | Mili-tick (`kSubTicks=1000`) alt-tick hassasiyeti |
| `include/lat/scope.hpp` | Mod A: `LAT_SCOPE` / `LAT_FUNCTION` RAII profilleme | `-DLAT_DISABLE` ile sıfır maliyet |
| `include/lat/rate.hpp` | Coordinated Omission: `run_at_rate` (`service` vs `response`) | `record_corrected` ile geçmiş veri kurtarma |
| `include/lat/timeseries.hpp` | Zaman-dilimli gecikme kaydı (Time Series & 2D Heatmap) | `Histogram<4>` ≈ 7.8 KB/dilim |
| `include/lat/export.hpp` | CSV ve JSON dışa aktarım (`LAT_OUTPUT`, `profile_save`) | 0 ns'ye kırpılan kovalar JSON'da birleştirilir |
| `src/trace.cpp` ve `src/trace_internal.hpp` | Oturum kaydı ve sabit kapasiteli tablolar | `Config::memory_limit` |
| `src/trace_export.cpp` | JSON ve LAT1 yazımı | Çalışanlar beklerken dışa aktarılır |
| `src/symbols.cpp` | Sembol çözümleme ve ad alanı filtreleri | Rapor sırasında çalışır |
| `src/instrument.cpp` | Mod B: `-finstrument-functions` kancaları + `LAT_FLAMEGRAPH` | Exclusive `self_ticks` + O(1) yığın yolu tablosu |

---

## 3. Saat Arka Uçları ve Çözünürlük

| Platform | Arka Uç | Tipik 1 Tick | Kalibrasyon |
|---|---|---|---|
| x86-64 (Linux / Windows / VxWorks) | `lfence; rdtsc; lfence` / `rdtscp; lfence` | ~0.3–0.5 ns | Gerekli (`calibrate()`) |
| ARM64 (Apple M1/M2/M3) | `isb; mrs cntvct_el0; isb` | **41.7 ns** (24 MHz) | Gerekmez (`cntfrq_el0`) |
| ARM64 (Apple M4 / modern Sunucu ARM) | `isb; mrs cntvct_el0; isb` | **1.0 ns** (1 GHz) | Gerekmez (`cntfrq_el0`) |
| Diğer / `-DLAT_FORCE_CHRONO` | `std::chrono::steady_clock` | 1 ns (API) | Gerekmez |

> **Kaba saatlerde kısa iş ölçümü:** 1 tick = 41.7 ns olan bir CPU'da 10 ns'lik işi tek tek ölçmek anlamlı dağılım vermez. `BenchOptions::batch = 0` (otomatik batch) örnek başına ≥ 100 tick olacak şekilde çağrıları gruplar; ancak ardışık çağrılar bağımsızsa CPU onları üst üste çalıştırarak *latency* yerine *throughput* ölçer ve tekil kuyruk sıçramaları ortalamaya karışır. Bu yüzden varsayılan `batch = 1`'dir.

---

## 4. İki Profilleme Modu: Mod A vs Mod B

- **Mod A (`LAT_SCOPE` / `LAT_FUNCTION`):**
  - İşaretlediğin fonksiyon ve blokları nanosaniye hassasiyetinde ölçer.
  - `LAT_SCOPE("isim")` derleme zamanında sabit string literali bekler (`static const int` ile satır başına bir kez slot alır).
  - `-DLAT_DISABLE` tanımlandığında tüm makrolar tamamen boşalır.
- **Mod B (`-finstrument-functions` / `lat::instrument`):**
  - Derleyicinin giriş ve çıkış kancası eklediği çağrıları izler. `LAT_FLAMEGRAPH=stacks.folded` ile çağrı yollarını kaydeder.
  - Darboğaz adaylarını Mod B ile bulup hassas ölçümü Mod A ile yapabilirsin.

### Kayıt maliyetini ölçme

Klasik Mod B, her fonksiyon ve çalışan için ham ve düzeltilmiş süreleri ayrı tutar. Her histogram 128 sayaçlık sayfalar kullanır. Bir aralığa ilk örnek geldiğinde 1 KiB ayrılır. Çok geniş dağılımlarda 58 sayfanın tümü kullanılabilir. Sayfa tablosu ve ayırıcı maliyeti de vardır. `instrument_storage().storage_bytes` ayrılmış sayfaları ve tabloları kapsar. Ayırıcı ek yükünü ve rapor oluştururken kullanılan geçici belleği kapsamaz. Dışa aktarırken görünür fonksiyonlar için tam histogramlar oluşturulur.

Oturum kaydında her çalışanın ayrı bir indeksi vardır. Aynı kovaya düşen anahtarlar bir zincir oluşturur. Adres, tür ve bütçe eşitliği ayrıca denetlenir. Tablo dolunca yeni etiket araması yalnızca ilgili zinciri gezer. Tüm anahtarlar aynı kovaya düşerse en fazla `max_functions` kayıt incelenir.

Linux üzerinde aşağıdaki deneyi iki sürüm için aynı `tests/recorder_probe.cpp` ile çalıştır. Eski sürümde `root` değişkenine o kaynak ağacının yolunu ver. Gerçek zamanlı kayıt için derlemeye `-DLAT_REALTIME_SAFE` ekle. Bu seçenek klasik Mod B ölçümünü atlar.

```sh
root=.
g++ -std=c++17 -O3 -pthread -I"$root/include" -DLAT_HAS_TRACE -DLAT_INLINE_HOOKS \
  tests/recorder_probe.cpp "$root"/src/*.cpp -ldl -o recorder_probe
./recorder_probe
```

`classic-warm` 1.000 farklı adres üzerinde ısınma sonrası kanca maliyetini ölçer. `retained` tek etiketi, `128-labels` ise 128 etiketi dönüşümlü kullanır. `saturated-miss` dolu fonksiyon tablosunda yeni etiketleri dener. `saturated-hit` dolu olay tamponunda bilinen etiketi ölçer. Sonuçlar çağrı başına ortalama maliyettir. Aynı çekirdekte birkaç tekrarı karşılaştır.

### İç içe çağrılar

Her iş parçacığı kendi çağrı yığınını tutar. Her çağrıda gövdenin başlangıç ve bitiş anlarına ek olarak kayıt işlemlerinin başladığı ve alt çağrının sonuçlarının işlendiği anlar okunur. Dönüşte yalnızca doğrudan üst çağrının sayaçları güncellenir. Aynı fonksiyon kendini çağırdığında da her seviye ayrı hesaplanır.

- **Ham süre** gövdenin iki saat okuması arasındaki süredir. Alt çağrıların kayıt işlemleri bu aralığın içindedir.
- **Düzeltilmiş kendi süresi** ham süreden doğrudan alt çağrıların kayıt işlemleri dahil tüm aralıklarını ve çağrının kendi saat okuma maliyetini çıkarır. Negatif sonuç sıfıra kırpılır.
- **Düzeltilmiş kapsayıcı süre** kendi süresi ile doğrudan alt çağrıların düzeltilmiş kapsayıcı sürelerinin toplamıdır. Sonuç ham süreyi aşamaz.

`A → B → C` zincirinde B'nin düzeltilmiş süresi C'yi zaten içerir. A yalnızca B'nin sonucunu ekler. Örneğin düzeltilmiş kapsayıcı süreler 10, 4 ve 1 ms ise flame graph ağırlıkları sırasıyla 6, 3 ve 1 ms olur. Toplam 10 ms'dir. Gizli veya kaybolmuş olaylarda görünür yığından hesaplanan kendi süresi, tüm çağrıları kapsayan histogram özetinden farklı olabilir.

Mod B ve oturumlar düzeltmeyi her örnek için histogramdan önce yapar. Klasik Mod A da alt çağrıların maliyetini örnek başına çıkarır. `profile_save` ve `profile_report` ile verilen sabit saat maliyeti bu modda dışa aktarım sırasında uygulanır. Klasik Mod B'deki `hook_tax_ns` boş bir kanca çiftinin referans maliyetidir. Bu değer ikinci kez çıkarılmaz.

| JSON alanı | Anlamı |
|---|---|
| `total_ns`, `self_ns` | Düzeltilmiş kapsayıcı süre ve doğrudan yapılan işin toplam süresi |
| `raw` | Ham toplam, kendi süresi ve yüzdelikler |
| `child_calls`, `descendant_calls` | Tamamlanan doğrudan ve tüm alt çağrılar. Rapor filtresinin gizlediği çağrılar da sayılır. |
| `instrumentation_overhead_ns`, `overhead_ratio` | Ham ve düzeltilmiş toplamın farkı ve bu farkın ham toplama oranı (0–1) |
| `corrected_durations_ns` | JSON ve LAT1 oturumlarında `events` sırasıyla eşleşen düzeltilmiş süreler. Olayların kendi zamanları ham kalır. |

Kayıt sırasında işlemci değişimi veya kesinti düzeltme tahminini etkileyebilir. Kancanın ilk ve son saat okumalarının dışında kalan işlemler, önbellek etkileri ve eksik çağrıların maliyeti tamamen ayrılamaz. Isınma turu kullan ve çok sık çağrılan küçük fonksiyonlar için [derleme filtrelerini](integration.md#mod-b-filtreleri) değerlendir.

---

## 5. Platform Destek Matrisi

| Özellik | Linux (GCC / Clang) | Windows x64 (MSVC) | macOS (Apple Clang) | VxWorks 7 (RTP / DKM) |
|---|---|---|---|---|
| Çekirdek `lat::lat` (header-only) | C++17 | C++17 | C++17 | C++17 |
| `pin_to_cpu` | `pthread_setaffinity_np` | `SetThreadGroupAffinity` | Desteklenmiyor, QoS ipucu var | SMP üzerinde `taskCpuAffinitySet` |
| `current_cpu` | `rdtscp` aux / `sched_getcpu` | `GetCurrentProcessorNumberEx` | `-1` | SMP DKM'de `vxCpuIndexGet`, RTP'de `-1` |
| Mod B sembol çözümü | `dladdr` + `cxa_demangle` | MSVC Mod B desteklenmiyor | `dladdr` + `cxa_demangle` | DKM'de `symFind`, RTP'de `dladdr` veya ham adres |
| `LAT_BUILD_INSTRUMENT=OFF` | Destekli | Önerilen | Destekli | Önerilen |

### CPU sabitleme

`lat::pin_to_cpu(id)` yalnızca çağıran iş parçacığını veya task'ı seçilen
mantıksal CPU'ya sabitler ve başarı durumunu döndürür. Sabitleme, tekrar
değiştirilene veya iş parçacığı sonlanana kadar sürer. `Bench` nesnesinin
yıkılması önceki CPU maskesini geri yüklemez. CPU üzerinde başka işler de çalışabilir.

`LAT_PIN_CPU` ayarını programı başlatmadan önce ver. Lumina ayarı her iş parçacığı
için bir kez okur. Değer boşsa CPU maskesi değişmez. Sayı verirsen o CPU'yu,
`current` verirsen o anki CPU'yu kullanır. Başarılı bir `pin_to_cpu` çağrısı veya
açıkça verilen `BenchOptions::pin_cpu` değeri ortam ayarından önceliklidir.
Geçersiz veya desteklenmeyen bir istek uyarı üretir. Otomatik sabitleme
başarısız olursa ölçüm mevcut CPU maskesiyle devam eder.

- `Bench` kurucusunda seçim kalibrasyondan, saat maliyeti ölçümünden ve ısınmadan önce yapılır.
- Mod A'da ilk `LAT_SCOPE` girişinde, Mod B'de ilk fonksiyon kancasında zaman damgasından önce yapılır.
- `run_at_rate` ve parametresiz `TimeSeries::start()` başlangıç saatini okumadan önce ayarı uygular.
- Saati kendin okuyorsan, `start(t0)` kullanıyorsan veya dönüştürücüyü önceden hazırlıyorsan
  `lat::prepare_measurement_thread()` çağrısını `lat::calibrate()` öncesine koy.
  Sonuç, Lumina'nın bu iş parçacığına uyguladığı CPU numarasıdır. Sabitleme yoksa `-1` döner.
  O anki işlemciyi sorgulamak için `lat::current_cpu()` kullan.

Linux'ta yeni iş parçacıkları üst iş parçacığının CPU maskesini devralabilir.
Bu yüzden `current` farklı çalışanların farklı CPU'larda olmasını garantilemez.
Konteynerlerde süreç için izin verilen CPU numaralarını kullan.
Windows'ta kimlik `64 * işlemci_grubu + grup_içi_numara` olarak hesaplanır.
Örneğin grup 1 içindeki CPU 2 için `66` verilir.
VxWorks SMP'de `current_cpu()` kullanılamıyorsa doğrudan CPU numarasını seç.
