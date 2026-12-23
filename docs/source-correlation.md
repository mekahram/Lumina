# Mod B ölçümlerini kaynak kodla eşleştirme

Lumina, ölçüm tamamlandıktan sonra fonksiyonun adı veya adresi üzerinden hata ayıklama bilgilerini okur. Bu adım C++ kancalarına ek iş yüklemez. Çıktı, iş parçacığına göre süreleri ve ilgili C++ satırlarının bir kopyasını içeren çevrimdışı HTML veya JSON dosyasıdır.

## Örneği çalıştır

Depo kökünden Linux veya macOS üzerinde çalıştır.

```sh
cmake -S . -B build/mode-b-demo -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLAT_BUILD_INSTRUMENT=ON -DLAT_BUILD_TRACE=ON
cmake --build build/mode-b-demo --target mode_b_demo -j
python3 examples/mode_b/run.py --app build/mode-b-demo/mode_b_demo \
  --runs 3 --out build/source-demo --source-root . --github mekahram/Lumina
```

`build/source-demo/index.html` içindeki **Source correlation** bağlantısını aç. `flush_journal` ifadesini ara. `Primary` ve `Secondary` kayıtlarını sırayla seç. Mavi çizgi sembol aracının döndürdüğü konumu gösterir. Derleyici optimizasyonları konumu ilk yürütülebilir satıra veya satır içine alınmış bir işleve taşıyabilir. **p99, maksimum ve toplam değerleri fonksiyon çağrılarını kapsar.**

- **Baseline p99** aynı iş parçacığı adı ve tam fonksiyon imzasının son kayıt çiftindeki p99 değerlerini karşılaştırır. Ana sayfadaki tablo ise tüm tekrarların ortalamasını gösterir.
- **10 longest captured calls** bölümünde bir çağrıyı genişlet. Kaynak eşleşmesi bulunan bir alt çağrıya tıklayarak dosyaya geç. **Session totals** satırları da aynı paneli açar.
- **Concurrent calls during lock contention** görünür olaylar arasında ilk kilit denemesi başarısız olan en uzun beklemeyi seçer. Başka bir iş parçacığında bu aralıkla en fazla örtüşen kendi süresine sahip fonksiyonu gösterir. Bekleme satırı, kilidi çağıran en yakın eşleşmiş fonksiyona gider. Birlikte görülen iki olay kilit sahibini kesin olarak belirlemez. İki iş parçacığını ve kaynakları göremiyorsan filtreleri temizle.
- Örnekte `feed::publish` bir kilit altında `feed::flush_journal` çağırır. Kodun içindeki 2 ms bekleme yalnızca belirli paketlerde çalışır. Kilit bekleme süresi `ProfiledMutex` tarafından ayrıca ölçülür.

Canlı paneli kaynak kodla açmak için `python3 tools/serve_profile.py build/source-demo/live.source.json` çalıştır. Bu dosya `--source-root` ile üretilir. `live.lat` ham kaydı korur.

## Kendi uygulamanı incele

Ölçümü üreten **aynı** çalıştırılabilir dosyayı, ilgili debug sembollerini ve o derlemenin kaynak ağacını kullan. Ayrı bir derlemede adresler ve satırlar değişebilir. Örnekteki `session.lat` yerine klasik Mod B JSON dosyası da verebilirsin.

```sh
python3 tools/plot_profile.py session.lat -e ./my_app \
  --source-root . --context 12 -o source.html

python3 tools/resolve_symbols.py session.lat -e ./my_app \
  --source-root . -o session.source.json
python3 tools/plot_profile.py session.source.json -o offline.html
```

`--context` satırın iki tarafındaki satır sayısını seçer. Varsayılan 10, sınır 100'dür. Yeniden oluşturulan HTML, dosya sistemine erişmeden JSON içindeki kopyaları gösterir. Kayıt zaten `source` konumu içeriyorsa `plot_profile.py` ile `-e` vermeden de o dosyaları okuyabilirsin.

**Paylaşmadan önce** kaynak dizinini dar tut. `--source-root` rapora kaynak satırları gömer. Yalnızca güvendiğin kayıtları ve ikilileri kullan. JSON ve HTML dosyaları kaynak kodu, sembol isimleri ve derleme yolları içerebilir. Araç kök dışına çıkan sembolik bağlantıları, gizli dizinleri, desteklenmeyen dosya uzantılarını, 4 MiB'den büyük dosyaları ve UTF-8 olarak okunamayan metinleri atlar.

İsteğe bağlı `--github OWNER/REPO` her dosya için yerel Git `HEAD` içeriğini karşılaştırır. Yalnızca aynı içerikteki dosyalar için sabit commit bağlantıları üretir. Bu kontrol ikilinin o commit'ten üretildiğini kanıtlamaz. Komut kaynakları GitHub'a yüklemez. Bağlantı olmadan da tüm alıntılar çevrimdışı okunabilir.

## Başka bir makinedeki derlemeyi çöz

```sh
python3 tools/plot_profile.py target.json -e ./app.elf \
  --source-root ./checkout --build-root /agent/work/project \
  --nm llvm-nm --tool llvm-addr2line -o target.html
```

Örnekte `/agent/work/project/src/order.cpp` dosyası `./checkout/src/order.cpp` ile eşleşir. Araç aynı adlı başka bir dosyayı aramaz. `--build-root` Windows sürücü harfli yolları da kabul eder.

- Ham adreslerde `addr2line`, `llvm-addr2line` veya macOS `atos` kullanılır. ASLR ve imaj tabanı için [sembol çözümleme kılavuzuna](integration.md#çevrimdışı-sembol-çözümleme) bak.
- Adı bilinen fonksiyonlarda `nm -n -C` veya `llvm-nm` ile tam imza aranır. Yalnızca tek bir metin adresine karşılık gelen imzalar kabul edilir. Bu adres zaten bağlama adresidir. Aynı fonksiyonun farklı aşırı yüklemeleri ayrı değerlendirilir.
- Statik DKM veya birden fazla paylaşılan kütüphane kullanıyorsan her imajın adreslerini ilgili dosyayla ayrı çöz. Eksik sembol, belirsiz isim veya bulunamayan dosya için satır tahmini yapılmaz. Derleme sırasında elenen fonksiyonlar geri getirilemez.

## İki sürümü karşılaştır

Eski ve yeni kaydı kendi ikili dosyaları ve kaynaklarıyla ayrı ayrı çöz. `--baseline` için adı çözülmüş eski kaydı ver.

```sh
python3 tools/resolve_symbols.py old.lat -e old/app --source-root old -o old.json
python3 tools/plot_profile.py new.lat -e new/app --source-root new \
  --baseline old.json -o candidate.html
```

İki tarafta aynı iş parçacığı ve imza birden fazla kayda denk geliyorsa karşılaştırma atlanır. Satırı taşınmış fonksiyonlar aynı imzayla eşleşebilir. Karşılaştırma yalnızca adı çözülmüş fonksiyonları kapsar.

## Adres örnekleriyle satır ısı haritası

```sh
python3 tools/plot_profile.py session.lat -e ./app --source-root . \
  --pc-samples board.csv --load-base 0x80000000 -o sampled-source.html
```

`--load-base` örnek bir çalışma zamanı yükleme adresidir. Kendi kaydının tabanını kullan. Adresler zaten bağlama adresiyse seçeneği kaldır. `lat::SampleBuffer::save_csv` çıktısında `Stack` sütunu kökten yaprağa noktalı virgülle ayrılmış adresleri, isteğe bağlı `Count` örnek sayısını içerir. Aynı imaj ve ölçüm aralığına ait verileri kullan. Her örnekte yalnızca yaprak program sayacı (PC) sayılır. Kırmızı yoğunluk görüntülenen kesitteki örnek sıklığıdır. Tüm iş parçacıklarının isabetleri birlikte sayılır. Örnek yoksa satırlara süre veya yoğunluk atanmaz.

## Python ile incele

```python
# PYTHONPATH=tools python3 ... ile çalıştır
import source_correlation as sc
import trace_report

doc = trace_report.read("build/source-demo/live.source.json")
for row in sc.get_hot_functions_with_source(doc, limit=5):
    entry = row["entry"]
    print(row["thread"], entry["name"], entry.get("source_ref"))

event = max(range(len(doc["events"])), key=lambda i: doc["events"][i][3])
print(sc.get_call_chain_source(doc, event))
print(sc.get_source_heatmap(doc))

before = trace_report.read("build/source-demo/run-3/baseline.resolved.json")
print(list(sc.compare_source_performance(before, doc)))
```

`get_function_source(doc, entry)` tek bir ölçüm satırının kaynak kesitini döndürür. `get_call_chain_source` oturum olayının sıfır tabanlı indeksini alır. Klasik Mod B özetinde tekil olaylar bulunmaz. Bu API'ler yerel Python çağrılarıdır ve MCP sunucusu gerektirmez.
