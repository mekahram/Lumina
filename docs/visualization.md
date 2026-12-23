# Görselleştirme, HTML Rapor ve Grafik Okuma Rehberi

`lat`, tek bir CLI aracıyla ([tools/plot_profile.py](../tools/plot_profile.py)) hem **hiçbir dış paket gerektirmeyen etkileşimli HTML/SVG raporlar** hem de `matplotlib` tabanlı yüksek çözünürlüklü PNG/SVG/PDF grafikleri üretir.

---

## Mod B görsellerinin veri kaynakları

[Kaynak kod örneğini](source-correlation.md#örneği-çalıştır) çalıştır. `build/source-demo` altında son kayıt çiftinin etkileşimli raporları ve üç tekrarın karşılaştırması bulunur.

| [README](../README.md) görseli | Verinin geldiği yer |
|---|---|
| [Kilit zaman çizelgesi](images/lock-timeline.svg) | `live.source.json` içinde 500 µs üzerindeki `Primary / flush_journal` ve `Secondary / Order book` olayları. Alttaki ihlal sayısı iki iş parçacığının `Update deadline` toplamıdır. |
| [Çağrı ağacı](images/call-tree.svg) | Aynı kayıttaki ilk `Primary / process_packet` çağrısı. `trace_report.index` alt çağrıları çıkararak kendi süresini hesaplar. |
| [Kaynak kod](images/source.svg) | `live.source.json` içindeki `sources` ve `feed::flush_journal` için son kayıt çiftinin p99 değerleri. |
| [Üç koşunun karşılaştırması](images/regression.svg) | `regression.json` içinden seçilen beş ölçümün `mean_ns` değerleri. |
| [Çağrılar](images/packet-flame.svg) ve [çağıranlar](images/packet-reverse.svg) | `candidate.folded` ve `reverse.folded` dosyalarının SVG çıktıları. |

İlk dört çizim README için hazırlandı. Kendi ölçümlerini `index.html` üzerinden inceleyebilirsin. İki flame graph için aşağıdaki komutları depo kökünden çalıştır.

```sh
python3 tools/plot_profile.py build/source-demo/candidate.folded -o packet-flame.svg
python3 tools/plot_profile.py build/source-demo/reverse.folded -o packet-reverse.svg
```

## 1. Hızlı Komut Özeti

| Girdi | Komut | Çıktı | Dış Paket? |
|---|---|---|---|
| Profil / Bench JSON | `python3 tools/plot_profile.py out.json -o rapor.html` | 5 sekmeli etkileşimli HTML dashboard | **Hayır** |
| 2 Sürüm Kıyas (JSON) | `python3 tools/plot_profile.py v0.json v1.json -o kiyas.html` | Otomatik **Speedup / Diff** sekmeli HTML | **Hayır** |
| Zaman Serisi JSON | `python3 tools/plot_profile.py ts.json -o ts.html` | Etkileşimli Zaman Çizgisi + 2D Heatmap HTML | **Hayır** |
| Mod B `.folded` | `python3 tools/plot_profile.py stacks.folded -o flame.html` | Tıkla-zoom + canlı arama Flame Graph HTML | **Hayır** |
| Mod B `.folded` | `python3 tools/plot_profile.py stacks.folded -o flame.svg` | Saf vektör SVG Flame Graph | **Hayır** |
| Profil / Bench JSON | `uv run --with matplotlib python3 tools/plot_profile.py out.json --kind <tür> -o out.png` | `percentile`, `hist`, `summary`, `breakdown`, `diff`, `all` | `matplotlib` |
| Zaman Serisi JSON | `uv run --with matplotlib python3 tools/plot_profile.py ts.json --kind timeseries -o ts.png` | 2 panelli Zaman Serisi + 2D Heatmap PNG | `matplotlib` |

---

## 2. Örnek Çıktılar ve Nasıl Okunur?

### A) Çok-Panelli Performans Panosu (`--kind all`)

![lat Performance Overview](dashboard_overview.png)

HTML raporu sekizden fazla seri olduğunda toplam süresi en yüksek altı seriyle açılır. **Find a function** ile adları filtreleyebilir, **Show all** ile tüm serileri açabilirsin. **All measurements** tablosu tüm ölçümleri içerir.

Statik panoda yüzdelik eğrisi ilk 6, aralık ve süre payı grafikleri ilk 12 fonksiyonu gösterir. Sıralama toplam süreye göredir. Karşılaştırmada en büyük 12 mutlak yüzde değişimi gösterilir. Tam liste için `--kind summary`, `--kind diff` veya eğrileri altışarlı gruplara ayıran `--kind percentile` kullan.

1. **Yüzdelik Eğrisi ("Kaç Dokuz" — sol üst):**
   - X ekseni logaritmik kuyruk ölçeğindedir: `0 → 90` örneklerin %90'ını, `99.9` sonrası ise en şanssız binde 1'i büyüteç altına alır.
   - **Okuma kuralı:** Çizgi ne kadar **aşağıdaysa** kod o kadar hızlı; ne kadar **sağa kadar düz** kalıyorsa kuyruğu (p99/p99.9) o kadar kararlıdır.
2. **Yüzdelik Aralıkları (`--kind summary` — sağ üst):**
   - Her ölçümün `min → p50 → p90 → p99 → p99.9` açılımını tek satırda yan yana gösterir; ortalama iyi görünürken kuyruğu patlayan fonksiyonlar anında seçilir.
3. **Darboğaz Kırılımı (`--kind breakdown` — alt iki panel):**
   - Sol panel (`total_ns` Pareto) toplam zamanın hangi fonksiyonda harcandığını, sağ panel (`calls vs p99` baloncuk) az çağrılıp çok yavaş olanlarla çok çağrılıp toplamı domine edenleri ayırır.

---

### B) Zaman Serisi ve 2D Gecikme Isı Haritası (`--kind timeseries` / `--kind heatmap`)

![Zaman Serisi ve 2D Heatmap](timeseries_heatmap.png)

Tek bir özet histogram sıçramanın **ne zaman** olduğunu gizler. `lat::TimeSeries` zamanı sabit bellekli dilimlere böler:
- **Üst panel:** `p50`, `p90`, `p99`, `p99.9` ve `max` çizgileri zaman ekseninde akar. Isınma fazı (`0–150 ms`) ve sonradan artan kuyruk anında görünür.
- **Alt panel (2D Heatmap):** X = zaman, Y = gecikme (log), renk = örnek yoğunluğu (log ölçek).
  - İki paralel parlak şerit görüyorsan (ör. `900–1200 ms` arası `~83 ns` ve `~330 ns`) sistem **iki modlu (bimodal)** çalışıyor demektir (ör. L1 hit vs L2 miss veya hızlı yol vs yavaş yol).
  - Dikey bir sütun o zaman diliminde gecikmenin geniş bir aralığa yayıldığını gösterir. Nedeni araştırmak için aynı aralıktaki çağrılara ve sistem olaylarına bak.

---

### C) Coordinated Omission (`run_at_rate`)

![Coordinated Omission](coordinated_omission.png)

`service` işin başladığı andan bitişine kadar geçen süreyi ölçer. `response` planlanan başlangıcı esas alır ve sırada beklenen süreyi de içerir. Bu koşuda p99.9 değerleri sırasıyla 208 ns ve 1,81 ms oldu.

---

### D) Mod B Flame Graph (`LAT_FLAMEGRAPH=stacks.folded`)

[![Mod B Flame Graph](flamegraph.svg)](flamegraph.svg)

- Her yatay kutunun genişliği o fonksiyonun **kapsayıcı toplam süresine** orantılıdır; kutuların tepesindeki açık yüzeyler ise o fonksiyonun kendi (**self / exclusive**) süresidir.

HTML sürümünde (`-o flame.html`) tüm inceleme tarayıcıda, çevrimdışı çalışır.
Filtreleri birlikte kullanabilir, **Clear filters** ile sıfırlayabilirsin.
Sınıflandırma fonksiyon adlarına dayanır. Derleyicinin ürettiği adlar farklılık
gösterebilir. Gizlenen bir fonksiyonun alt çağrıları görünür kalır.
[Derleme veya raporlama sırasında dışlanan](integration.md#mod-b-filtreleri)
fonksiyonları görmek için o filtreleri kapatıp yeni kayıt alman gerekir.

| Kontrol | İşlev |
|---|---|
| **Application Only** | **Customize namespaces** altında `trading, engine` gibi bir liste girersen yalnızca bu kapsamları ve alt kapsamlarını gösterir. Liste boşken bilinen kütüphaneleri, çalışma zamanı yardımcılarını ve çözülemeyen adresleri gizler. |
| **Hide Standard Library** | Standart kütüphane fonksiyonlarını gizler. Parametresi `std::vector` olan uygulama fonksiyonlarını korur. |
| **Hide Third Party** | `boost`, `Eigen`, `fmt` gibi kütüphaneleri gizler. **Customize namespaces** altında listeyi düzenleyebilirsin. |
| **Hide Constructors & Destructors** | Tanınabilen kurucu ve yıkıcı fonksiyonları gizler. |
| **Collapse Templates** | Örneğin `Book<std::vector<Order>>::get<int>()` etiketini `Book<…>::get<…>()` olarak kısaltır. Ayrı uzmanlaşmaların süreleri ayrı kalır. Arama ve araç ipuçları tam adı kullanır. |
| **Hide Lambda Functions** | Derleyicinin lambda olarak işaretlediği fonksiyonları gizler. |
| **Show Hot Path Only** | Her seviyede görünür alt çağrılar arasından kapsayıcı süresi en yüksek olanı seçer. Grafik ve **Hot functions** aynı yolu gösterir. Süreleri ve ölçeği korur. |
| **Find a function** (`/`) | İsimleri vurgular. **Regex** ile örneğin `parse\|render` arayabilirsin. **Match case** büyük ve küçük harfleri ayırır. |
| **Matching stacks only** | Eşleşen çağrı yollarını, üst çağrıları ve alt çağrılarıyla birlikte tutar. Genişlikleri kalan süreye göre yeniden hesaplar. |
| **Hide frames** | Virgülle ayrılmış metinleri içeren çerçeveleri gizler. Örneğin `std::` girildiğinde alt çağrılar görünür kalır. Gizlenen fonksiyonun kendi süresi başka fonksiyonlara eklenmez. |
| **Min time**, **Min share** | Belirlenen sürenin veya filtrelenmiş odak süresinin belirtilen yüzdesinin altında kalan çerçeveleri gizler. Boşluklar korunur. |
| **Hot functions** | Aynı isimli görünür fonksiyonları birleştirir. **Self time** doğrudan harcanan süreyi, **Total time** alt çağrılar dahil süreyi sıralar. Özyinelemede kapsayıcı süre bir kez sayılır. Satıra tıklamak en uzun örneğe odaklanır. |
| **Reset zoom** (`0`) | Filtreleri koruyarak köke döner. Çerçeveye tıklayarak odaklanabilir, tekerlek veya `+` ve `-` ile ölçeği değiştirip sürükleyerek gezinebilirsin. |
| **Export SVG**, **Export PNG** | Grafiğin o anki yatay görünümünü tüm satırlarıyla kaydeder. Kontroller ve yan tablo dahil edilmez. |

---

## 3. Sürüm Karşılaştırma (Öncesi / Sonrası Speedup)

Bir optimizasyon yapmadan önce `v0.json`, yaptıktan sonra `v1.json` üret:
```sh
LAT_OUTPUT=v0.json ./my_bench
# ... optimizasyon ...
LAT_OUTPUT=v1.json ./my_bench

# Etkileşimli HTML (Compare runs sekmesi eklenir):
python3 tools/plot_profile.py v0.json v1.json -o kiyas.html

# PNG hızlanma grafiği (p50, p90, p99, p99.9 veya mean seçilebilir):
uv run --with matplotlib python3 tools/plot_profile.py v0.json v1.json --kind diff --diff-metric 99 -o speedup.png
```
- **Mavi / `≥ 1.03x`:** Hızlanma (ör. `3.80x`, `-73.7%`).
- **Kırmızı / `≤ 0.97x`:** Regresyon (yavaşlama).
- **Gri** iki eşik arasındaki küçük değişimleri gösterir.
