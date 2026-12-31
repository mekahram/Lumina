# Lumina ile oturum kaydı

Önce iki iş parçacığı kullanan [örneği](../examples/trace_demo.cpp) çalıştır. Örnek, kilit rekabetini görünür kılmak için yapay beklemeler kullanır. Sürelerini performans hedefi olarak alma.

```sh
cmake -S . -B build -DLAT_BUILD_TRACE=ON
cmake --build build --config Release --target trace_demo
./build/trace_demo
python3 tools/plot_profile.py session.lat -o session.html
```

Visual Studio ile çalıştırılacak dosya genellikle `build/Release/trace_demo.exe` konumundadır. Kayıtlar çalışma dizinine yazılır. HTML raporu çevrimdışı açılır.

Otomatik fonksiyon kancalarıyla aynı araçları denemek için
[Mod B hızlı başlangıcını](../README.md#mod-b-ile-hızlı-başlangıç) ve
[örnek iş yükünü](../examples/mode_b/pipeline.cpp) incele.

## Projene bağla

```cmake
find_package(lat CONFIG REQUIRED COMPONENTS trace)
target_link_libraries(my_app PRIVATE lat::trace)
```

Kaynak ağacını kullanıyorsan `find_package` yerine `add_subdirectory(Lumina)` kullan. `LAT_BUILD_TRACE=ON` ayarını Lumina'yı derlerken ver. Kurulu paketin Python araçları `LAT_TOOLS_DIR` dizininde bulunur.

`lat::lat` eski başlık tabanlı çalışma biçimini korur. `lat::trace` bağlanan hedefte `LAT_SCOPE` ve `LAT_FUNCTION` oturuma yazar. Açık oturum yokken bu kapsamlar veri üretmez. `LAT_DISABLE` kapsam makrolarını kapatır.

```cpp
#include <lat/lat.hpp>
using namespace std::chrono_literals;

int main() {
    lat::Config config;
    config.memory_limit = 16 * 1024 * 1024;
    if (!lat::initialize(config) || !lat::set_thread_name("MarketData")) return 1;
    if (!lat::profiler::start()) return 1;

    lat::PeriodicMonitor loop("ControlLoop", 1ms);
    for (int i = 0; i < 1000; ++i) {
        loop.tick();
        LAT_SCOPE_BUDGET("process_message", 50us);
        {
            LAT_SCOPE("decode");
            // Decode the next packet.
        }
    }
    lat::profiler::stop();
    return !lat::profiler::save("session.lat");
}
```

Mod B için `LAT_BUILD_INSTRUMENT=ON` ve `LAT_BUILD_TRACE=ON` ile derle. `lat_enable_instrumentation(my_app EXCLUDE_STDLIB ON)` otomatik kancaları bağlar. `<lat/instrument.hpp>` üzerinden aynı `start()` ve `stop()` çağrılarını yap. Elle işaretlemeyi de kullanıyorsan `lat::trace` hedefini ayrıca bağla. `initialize()` başarılı olunca süreç oturum yönetimine geçer. Mod B'nin kapanışta aldığı eski raporun yerine `profiler::save()` kullan. İsim çözümü ve rapor filtreleri kayıt dışa aktarılırken çalışır. Derleme sırasında elenmeyen fonksiyonlar filtrelense bile tamponda yer kaplar.

## Bağımsız oturumlar

`lat::trace` ile aynı süreçte birden çok elle işaretlenmiş kayıt tutabilirsin. Her `Session` kendi kapasitesini, çalışan listesini, saat kalibrasyonunu ve ölçümlerini saklar. Birini durdurmak veya sıfırlamak diğer kayıtları etkilemez. `lat::initialize()` çağırmak gerekmez. `LAT_SCOPE`, metrik makroları ve Mod B kancaları varsayılan profil kaydına bağlı kalır.

```cpp
#include <lat/lat.hpp>
using namespace std::chrono_literals;

int main() {
    lat::Config config;
    config.max_threads = 1;
    lat::Session pipeline(config);
    if (!pipeline.valid() || !pipeline.start()) return 1;
    lat::Session decoder(config);
    if (!decoder.valid() || !decoder.start()) return 1;
    {
        auto packet = pipeline.scope("packet");
        {
            auto decode = decoder.scope("decode", 50us);
            // Decode the packet.
        }
        decoder.stop();
        // Continue processing the packet.
    }
    pipeline.stop();
    return !(pipeline.save("pipeline.lat") && decoder.save("decoder.json"));
}
```

- Kurulum hatasında `valid()` değeri `false` olur. Nedeni öğrenmek için hemen `lat::last_error()` çağır. Bellek sınırı her nesneye ayrı uygulanır. Toplam dizi maliyeti için `storage_bytes()` değerlerini topla.
- `start()` çağrısını yapan iş parçacığı bir yuva kullanır. Her ek çalışan gerçek zamanlı bölüme girmeden önce kullanacağı her oturumda `session.set_thread_name("worker")` çağırmalı. `LAT_REALTIME_SAFE` ile kayıtsız çalışanın kapsamı reddedilir. Diğer derlemelerde ilk kapsam otomatik kayıt yapabilir. Yuva araması en fazla `max_threads` girdiyi tarar. Çalışan havuzu değişince yeni bir nesne oluştur.
- Kapsamı açan iş parçacığında kapat. Ödünç alınan etiket metnini dışa aktarma bitene kadar değiştirme veya serbest bırakma. Oturumu yok etmeden önce tüm kapsamları kapat ve çalışanları birleştir. Aşağıdaki kontrol ve dışa aktarma sınırları bu nesneler için de geçerlidir.

## Bellek tahmini ve kayıtlı etiketler

`lat::estimate_storage(config)` kalibrasyon yapmadan ve bellek ayırmadan hedef platformdaki kayıt dizilerinin boyutunu hesaplar. `per_thread_bytes` bir çalışanın yuvasını, indeksini, fonksiyon tablolarını, sayaç özetlerini, çağrı yığınını ve olay tamponunu kapsar. Toplam ihtiyaç `max_threads * per_thread_bytes + label_bytes` kadardır. Bu hesap `lat::initialize()` ve `lat::Session` ile ortaktır. Klasik Mod B, ayırıcı ek yükü, yönetim nesneleri ve rapor yazarken kullanılan geçici bellek bu toplama dahil değildir.

```cpp
#include <lat/lat.hpp>
#include <cstdio>
#include <string>

int main() {
    lat::Config config;
    config.label_bytes = 1024;
    const auto required = lat::estimate_storage(config);
    std::printf("%zu bytes per worker, %zu total\n",
                required.per_thread_bytes, required.total_bytes);
    if (!required.fits()) return 1;

    lat::Session session(config);
    if (!session.valid() || session.storage_bytes() != required.total_bytes) return 2;
    std::string name = "decode";
    const auto decode = session.register_label(name.c_str());
    if (!decode) return 3;
    name.clear();
    if (!session.start()) return 4;
    {
        auto scope = session.scope(decode, std::chrono::microseconds(50));
        // Decode one packet.
    }
    session.stop();
    return !session.save("decode.json");
}
```

`fits()` kapasitelerin geçerli ve toplamın `memory_limit` içinde olduğunu gösterir. Yetersiz bütçede `error` alanı `MemoryLimitExceeded` olur ve hesaplanabilen `total_bytes` gerekli bütçeyi verir. Aritmetik taşmada aynı hata ile boyutlar sıfır döner. Geçersiz kapasitede `InvalidConfig` döner. Tahmin `last_error()` değerini değiştirmez. Kurulumda bellek ayırma yine başarısız olabilir.

**Etiket ömrü.** Sabit dizeler için mevcut `scope("decode")` kullanımını sürdürebilirsin. Metin değişecek veya silinecekse önceden kaydet. Varsayılan kayıtçı için `lat::initialize(config)` sonrasında `auto decode = lat::register_label("decode");` kullan ve başarılıysa kayıt sırasında `LAT_SCOPE(decode);` ile ölç. `LAT_SCOPE_BUDGET` da aynı etiketi kabul eder.

- Havuz varsayılan olarak 0 bayttır. `label_bytes` oturum başına bir kez ayrılır. Her benzersiz C dizesi sonlandırıcı dahil yer kaplar. Örneğin `decode` 7 bayt kullanır. Aynı metni tekrar kaydetmek ek yer tüketmez.
- Etiketleri koordinatör üzerinden çalışanlar beklerken, ilk `start()` öncesinde veya `stop()` sonrasında kaydet. Duraklatma yeterli olmaz. Başarısız kayıtta etiket boş döner. `lat::last_error()` havuz doluysa `LabelCapacityExceeded`, ad boş veya null ise `InvalidConfig`, kayıtçı hazır değilse veya oturum açıksa `InvalidState` bildirir.
- Çalışanlar aynı etiketi paylaşabilir. Kapsam girişinde etiket havuzundaki metinler taranmaz. Etiketler `reset()` ve yeni yakalamalar boyunca korunur. Havuzun ömrü oturumla veya varsayılan kayıtçının yeniden başarılı şekilde kurulmasıyla sona erer. Eski, boş veya başka kayıtçıya ait bir etiketle açılan kapsam ölçüm üretmez.

## Oturum sınırları ve bellek

- Kontrol işlemlerini tek bir iş parçacığından çağır. `start()` yeni kayıt açar, gerekirse varsayılan ayarlarla başlatır ve önceki ölçümleri temizler. Kaydetmek istediğin sonuçları bir sonraki `start()` öncesinde dışa aktar.
- `pause()` ve `resume()` ölçümü geçici olarak durdurup sürdürür. `reset()` veriyi siler ve etkinlik durumunu korur. Sınırı geçen açık çağrılar geçersiz sayılır. Periyot ölçümü ilk yeni tikte tekrar başlar.
- `stop()` kaydı kapatır. Çalışanları bekleme noktasına getir veya birleştir. `initialize()`, `start()`, `reset()` ve `save()` sırasında kayıt alanlarına başka iş parçacığı erişmemeli. `save()` yalnızca duraklatılmış ya da kapalı kayıtta çalışır.
- Her çalışan kendi `set_thread_name()` çağrısını yapar. Adın en fazla 63 baytı kopyalanır. Son UTF-8 karakteri sığmazsa tamamı atlanır. Ödünç alınan kapsam ve metrik etiketleri adresle ayırt edilir. Aynı ölçüm için sabit adresli, kayıt dışa aktarılana kadar yaşayan bir dize kullan. Yeni çalışanlarla farklı bir havuz kurarken `stop()` ardından yeniden `initialize()` çağır. Ayrılan iş parçacığı yuvaları `reset()` ile geri verilmez.
- Varsayılan sınırlar 8 iş parçacığı, her birinde 128 fonksiyon veya bütçe çeşidi, 64 seviye ve 8192 olaydır. `memory_limit` önceden ayrılan kayıt dizilerini sınırlar. Kalibrasyon, ayırıcı ek yükü, uygulama ve dışa aktarma belleği bu sayıya dahil değildir. `profiler::storage_bytes()` dizi boyutlarını döndürür.
- `LAT_REALTIME_SAFE=ON` gerçek zamanlı bölümden önce kayıt belleğini hazırlar ve Mod B'nin eski otomatik kaydını kapatır. Önce `initialize()` çağır ve her çalışanı kaydet. Ölçüm sırasında kayıt yolu dinamik ayırma, mutex ve dosya erişimi kullanmaz. Saat ve CPU okumanın maliyetini hedefte doğrula. Donanımsal gerçek zaman garantisi vermez. Dosya yazma, sayaç kurma, kilit ve uygulamanın kendi bellek tahsisi gerçek zamanlı kayıt yolunun dışındadır.

## Raporu yorumla

Olay tamponunda ham ve düzeltilmiş kendi süreleri de saklanır. 64 bit Linux üzerinde olay başına 64 bayt, fonksiyon yuvası başına ek 16 bayt indeks alanı gerekir. LAT1 dosyasındaki olay biçimi değişmez. Özel bir `memory_limit` kullanıyorsan hedefte `initialize()` sonucunu ve `profiler::storage_bytes()` değerini kontrol et.

**Timing → Corrected** kayıt maliyeti düşülmüş süreleri, **Raw** ham süreleri gösterir. Seçim sıralamaları, çağrı ağacını ve grafik ağırlıklarını değiştirir. Süre bütçeleri düzeltilmiş örneklerle değerlendirilir. Tamponda saklanan örnekler dışa aktarımda, tampon dolduktan sonraki örnekler ise kayıt sırasında işlenir. Zaman çizelgesinde çubuğun konumu ve genişliği ham süreyi gösterir. Kırmızı renk her iki görünümde de düzeltilmiş sürenin bütçeyi aştığını belirtir. Düzeltilmiş süre içermeyen eski kayıtlarda renk ham süreye göre belirlenir. Periyot sapması, donanım sayaçları ve zaman çizelgesi bu seçimden etkilenmez.

Her seri için tamamlanan tüm çağrıların olayları saklandıysa dışa aktarma sırasında p50, p99 ve p99.9 sıralı örneklerden hesaplanır (nearest rank). Ham süreler, düzeltilmiş süreler ve periyot sapmaları için bu kural geçerlidir. JSON ve LAT1 üstverisinde ilgili seri `percentiles_exact: true` taşır. Olay tamponu yetmezse tüm çağrıları kapsayan histogram kullanılır ve bu alan `false` olur. `histogram_max_relative_error` değeri 0,125 ise histogram kova üst sınırının göreli hatası en fazla %12,5'tir. Dışa aktarma, iş parçacığı başına saklanan olay sayısıyla orantılı geçici bellek kullanır.

**Timeline** üzerinde bir çağrıyı seçerek zaman aralığını daralt. **10 longest captured calls** içindeki satırları açarak alt çağrıları gör. CPU filtresi giriş CPU'sunu kullanır. İşlemci kimliği bilinmiyorsa `—` görünür. Giriş ve çıkış CPU'su farklı olan çağrılar sayılır. Arada gidip gelen bir iş parçacığı tespit edilemeyebilir.

Üst çağrı 100 µs, doğrudan alt çağrı 60 µs sürdüyse üst çağrının kapsayıcı süresi 100 µs, kendine ait süre 40 µs olur. Flame graph bu 40 µs ile alt çağrının 60 µs değerini bir kez toplar. **Reverse call tree** yapraktan çağırana doğru ilerler. **Call graph** görünür çağıran ve çağrılan çiftlerini listeler. Gizlenmiş ya da kaydedilmemiş alt çağrıların süresi görünür üst çağrıda kalabilir. Eşzamanlı çalışan iş parçacıklarının toplam süresi duvar saati süresini aşabilir.

**Session totals** tüm kayıtlı histogramları gösterir. Ham süreler saat okuma maliyetini içerir. Bütçeyi aşan her tamamlanmış çağrı bir ihlaldir. Olay tamponu dolunca ilk olaylar korunur ve mevcut histogramlar güncellenmeye devam eder. Fonksiyon kapasitesi aşılırsa yeni etiket kaydedilemez. Her iki kayıp `dropped` alanına girer. `overflow` yığın taşmalarını, `incomplete` yarım olayları, `rejected` reddedilen kayıt girişimlerini gösterir. Böyle bir raporda en yavaş 10 listesi yakalanan olaylarla sınırlıdır. Kalite uyarısı saat maliyetine yakın medyanları ve p99.99 için 10.000'den az örnekli serileri işaretler. Bu eşik istatistiksel güven garantisi değildir.

`PeriodicMonitor` ardışık tikler arasındaki gerçek aralığı ve hedeften mutlak sapmayı tutar. Hedeften uzun her aralık bir kez sayılır. `lat::TrackedAllocator<T>` ile oluşturulan kapsayıcılar ayrılan ve geri verilen baytları raporlar. Bu değerler süreç belleğini veya sızıntıları doğrudan göstermez. `lat::ProfiledMutex` ilk `try_lock()` başarısızlıklarını ve kilit alma sürelerini toplar. `lat::CachePadded<T, 64>` ile alanları hizalayabilir, `lat::shares_cache_line<64>(&a, &b)` ile iki başlangıç adresini karşılaştırabilirsin. Satır boyutunu hedef işlemciye göre seç.

### Kayıp nedenleri ve kapasite

HTML raporundaki **Recording capacity** bölümü her iş parçacığı için kullanılan ve ayrılan olay, fonksiyon ve sayaç özeti sayılarını, ayrıca ulaşılan yığın derinliğini gösterir. Bu tablo tüm oturumu kapsar.

| Alan | Etki ve öneri |
|---|---|
| `event_buffer_overflows` | Zaman çizelgesinde yer kalmadı. Tamamlanan çağrı özete girer. `events_per_thread` değerini artır. |
| `function_table_overflows` | Yeni seri açılamadı. Bu çağrı hem zaman çizelgesinden hem özetten eksilir. `max_functions` değerini artır. |
| `stack_overflows` | İç içe kapsam derinliği sınırı aştı. `max_stack_depth` değerini artır. |
| `counter_scope_overflows` | Sayaç özeti için yer bulamayan seri sayısıdır. Süreler kaydedilir. `max_counter_scopes` değerini artır. |
| `incomplete_scopes` | Başlangıcı saklanan kapsamın geçerli bitişi yok. Duraklatma, kapanış ve istisna yollarını kontrol et. |
| `rejected_threads` | Oturum genelinde kapasite yüzünden reddedilen kayıt girişimi sayısıdır. Tekrar deneyen aynı çalışan birden fazla sayılabilir. `max_threads` değerini incele. |

JSON ve LAT1 üstverisinde `capacity` geçerli ayarları, `suggested` sonraki deneme için alt sınırları verir. Olay önerisi en yoğun iş parçacığındaki saklanan ve tampona sığmayan olayların toplamına dayanır. Sayaç havuzu için gözlenen seri sayısı kullanılır. İş parçacığı, fonksiyon ve yığın sınırında gerçek gereksinim bilinmediğinden ilk adım olarak bir yuva eklenir. `suggested.storage_bytes` yeni ayarlar için `lat::estimate_storage()` sonucudur. Bellek sınırını kontrol edip ölçümü yinele. Kayıtçı ayarları kendiliğinden değiştirmez.

Eski alanlar korunur. `dropped` olay ve fonksiyon taşmalarının toplamıdır. İkisi aynı anda doluysa yalnızca fonksiyon taşması sayılır. `overflow` ve `incomplete` sırasıyla yığın taşmasını ve yarım kapsamları gösterir. `rejected` kayıtsız çalışanlardan gelen reddedilmiş ölçümleri de içerir. Aynı kayıpları iki kez toplama.

## Kaynak satırları

`python3 tools/plot_profile.py session.lat -e ./app --source-root . -o source.html`
ile [kaynak panelini](source-correlation.md) etkinleştir. Her kayıt için aynı derlemenin
debug sembollerini ve kaynak kodunu kullan.

## Dışa aktarma ve karşılaştırma

```sh
python3 tools/plot_profile.py session.lat --kind json -o session.json
python3 tools/resolve_symbols.py session.json -e ./my_app -o resolved.json
python3 tools/plot_profile.py session.json --kind perfetto -o perfetto.json
python3 tools/plot_profile.py session.lat --kind folded --thread MarketData -o after.folded
python3 tools/plot_profile.py session.lat --kind folded --reverse -o reverse.folded
python3 tools/plot_profile.py before.folded after.folded --kind diff-flame -o comparison.html
```

`.lat` biçiminde `LAT1` imzası, 8 baytlık little-endian JSON üstveri uzunluğu, UTF-8 üstveri ve sabit boyutlu olaylar bulunur. Python `struct` biçimi `<IIQQIiiQ` sırasıyla iş parçacığı, fonksiyon yuvası, başlangıç ve süre (ns), derinlik, giriş ve çıkış CPU'su ile metrik değerini tutar. Ham adresleri çözmek için [sembol aracına](../tools/resolve_symbols.py) JSON ve aynı derlemenin hata ayıklama bilgili dosyasını ver. Perfetto çıktısı Chrome trace olayları kullanır. Fark grafiğinde kırmızı artış, mavi azalış, gri yaklaşık sabit değer demektir. Toplam süreleri farklı koşularda normalize edilmiş payı, eşit iş yükünde mutlak zamanı incele.

## Tekrarlı ölçüm ve CI

```sh
python3 tools/check_regression.py --baseline b1.json b2.json b3.json \
  --candidate c1.json c2.json c3.json --metric p99 --max-regression 5 \
  --tolerance-ns 20 -o comparison.json
```

Klasik profil, benchmark ve oturum kayıtları kabul edilir. Her seri için koşuların seçilen metriği üzerinden aritmetik ortalama, örnek standart sapması ve yaklaşık %95 Student t güven aralığı hesaplanır. Koşular bağımsız ve karşılaştırılabilir olmalı. Tek koşuda sapma ve aralık boştur. Karar sınırı referans ortalamasının %105'i artı 20 ns olur. Aralık karar eşiği olarak kullanılmaz. Eksik seri veya regresyon çıkış kodu 1 üretir. `--strict` adayda kayıt kaybı ya da bütçe ihlalini de hata kabul eder. Geçersiz girdi ve katı kontrol hataları kod 2 döndürür.

Oturumlarda `p50` ve `p99` karşılaştırması, örnekleri eksik bir seri için kod 2 ile durur. Bu durumda `events_per_thread` değerini artırıp yeniden kaydet veya `mean` ya da `max` seç. Eski oturumlarda araç tam olay dizisinden yüzdelikleri yeniden hesaplar.

Süre karşılaştırması donanım sayaçlarını atlar. Yalnızca sayaç içeren kayıtta bir süre metriği seçersen araç kod 2 döndürür. Her koşuda pencere başına ham sayaç ortalamasını (`value / calls`) karşılaştırmak için aynı iş yükünü ve eşdeğer ölçüm pencerelerini kullan. Sonuç alanları `mean_count`, `stddev_count`, `ci95_count` ve `threshold_count` olur. Bu modda `--tolerance-ns` kullanma.

```sh
python3 tools/check_regression.py --baseline before.lat --candidate after.lat \
  --metric counter-mean --max-regression 5
```

Klasik Mod B JSON çıktısında `rejected` kayıt alanı bulamayan iş parçacıklarını, `dropped` kaydedilemeyen çağrıları, `dropped_stacks` tablo dolduğunda kaydedilemeyen çağrı yollarını sayar. Kalibrasyon kendi tablolarını kullanır. `--strict` adayda bu sayaçlardan biri sıfırdan büyükse karşılaştırmayı reddeder. Eski dosyalarda bulunmayan sayaçlardan kayıp tespit edilemez. Karşılaştırma grafiklerinde sıfıra bölme gerektiren oranlar `N/A` ile gösterilir. İki süre de sıfır olduğunda `Both 0 ns` yazılır.

### Ölçüm kalitesi eşikleri

```sh
python3 tools/check_regression.py --baseline before.json --candidate after.json \
  --metric p99 --strict --min-samples 10000 --max-discard-ratio 0.01 \
  --max-clock-overhead 0.20 --max-calibration-spread 0.5
```

Bu örnek `Bench` JSON çıktısı içindir. Dört sınır birbirinden bağımsızdır. Açıkça verilen sınırlar hem referans hem aday tarafında her dosya ve seriye ortalama alınmadan önce uygulanır. Eşiğe eşit ölçümler kabul edilir. İstenen alan eksikse veya sınır aşılırsa araç karşılaştırmayı durdurur, dosya ve seri adını bildirir ve 2 döndürür. Süre regresyonu için çıkış kodu 1’dir.

| Seçenek | Anlamı |
|---|---|
| `--min-samples 10000` | En az 10.000 tutulmuş örnek. Toplu ölçümde bir grup tek örnektir. Oturum ve klasik profillerde `calls` kullanılır. |
| `--max-discard-ratio 0.01` | Atılan örnek / denenen örnek oranı en fazla %1. |
| `--max-clock-overhead 0.20` | Tahmini saat okuma payı en fazla %20. |
| `--max-calibration-spread 0.5` | Kalibrasyon yayılımı en fazla %0,5. Kalibrasyon gerektirmeyen bir saat için bu seçeneği çıkar. |

`--strict`, kalite bilgisi taşıyan aday benchmark’ta varsayılan olarak atılmış örnek kabul etmez. `--max-discard-ratio` verirsen bu sınır geçerli olur. Eski dosyalarda `quality` yoksa açıkça istenmeyen alanlar aranmaz. Katı mod ayrıca aday oturumdaki sayaç havuzu taşmalarını reddeder.

## Canlı ve uzak inceleme

```sh
python3 tools/serve_profile.py session.lat --port 8765
# On the viewer machine
ssh -N -L 8765:127.0.0.1:8765 user@host
```

[Paneli aç](http://127.0.0.1:8765/). Sunucu yalnızca yerel bağlantıları kabul eder. Güvenilir kayıt dosyalarını kullan. Her yeni oturumu geçici bir `.lat` dosyasına kaydet ve tamamlandıktan sonra aynı dizindeki `session.lat` dosyasını atomik olarak değiştir. Panel üç saniyede bir kontrol eder. Geçersiz güncellemede son geçerli raporu tutar. VxWorks üzerinde Python yoksa dosyayı analiz bilgisayarına taşı ve paneli orada çalıştır. Ölçüm iş parçacığından ağ trafiği üretilmez.

## Donanım sayaçları

```cpp
lat::HardwareCounter counter(lat::Counter::cycles);
if (counter.start()) {
    run_workload();
    auto value = counter.stop();
    if (value.valid) value.record("cycles");
}
```

Sayaç penceresini aynı iş parçacığında başlatıp bitir. `record` açık oturuma ham toplamı ekler. Çevrim sayısını doğrudan gecikmeye dönüştürme.

- Linux [perf_event_open](https://man7.org/linux/man-pages/man2/perf_event_open.2.html) ile kullanıcı alanında `cycles`, `instructions`, `cache_misses` ve `branch_misses` sunar. Destek ve izinler sisteme bağlıdır. `running_ns` değeri `enabled_ns` değerinden küçükse sayaç zamanın bir bölümünde çalışmıştır. Otomatik ölçekleme yapılmaz.
- Windows [QueryThreadCycleTime](https://learn.microsoft.com/en-us/windows/win32/api/realtimeapiset/nf-realtimeapiset-querythreadcycletime) üzerinden yalnızca iş parçacığı çevrimlerini okur.
- VxWorks için `lat::HardwareCounter counter(event, read_board_counter)` kullan. BSP aracılığıyla `bool read_board_counter(lat::Counter, std::uint64_t&) noexcept` fonksiyonunu sağla. Taşmaları genişletilmiş, artan sayacı döndür. Erişim yoksa `false` döndür. Kart adaptörü verilmediğinde yerleşik sayaç başlatılmaz.

### Kapsam süresi ve donanım sayaçları

`lat::trace` ile bağla. Varsayılan kayıtçıda `lat::CounterScope scope("ProcessPacket", {lat::Counter::cycles});` kullanabilirsin. Bağımsız kayıt için ilk parametreye oturumu ver.

```cpp
#include <lat/lat.hpp>

int main() {
    lat::Config config;
    config.max_threads = 1;
    config.max_counter_scopes = 2;
    lat::Session session(config);
    if (!session.valid() || !session.start()) return 1;
    std::uint64_t value = 1;
    for (int i = 0; i < 20; ++i) {
        lat::CounterScope scope(session, "ProcessPacket",
                                {lat::Counter::cycles, lat::Counter::instructions,
                                 lat::Counter::cache_misses, lat::Counter::branch_misses});
        for (int j = 0; j < 10000; ++j) {
            value = (value ^ (value >> 29)) * 6364136223846793005ULL;
            lat::do_not_optimize(value);
        }
    }
    session.stop();
    return !(session.save("packet.lat") && session.save("packet.json"));
}
```

`python3 tools/plot_profile.py packet.lat -o packet.html` ile **Scope counters** tablosunu aç. Sonuçlar iş parçacığı ve kapsam serisi başına toplanır. Süre tüm tamamlanan çağrıları içerir. Her sayaç için ham toplam, geçerli pencere sayısı (`windows`), eksik okuma sayısı (`unavailable`) ve geçerli pencere başına ortalama gösterilir. Okunamayan sayaç ile ölçülen sıfır ayrılır. `ipc` yalnızca iki sayacı da geçerli ve çevrimi sıfırdan büyük olan `ipc_windows` pencerelerinin toplam komut sayısının toplam çevrim sayısına oranıdır.

Linux’ta açılabilen sayaçlar aynı perf grubunda başlatılıp durdurulur. `enabled_ns` ve `running_ns` mevcutsa kayıtlı pencereler üzerinden toplanır. **Coverage** çalışılan sürenin etkin süreye oranıdır. Ham değerler ölçeklenmez. `CounterValue::record()` ile ayrı kaydedilen sayaçların zaman bilgileri de dışa aktarılır. `counter-mean` bağımsız sayaçları karşılaştırır. `counter_scope` süre serisi olarak karşılaştırılır.

Kapsam aynı iş parçacığında kapanmalı ve adı dışa aktarma bitene kadar yaşamalı. Sayaç başlatma ve okuma işlemleri ölçülen kapsam süresinin dışındadır. Sayaç penceresi zaman damgalarını ve kayıt işlemlerinin bir kısmını da içerir. Üst kapsam bu maliyeti görebilir. Çok kısa işleri bir grup halinde ölç. Standart kapsamlar donanım sayacı açmaz.

`max_counter_scopes` çalışan başına farklı sayaç serilerini sınırlar. Varsayılan değer 8’dir ve en fazla `max_functions` kadar yer ayrılır. Sıfır verirsen sayaç özeti havuzu ayrılmaz. Dar bellek sınırlarında yeni tahmini kontrol et. Kütüphane ve uygulamayı aynı ayarlarla birlikte derle.

Windows yerleşik olarak yalnızca çevrimleri destekler. İzin veya donanım yoksa süre yine kaydedilir. İsteğe bağlı son parametre olarak `HardwareCounter::Reader` türünde monoton bir kart okuyucusu verebilirsin. `LAT_REALTIME_SAFE` derlemesinde `CounterScope` yerleşik sistem sayaçlarını açmaz. Bu modda sayaç için gerçek zaman koşullarını sağlayan bir okuyucu ver.

## Örnekleme

```sh
# Linux
python3 tools/sample_profile.py --hz 997 -o sampled.html --record ./my_app
python3 tools/sample_profile.py --perf perf-script.txt --hz 997 -o sampled.folded
# Windows
python tools/sample_profile.py -o capture.etl --wpr my_app.exe
python tools/sample_profile.py --csv stacks.csv --hz 1000 -o sampled.html
# Board samples
python3 tools/sample_profile.py --csv board.csv --hz 500 --binary app.elf -o sampled.svg
```

Linux [perf record](https://man7.org/linux/man-pages/man1/perf-record.1.html) çağrı yığınının çözülebilmesi için `-g -fno-omit-frame-pointer` ile derle. Windows [WPR](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options) komutu benzersiz oturum adıyla **sistem genelinde** CPU kaydı alır. ETL başka süreçler hakkında bilgi içerebilir. WPA'da ilgilendiğin süreci filtrele ve her yığın için bir satır içeren UTF-8 CSV hazırla. `Stack` sütununda kökten yaprağa noktalı virgülle ayrılmış isimler olmalı. `Count` ve `CPU` isteğe bağlıdır. Farklı biçimler için `--separator` ve `--leaf-first` kullan. Frekansı gerçek kayıt ayarıyla eşleştir. Grafikteki süre, örnek sayısının nominal frekansa bölümüdür.

VxWorks zamanlayıcı veya PMU geri çağrısını kartın BSP'si kurar. Her bağımsız üretici için önceden bir `static lat::SampleBuffer<4096, 16> samples;` oluştur. Enstrümantasyonsuz geri çağrıda kesilen bağlamın adresini `samples.record_pc(pc, cpu)` ile veya adres dizisini `samples.record(frames, depth, cpu)` ile aktar. Aynı tampona eşzamanlı yazma. Kaynağı durdurduktan sonra `dropped()` ve `truncated()` değerlerini kontrol et, ardından `samples.save_csv("board.csv")` çağır. Tampon kesme kaynağını kurmaz ve yığını kendi başına çözmez.
