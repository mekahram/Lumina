# Kurulum ve Başka CMake Projelerine Entegrasyon

`lat`, üç standart yöntemle harici CMake projelerine bağlanabilir ve tüm yöntemlerde aynı hedef isimlerini (`lat::lat`, `lat::instrument`, `lat::trace`) sunar.

---

## 1. `cmake --install` + `find_package(lat CONFIG REQUIRED)` (Önerilen)

### Kurulum
```sh
cmake -S . -B build-install \
  -DLAT_BUILD_EXAMPLES=OFF \
  -DLAT_BUILD_TESTS=OFF
cmake --build build-install -j
cmake --install build-install --prefix ~/.local
```
Sistem geneline kurmak için `--prefix` vermeden `sudo cmake --install build-install` kullanabilirsin.

Kurulum ağacı tamamen taşınabilirdir (*relocatable*):
```text
<prefix>/
  include/lat/*.hpp
  lib/liblat_trace.a               # LAT_BUILD_TRACE=ON ise
  lib/liblat_instrument.a          # LAT_BUILD_INSTRUMENT=ON ise
  lib/cmake/lat/
    latConfig.cmake
    latConfigVersion.cmake
    latInstrumentation.cmake
    latReportFilter.cpp.in
    latTargets.cmake
  share/lat/tools/
    plot_profile.py
    resolve_symbols.py
    source_correlation.py
    source_view.js
    html_report.py
    flamegraph.py
    trace_report.py
    trace.html
    check_regression.py
    sample_profile.py
    serve_profile.py
```

### Harici Projede Kullanım
```cmake
cmake_minimum_required(VERSION 3.16)
project(uygulamam CXX)

find_package(lat 0.1 CONFIG REQUIRED)

# Mod A (LAT_SCOPE, Bench, TimeSeries, run_at_rate):
add_executable(app main.cpp)
target_link_libraries(app PRIVATE lat::lat)   # C++17 ve Threads otomatik eklenir

# Klasik Mod B. LAT_DISABLE, kaynak dosyadaki elle işaretlemeleri kapatır.
if(COMMAND lat_enable_instrumentation)
  add_executable(app_instr main.cpp)
  target_compile_definitions(app_instr PRIVATE LAT_DISABLE)
  target_link_libraries(app_instr PRIVATE lat::lat)
  lat_enable_instrumentation(app_instr)
endif()

# Oturumlu Mod B. session.cpp içinde profiler::start/stop/save çağrılarını kullan.
if(COMMAND lat_enable_instrumentation AND TARGET lat::trace AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/session.cpp")
  add_executable(app_session session.cpp)
  lat_enable_instrumentation(app_session EXCLUDE_STDLIB ON)
  target_link_libraries(app_session PRIVATE lat::trace)
endif()
```

Derleme:
```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=~/.local
cmake --build build -j
```

Mod B zorunluysa `find_package(lat 0.1 CONFIG REQUIRED COMPONENTS instrument)` kullan. İsteğe bağlı kullanımda `OPTIONAL_COMPONENTS instrument` ile `lat_instrument_FOUND` değerini kontrol edebilirsin.

> `find_package(lat)` ayrıca `LAT_INCLUDE_DIR` ve `LAT_TOOLS_DIR` değişkenlerini tanımlar; kurulu görselleştirme betiklerini doğrudan `${LAT_TOOLS_DIR}/plot_profile.py` üzerinden çağırabilirsin.

---

Oturumlu Mod B uygulamasında `find_package(lat CONFIG REQUIRED COMPONENTS instrument trace)`
iki bileşenin de kurulu olmasını ister. [Çalışan örnek](../examples/mode_b/CMakeLists.txt)
yalnızca iş yükünü derleyen statik hedefe kanca ekler. [README](../README.md#mod-b-ile-hızlı-başlangıç)
raporların nasıl üretildiğini gösterir.

## 2. `FetchContent` ile (Kurulum Gerektirmez)

```cmake
include(FetchContent)
FetchContent_Declare(
  lat
  GIT_REPOSITORY https://github.com/mekahram/Lumina.git
  GIT_TAG cadf5c4c139364feadefd5a4f65807e4a2b3a248  # Kaynak kod eşleştirmesini içeren sürüm
)
FetchContent_MakeAvailable(lat)

target_link_libraries(app PRIVATE lat::lat)
```
Alt proje olarak dahil edildiğinde `LAT_BUILD_EXAMPLES`, `LAT_BUILD_TESTS` ve `LAT_INSTALL` otomatik olarak `OFF` olur; projenin derlemesine yalnızca `lat::lat` (ve etkinse `lat::instrument` ile `lat::trace`) eklenir.

---

## 3. `add_subdirectory` ile Yerel Monorepo Kullanımı

```cmake
add_subdirectory(third_party/Lumina)
target_link_libraries(app PRIVATE lat::lat)
```

---

## 4. CMake Seçenekleri

| Seçenek | Varsayılan | Açıklama |
|---|---|---|
| `LAT_BUILD_INSTRUMENT` | `<dlfcn.h>` veya `<symLib.h>` varsa `ON`, yoksa `OFF` | Mod B (`lat::instrument`) statik kütüphanesini derle |
| `LAT_BUILD_TRACE` | İlk yapılandırmada `LAT_BUILD_INSTRUMENT` değeri | Oturum kaydı ve metrikler için `lat::trace` hedefini derler |
| `LAT_INSTRUMENT_MAX_THREADS` | `0` | Klasik Mod B kayıt alanı sayısını sınırlar. Sıfır, gerektiğinde yeni alan açar. Biten iş parçacığının alanı tekrar kullanılabilir. |
| `LAT_REALTIME_SAFE` | `OFF` | Oturum kaydını etkinleştirir, çalışanların kaydını zorunlu tutar ve klasik Mod B kancalarını oturum dışında devre dışı bırakır |
| `LAT_INSTRUMENT_EXCLUDE_STDLIB` | Derleyici dosya dışlamayı destekliyorsa `ON`, aksi halde `OFF` | Standart kütüphanenin Mod B ölçüm maliyetini azalt ve rapordan gizle |
| `LAT_INSTRUMENT_CLANG_STDLIB_WRAPPERS` | `ON` | Clang'da `EXCLUDE_STDLIB ON` seçilen hedefler için ara başlıklar üret |
| `LAT_INSTRUMENT_EXCLUDE_FILES` | Boş | Derleyicinin dışlayacağı ek dosya yolu parçaları (CMake listesi) |
| `LAT_BUILD_EXAMPLES` | Ana proje ise `ON`, alt proje ise `OFF` | `examples/` demolarını derle |
| `LAT_BUILD_TESTS` | Ana proje ise `ON`, alt proje ise `OFF` | `tests/` ve `ctest` hedeflerini ekle |
| `LAT_INSTALL` | Ana proje ise `ON`, alt proje ise `OFF` | `cmake --install` hedeflerini üret |

### Mod B filtreleri

`find_package`, `FetchContent` ve `add_subdirectory` ile Mod B etkinse
`latInstrumentation.cmake` otomatik yüklenir. Uygulamanın veya kütüphanenin
CMake dosyasında her hedef için yardımcı fonksiyonu bir kez çağır.

```cmake
find_package(lat CONFIG REQUIRED COMPONENTS instrument)
add_executable(app main.cpp)
lat_enable_instrumentation(app EXCLUDE_STDLIB ON)
```

Yalnızca kendi statik kütüphanendeki kodu ölçmek için çağrıyı o hedefe uygula.
Uygulama bu kütüphaneyi CMake hedefi üzerinden bağladığında ölçüm desteği de gelir.

```cmake
add_library(engine STATIC engine.cpp)
lat_enable_instrumentation(engine EXCLUDE_STDLIB ON)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE engine)
```

`EXCLUDE_STDLIB OFF` ile standart kütüphaneyi tekrar dahil edebilirsin.
Hedefte bu parametreyi belirtmezsen uygulamayı yapılandırırken verdiğin
`-DLAT_INSTRUMENT_EXCLUDE_STDLIB=ON` veya `OFF` değeri kullanılır.

#### Namespace filtreleri

```cmake
set(extra_files)
if(LAT_CAN_EXCLUDE_INSTRUMENT_FILES)
  set(extra_files EXCLUDE_FILES "/third_party/" "/generated/")
endif()
lat_enable_instrumentation(my_app
  EXCLUDE_STDLIB ON
  ${extra_files}
  EXCLUDE_NAMESPACES boost Eigen fmt engine::detail
  INCLUDE_NAMESPACES trading engine
)
```

`INCLUDE_NAMESPACES` verilirse yalnızca listedeki C++ kapsamları ve alt kapsamları
rapora girer. `engine` kuralı `engine::run` ile eşleşir, `engine_extra::run` ile
eşleşmez. `EXCLUDE_NAMESPACES` önceliklidir. Örnekte `engine::detail` gizlenir.
Her iki liste de isteğe bağlıdır ve adlar büyük/küçük harfe duyarlıdır.

Kurallar rapor oluşturulurken çözülen fonksiyon adlarına uygulanır. Kancaların
maliyeti devam eder. Aynı rapora yazan hedeflerin listeleri birleştirilir.
Dahil etme listesi varsa `main`, global fonksiyonlar ve çözülemeyen adresler
gösterilmez. Dosyaya yazılmayan fonksiyonlar HTML'de geri açılamaz. Görünümü
sonradan değiştirmek için ayrıntılı bir kayıt alıp [HTML filtrelerini](visualization.md)
kullanabilirsin.

#### Dosya ve standart kütüphane filtreleri

**GCC** destekliyorsa Lumina, `-finstrument-functions-exclude-file-list` ile
kendi başlıklarını ve filtre açıkken yolunda `/c++/` geçen başlıkları dışlar.
Bu dosyalardaki fonksiyonlara ölçüm kancası eklenmez. Özel bir dizindeki
standart kütüphane veya başka bir bağımlılık için yukarıdaki çağrıyı şöyle genişletebilirsin.

```cmake
if(LAT_CAN_EXCLUDE_INSTRUMENT_FILES)
  lat_enable_instrumentation(app EXCLUDE_STDLIB ON
    EXCLUDE_FILES "/third_party/foo/" "generated.cpp")
else()
  lat_enable_instrumentation(app EXCLUDE_STDLIB ON)
endif()
```

[GCC dosya eşleştirmesi](https://gcc.gnu.org/onlinedocs/gcc/Instrumentation-Options.html)
dosya adında veya yolunda verilen metni arar. Joker karakter kullanma.
Proje genelinde `-DLAT_INSTRUMENT_EXCLUDE_FILES="/third_party/foo/;generated.cpp"`
verebilirsin. Hedefteki ek yollar bu listeye eklenir. Yollar virgül içeremez.

**Clang ve Apple Clang** ile `EXCLUDE_STDLIB ON` seçtiğinde CMake, derleyicinin
standart C++ başlık dizinini bulur ve derleme dizininde ara başlıklar oluşturur.
Örneğin `#include <vector>` yazdığında ara başlık, gerçek başlığı
`#include_next` ile yüklerken Clang'ın `no_instrument_function` özniteliğini
uygular. Yalnızca ilgili hedefin C++ derlemesi bu dizini kullanır. Kaynak kodunu
ve SDK dosyalarını değiştirmen gerekmez.

Derleyicinin otomatik ürettiği bazı fonksiyonlarda veya daha önce derlenmiş
başlıklarda kancalar kalabilir. Kalan ve adı çözülebilen `std::` fonksiyonları
aynı raporu paylaşan tüm hedeflerde tablodan, CSV/JSON çıktılarından ve Flame
Graph'tan çıkarılır. Parametresi `std::array` olan uygulama fonksiyonu görünür kalır.
Raporda gizlenen kancaların çalışma maliyeti sürer.

CMake ilgili başlık dizinini bulamazsa veya derleyici gerekli pragma'yı
desteklemezse yalnızca rapor filtresi uygulanır. Paylaşılan bir PCH, C++ modülü
veya özel bir SDK ile uyumsuzluk yaşarsan `EXCLUDE_STDLIB ON` ayarını koruyup
`-DLAT_INSTRUMENT_CLANG_STDLIB_WRAPPERS=OFF` ile aynı davranışı seçebilirsin.

Desteklenmeyen derleyicide `EXCLUDE_FILES` yapılandırma hatası verir.
Bu durumda ayrı derlenebilen bağımlılıkları ölçüm uygulanmayan bir hedefte tutabilirsin.

Her iki yöntemde de gizlenen fonksiyon çalışır. Çağıranın kapsayıcı süresi bu işi
içerir. Flame Graph'ta gizlenen fonksiyonun kendi süresi en yakın görünür
çağırana yazılır. Görünür bir üst çağrı yoksa o süre grafiğe eklenmez.

---

### Çevrimdışı sembol çözümleme

Fonksiyon adlarını ve adresleri kaynak dosyasıyla eşleştirmek için
[kaynak eşleştirme kılavuzuna](source-correlation.md) bak. `--source-root` verilirse
rapor ilgili satırların bir kopyasını içerir.

Mod B'de çalışma sırasında adı bulunamayan fonksiyonları sonradan çözmek için
`tools/resolve_symbols.py` kullan. Kurulu paket aynı dosyayı `${LAT_TOOLS_DIR}`
içinde sunar. Programı `-g` ile veya CMake'de `RelWithDebInfo` ile derle.
Ölçümü aldığın derlemenin sembolleri korunmuş kopyasını sakla. Yeniden derleme
adresleri değiştirebilir.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target profile_demo_instr
LAT_OUTPUT=profil.json ./build/profile_demo_instr
python3 tools/resolve_symbols.py profil.json -e ./build/profile_demo_instr
python3 tools/plot_profile.py profil.resolved.json -o report.html
```

Betik klasik `entries[].name` alanlarını ve oturumlarda `threads[].entries[]`
içindeki fonksiyon ve örnek adreslerini toplu olarak çözer. İkili oturum dosyasını
önce `python3 tools/plot_profile.py session.lat --kind json -o session.json` ile dönüştür. Bulduğu fonksiyonun
adını `name`, eski etiketi `raw_name`, varsa kaynak konumunu `source` alanına yazar.
Ölçümleri ve çözülemeyen kayıtları korur. `-o` ile farklı bir çıktı adı seçebilirsin.
Girdi dosyasının ve programın üzerine yazmayı reddeder.

| Girdideki ad | Adresin anlamı | Ayar |
|---|---|---|
| `?? +0x1a40` | Modül başlangıcına göre ofset | ELF için bağlantı adresi otomatik bulunur. Gerekiyorsa `--image-base` ile belirt. |
| `?? 0x80101a40` | Mutlak adres | Adresler yükleme sırasında değiştiyse `--load-base` ile ölçüm sırasındaki modül başlangıcını ver. |

Örneğin VxWorks hedefinde modül `0x80100000` adresine yüklendiyse ve bağlantı
adresi sıfırsa aşağıdaki komutu geliştirme bilgisayarında çalıştırabilirsin.

```sh
python3 tools/resolve_symbols.py target.json -e ./task.elf --tool llvm-addr2line \
  --load-base 0x80100000 --image-base 0x0 -o target.resolved.json
```

`--tool` ile hedef işlemciyi destekleyen GNU veya LLVM aracının tam yolunu da
verebilirsin. macOS'ta Mach-O için otomatik olarak `atos` seçilir.
[Lark](https://lark-parser.readthedocs.io/en/stable/) kuruluysa adres etiketlerini
ayrıştırır. Kurulu değilse Python'un yerleşik düzenli ifade desteği kullanılır.
`--parser lark` veya `--parser regex` ile seçimi sabitleyebilirsin.

**Sınır** — Mevcut JSON ham adresin hangi modüle ait olduğunu kaydetmez.
Betik tüm adreslerin tek bir binary'ye ait olduğunu varsayar. Farklı modüllerin
ofsetleri çakışabilir. Farklı bölümleri bağımsız yüklenen DKM dosyalarında da
tek bir yükleme adresi yanlış eşleşmelere yol açabilir.

---

## CPU rezervasyonu

[Rezervasyon API’si](../include/lat/cpu_reservation.hpp) `<lat/lat.hpp>` içinde hazırdır. Aynı programda bir defada bir mantıksal CPU ayrılabilir. Tekrar istekler, geçersiz CPU kimlikleri ve desteklenmeyen platformlar `false` döndürür. Sabitleme ve rezervasyonun ömürleri ayrıdır. Erken bırakma, thread’in önceki affinity maskesini geri yüklemez.

### VxWorks SMP

`CMAKE_SYSTEM_NAME=VxWorks` ile CMake, çekirdek başlıklarında `vxCpuEnabledGet`, `vxCpuReservedGet`, `vxCpuReserve` ve `vxCpuUnreserve` kullanan adaptörü derlemeyi dener. `LAT_HAS_VX_RESERVATION` başarılıysa `lat::lat` hedefi `LAT_VXWORKS_CPU_RESERVATION=1` tanımını iletir. Hedef imajda ilgili sembollerin bulunmasını ayrıca doğrula. SDK veya hedef türünü değiştirirsen yeni bir CMake derleme dizini kullan. RTP ve uyumsuz SDK’larda mevcut affinity desteği ayrı çalışır.

```cpp
int measurement_task() {
    lat::ScopedCpuReservation cpu(3);
    if (!cpu.valid() || !lat::pin_to_cpu(3)) return ERROR;
    // Ölçümden önce gerekli diğer görevleri başlat, dönüşten önce tamamla.
    return OK;
}
```

Görevden normal dönüşte yerel nesne rezervasyonu bırakır. DKM’de görev dönüşü modülün statik nesnelerini sonlandırmayabilir. Bu nedenle görev ömrü için yukarıdaki RAII biçimini kullan. Aynı CPU’ya açıkça bağlanan diğer görevler ve donanım kesmeleri çalışmaya devam edebilir. Yönetimi başka bileşenlerle eşzamanlı değiştirme.

### Linux

[Çekirdek izolasyonu](https://docs.kernel.org/admin-guide/cpu-isolation.html) için [cgroup v2 cpuset](https://docs.kernel.org/admin-guide/cgroup-v2.html) kullanılır. Yönetici uygulama için ayrı bir yaprak cgroup hazırlamalı ve süreci **başlatmadan önce** bu gruba yerleştirmelidir. Örneğin CPU 3 için aşağıdaki koşulları sağla.

- `LAT_CPUSET_DIR` grubun mutlak yoludur. Örnek değer `/sys/fs/cgroup/bench/worker`.
- `cpuset.cpus` ve `cpuset.cpus.effective` yalnızca `3` içermelidir. `cgroup.procs` yalnızca uygulamanın PID’sini içermelidir. Alt grup olmamalıdır.
- `cpuset.cpus.partition` başlangıçta `member` olmalıdır. Üst grup ve izinler geçerli bir `isolated` bölümü oluşturmaya uygun olmalıdır. Yalnızca yönetimini bu uygulamaya bıraktığın grubu kullan.

Lumina süreçleri taşımaz veya CPU maskelerini yeniden yapılandırmaz. Bölümü kilitleyip `isolated` durumuna geçirir ve sonucu okur. Normal çıkışta önceki `member` durumuna döndürür. Sistemin önceden ayırdığı bölümü devralmaz. İzolasyon grubun bütün iş parçacıklarına uygulanır. Arka plan işlerini ayrı süreçte ve grubun dışında çalıştır. Önceden izole edilmiş bir grupta yalnızca `pin_to_cpu` kullanabilirsin. `available_cpus()` çağıran thread’in affinity maskesini ve sistemin bildirdiği izole CPU listelerini dikkate alır.

### Diğer platformlar ve kapanış

Windows 10+ hedef SDK’larında [CPU Sets](https://learn.microsoft.com/en-us/windows/win32/procthread/cpu-sets) bilgisi okunabiliyorsa listeler sistemin bildirdiği tahsisleri gösterir. Lumina Windows ve macOS’ta sistem rezervasyonu oluşturmaz. Bu platformlarda `supports_cpu_reservation()` ve ayırma işlemleri `false` döndürür.

`reserve_cpu` ve `reserve_and_pin_cpu` ile alınan rezervasyonun temizliği normal C++ kapanışında çalışır. `SIGKILL`, `_Exit`, zorunlu görev silme veya çökme halinde temizleme garantisi yoktur. Bırakma sonucunu kontrol etmek istiyorsan kapanıştan önce `unreserve_cpu(id)` veya kapsam nesnesinde `release()` çağır. Bu işlemleri gerçek zamanlı ölçüm döngüsünün dışında yap.

## 5. VxWorks 7 Entegrasyon Notları (RTP & DKM)

### Salt Header-Only Kurulum (Önerilen Başlangıç)
```sh
cmake -S . -B build-vx \
  -DCMAKE_TOOLCHAIN_FILE=/path/to/vxworks-toolchain.cmake \
  -DLAT_BUILD_INSTRUMENT=OFF \
  -DLAT_BUILD_EXAMPLES=OFF \
  -DLAT_BUILD_TESTS=OFF
cmake --install build-vx --prefix /path/to/vx-sysroot
```

### Platform Davranışı
- **CPU Pinning (`cpu.hpp`):**
  - SMP VxWorks 7 (`_WRS_CONFIG_SMP` + `<cpuset.h>`) üzerinde `lat::pin_to_cpu(core)` otomatik olarak `taskCpuAffinitySet(taskIdSelf(), set)` çağırır.
  - SMP DKM (`_WRS_KERNEL` + `<vxCpuLib.h>`) üzerinde `lat::current_cpu()` `vxCpuIndexGet()` döner.
  - RTP'de `LAT_PIN_CPU=current` yerine sayısal CPU kullan. Ortam değişkenlerinin
    bulunmadığı hedeflerde task girişinde `if (!lat::pin_to_cpu(2)) return ERROR;`
    gibi bir kontrolü kalibrasyondan önce yap. [CPU sabitleme](architecture.md#cpu-sabitleme)
    ayarı task çalıştığı sürece geçerlidir.
- **Mod B (`src/instrument.cpp` ve `src/symbols.cpp`):**
  - Araç zinciri `CMAKE_SYSTEM_NAME` değerini `VxWorks` olarak ayarladığında `lat::instrument`, `CMAKE_DL_LIBS` içindeki kütüphaneleri uygulamaya veya kurulu CMake paketine eklemez.
  - DKM'de `<symLib.h>` + `<sysSymTbl.h>` algılanır ve `symFind(sysSymTbl, &desc)` ile sembol isimleri çözülür.
  - Dinamik RTP'de `<dlfcn.h>` (`dladdr`), statik RTP / sembolsüz hedeflerde ham adres (`?? 0x...`) basılır ve [çevrimdışı çözülebilir](#çevrimdışı-sembol-çözümleme).
- **Saat ve RTOS Notu:**
  - ARM64 RTP'de EL0 kullanıcı erişimi (`CNTKCTL_EL1`) kapalıysa `-DLAT_FORCE_CHRONO` ile `std::chrono::steady_clock` arka ucu zorlanabilir.
  - Yüksek öncelikli gerçek zamanlı task'larda `calibrate()` ve `run_at_rate()` içindeki busy-wait döngülerinin alt öncelikli sistem/watchdog task'larını aç bırakmaması için ölçümü uygun öncelikli bir test task'ında çalıştırın.
