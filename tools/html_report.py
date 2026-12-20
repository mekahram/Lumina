"""Tek-dosya, bağımlılıksız etkileşimli lat HTML performans raporu üretici.

Harici kütüphane (matplotlib, CDN vb.) gerektirmez; tarayıcıda çevrimdışı açılır.
İçerik:
  - Özet kartları ve sıralanabilir/filtrelenebilir metrik tablosu
  - Etkileşimli Yüzdelik Eğrisi ("kaç dokuz", log/lineer Y, hover tooltip)
  - Dağılım Histogramı (PDF — bimodal tepeleri net görmek için p99.5 otomatik zoom + log/lineer)
  - Yatay Yüzdelik Aralık Kıyaslaması (min / p50 / p90 / p99 / p99.9)
  - Profil Darboğaz Kırılımı (total_ns Pareto + calls vs p99 baloncuk grafiği)
  - 2+ dosya verildiğinde otomatik Öncesi/Sonrası Hızlanma (Diff & Speedup) paneli
"""
import json
from pathlib import Path


def _safe_json_for_script(obj) -> str:
    """JSON'ı <script> etiketi içinde güvenle gömülecek hale getirir."""
    return json.dumps(obj, ensure_ascii=False).replace("</", "<\\/")


def build_html_report(datasets: list, title: str = "lat Performans Raporu") -> str:
    """datasets: [{'label': str, 'meta': dict, 'entries': list}, ...] -> HTML metni."""
    payload = _safe_json_for_script({"title": title, "datasets": datasets})
    safe_title = (
        title.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )
    return _HTML_TEMPLATE.replace("__TITLE__", safe_title).replace("__PAYLOAD__", payload)


def write_html_report(datasets: list, output_path: str, title: str = "lat Performans Raporu") -> None:
    html = build_html_report(datasets, title=title)
    Path(output_path).write_text(html, encoding="utf-8")


def build_timeseries_html(ts_data: dict, title: str = "lat Zaman Serisi & Heatmap") -> str:
    """mode='timeseries' JSON verisinden etkileşimli Latency-over-Time + 2D Heatmap HTML üretir."""
    payload = _safe_json_for_script({"title": title, "ts": ts_data})
    safe_title = (
        title.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )
    return _TS_HTML_TEMPLATE.replace("__TITLE__", safe_title).replace("__PAYLOAD__", payload)


def write_timeseries_html(ts_data: dict, output_path: str, title: str = "lat Zaman Serisi & Heatmap") -> None:
    html = build_timeseries_html(ts_data, title=title)
    Path(output_path).write_text(html, encoding="utf-8")


_HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root {
  --bg: #0f1117;
  --surface: #171a23;
  --surface-2: #1f2430;
  --border: #2a3040;
  --text: #e6ebf5;
  --muted: #8b95ab;
  --accent: #5b9bff;
  --good: #34d399;
  --bad: #f87171;
  --warn: #fbbf24;
  --grid: #252b3a;
}
* { box-sizing: border-box; }
body {
  margin: 0;
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Inter, sans-serif;
  background: var(--bg);
  color: var(--text);
  line-height: 1.5;
}
.wrap {
  max-width: 1320px;
  margin: 0 auto;
  padding: 24px 20px 56px;
}
header {
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  align-items: baseline;
  gap: 12px;
  border-bottom: 1px solid var(--border);
  padding-bottom: 16px;
  margin-bottom: 20px;
}
header h1 {
  margin: 0;
  font-size: 22px;
  font-weight: 650;
  letter-spacing: -0.02em;
}
.meta-pills {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
}
.pill {
  background: var(--surface);
  border: 1px solid var(--border);
  color: var(--muted);
  font-size: 12px;
  padding: 4px 10px;
  border-radius: 999px;
}
.pill strong { color: var(--text); font-weight: 600; }

.cards {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(190px, 1fr));
  gap: 12px;
  margin-bottom: 20px;
}
.card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 14px 16px;
}
.card .label { font-size: 12px; color: var(--muted); margin-bottom: 4px; }
.card .value { font-size: 20px; font-weight: 650; font-variant-numeric: tabular-nums; }
.card .sub { font-size: 11px; color: var(--muted); margin-top: 2px; }

.tabs {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  margin-bottom: 16px;
}
.tab {
  background: var(--surface);
  border: 1px solid var(--border);
  color: var(--muted);
  padding: 8px 14px;
  border-radius: 8px;
  cursor: pointer;
  font-size: 13px;
  font-weight: 500;
  transition: all 0.15s;
}
.tab:hover { color: var(--text); border-color: #3e475e; }
.tab.active {
  background: var(--accent);
  border-color: var(--accent);
  color: #0b1020;
  font-weight: 650;
}

.panel {
  display: none;
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 18px;
  margin-bottom: 20px;
}
.panel.active { display: block; }
.panel-head {
  display: flex;
  flex-wrap: wrap;
  justify-content: space-between;
  align-items: center;
  gap: 12px;
  margin-bottom: 12px;
}
.panel-head h2 { margin: 0; font-size: 16px; font-weight: 600; }
.panel-desc { margin: 2px 0 0; font-size: 12.5px; color: var(--muted); }
.controls {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 10px;
  font-size: 12.5px;
  color: var(--muted);
}
select, button.btn {
  background: var(--surface-2);
  border: 1px solid var(--border);
  color: var(--text);
  border-radius: 6px;
  padding: 5px 10px;
  font-size: 12.5px;
  cursor: pointer;
}
label.toggle {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  cursor: pointer;
  user-select: none;
}

.legend {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
  margin: 8px 0 12px;
}
.legend-item {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  background: var(--surface-2);
  border: 1px solid var(--border);
  padding: 4px 9px;
  border-radius: 6px;
  cursor: pointer;
  user-select: none;
  transition: opacity 0.15s;
}
.legend-item.hidden { opacity: 0.35; text-decoration: line-through; }
.swatch { width: 10px; height: 10px; border-radius: 2px; flex-shrink: 0; }

.chart-box {
  position: relative;
  width: 100%;
  overflow-x: auto;
}
svg.chart {
  display: block;
  width: 100%;
  height: auto;
  background: #13161f;
  border-radius: 8px;
  border: 1px solid var(--border);
}
.grid-2 {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(460px, 1fr));
  gap: 16px;
}

.tooltip {
  position: fixed;
  pointer-events: none;
  z-index: 9999;
  background: rgba(15, 17, 23, 0.96);
  border: 1px solid #3f4a63;
  border-radius: 8px;
  padding: 8px 11px;
  font-size: 12px;
  color: var(--text);
  box-shadow: 0 8px 24px rgba(0,0,0,0.45);
  display: none;
  max-width: 340px;
  font-variant-numeric: tabular-nums;
}
.tooltip .tt-title { font-weight: 650; margin-bottom: 4px; color: #fff; }
.tooltip .tt-row { display: flex; justify-content: space-between; gap: 14px; }
.tooltip .tt-k { color: var(--muted); }

.table-panel {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 16px 18px;
  overflow-x: auto;
}
.table-panel h2 { margin: 0 0 10px; font-size: 16px; font-weight: 600; }
table {
  width: 100%;
  border-collapse: collapse;
  font-size: 12.5px;
  font-variant-numeric: tabular-nums;
}
th, td {
  text-align: right;
  padding: 8px 10px;
  border-bottom: 1px solid var(--border);
  white-space: nowrap;
}
th:first-child, td:first-child { text-align: left; }
th {
  color: var(--muted);
  font-weight: 600;
  cursor: pointer;
  user-select: none;
}
th:hover { color: var(--text); }
tr:hover td { background: rgba(91, 155, 255, 0.06); }
.good { color: var(--good); font-weight: 600; }
.bad { color: var(--bad); font-weight: 600; }
.neutral { color: var(--muted); }
.badge {
  display: inline-block;
  padding: 2px 7px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 600;
}
.badge.good { background: rgba(52, 211, 153, 0.14); color: var(--good); }
.badge.bad { background: rgba(248, 113, 113, 0.14); color: var(--bad); }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1 id="pageTitle">__TITLE__</h1>
    </div>
    <div class="meta-pills" id="metaPills"></div>
  </header>

  <section class="cards" id="summaryCards"></section>

  <nav class="tabs" id="tabs">
    <button class="tab active" data-tab="percentile">Yüzdelik Eğrisi</button>
    <button class="tab" data-tab="hist">Dağılım Histogramı (PDF)</button>
    <button class="tab" data-tab="summary">Yüzdelik Aralıkları</button>
    <button class="tab" data-tab="breakdown">Darboğaz Kırılımı</button>
    <button class="tab" data-tab="diff" id="diffTabBtn" style="display:none">Öncesi / Sonrası (Speedup)</button>
  </nav>

  <div class="legend" id="globalLegend"></div>

  <section class="panel active" id="panel-percentile">
    <div class="panel-head">
      <div>
        <h2>Gecikme Yüzdelik Eğrisi (Kaç Dokuz)</h2>
        <p class="panel-desc">Çizgi ne kadar aşağıdaysa o kadar hızlı; sağa doğru ne kadar düz kalıyorsa kuyruğu (p99/p99.9) o kadar kararlıdır.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="pctLogY" checked> Log Y ekseni</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgPercentile" viewBox="0 0 1100 480"></svg></div>
  </section>

  <section class="panel" id="panel-hist">
    <div class="panel-head">
      <div>
        <h2>Dağılım Histogramı (PDF — Kümeleme &amp; İki Modlu Tepeler)</h2>
        <p class="panel-desc">Gecikmelerin tam nerede yığıldığını gösterir. Otomatik p99.5 zoom, tek bir uç sıçramanın ana dağılımı ezmesini engeller.</p>
      </div>
      <div class="controls">
        <label>Giriş: <select id="histSelect"></select></label>
        <label class="toggle"><input type="checkbox" id="histZoom" checked> p99.5'e odaklan</label>
        <label class="toggle"><input type="checkbox" id="histLogY"> Log Y</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgHist" viewBox="0 0 1100 440"></svg></div>
  </section>

  <section class="panel" id="panel-summary">
    <div class="panel-head">
      <div>
        <h2>Yüzdelik Aralık Kıyaslaması (min ─ p50 ━ p90 ━ p99 ── p99.9)</h2>
        <p class="panel-desc">Her girişin normal süresi (p50) ile kuyruk açılmasını tek bakışta kıyaslayın.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="sumLogX" checked> Log X ekseni</label>
        <label class="toggle"><input type="checkbox" id="sumShowMax"> max göster</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgSummary" viewBox="0 0 1100 420"></svg></div>
  </section>

  <section class="panel" id="panel-breakdown">
    <div class="panel-head">
      <div>
        <h2>Darboğaz Kırılımı &amp; Çağrı-Gecikme Haritası</h2>
        <p class="panel-desc">Sol: toplam zaman payı (Pareto). Sağ: çağrı sayısı vs p99 gecikme (baloncuk büyüklüğü = toplam süre).</p>
      </div>
    </div>
    <div class="grid-2">
      <div class="chart-box"><svg class="chart" id="svgPareto" viewBox="0 0 560 400"></svg></div>
      <div class="chart-box"><svg class="chart" id="svgScatter" viewBox="0 0 560 400"></svg></div>
    </div>
  </section>

  <section class="panel" id="panel-diff">
    <div class="panel-head">
      <div>
        <h2>Sürüm Karşılaştırma / Hızlanma (Diff &amp; Speedup)</h2>
        <p class="panel-desc">İki JSON çıktısındaki aynı isimli ölçümlerin hızlanma katı (1.0x üzeri yeşil = daha hızlı).</p>
      </div>
      <div class="controls">
        <label>Baz: <select id="diffBase"></select></label>
        <label>Yeni: <select id="diffCand"></select></label>
        <label>Metrik:
          <select id="diffMetric">
            <option value="50">p50</option>
            <option value="90">p90</option>
            <option value="99" selected>p99</option>
            <option value="99.9">p99.9</option>
            <option value="mean">ortalama</option>
          </select>
        </label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgDiff" viewBox="0 0 1100 400"></svg></div>
    <div style="margin-top:14px; overflow-x:auto"><table id="diffTable"></table></div>
  </section>

  <section class="table-panel">
    <h2>Tüm Ölçümler</h2>
    <table id="metricsTable"></table>
  </section>
</div>
<div class="tooltip" id="tooltip"></div>

<script>
const DATA = __PAYLOAD__;
const COLORS = [
  "#5b9bff", "#fb923c", "#34d399", "#f87171", "#c084fc",
  "#38bdf8", "#facc15", "#f472b6", "#2dd4bf", "#a3e635"
];

// Tüm serileri düzleştir
const multiFile = DATA.datasets.length > 1;
const SERIES = [];
DATA.datasets.forEach((ds, di) => {
  ds.entries.forEach((e) => {
    const idx = SERIES.length;
    SERIES.push({
      idx,
      dsIdx: di,
      dsLabel: ds.label,
      rawName: e.name,
      label: multiFile ? `${ds.label}: ${e.name}` : e.name,
      color: COLORS[idx % COLORS.length],
      hidden: false,
      entry: e,
    });
  });
});

function fmtNs(ns) {
  if (!isFinite(ns)) return "-";
  if (ns >= 1e6) return (ns / 1e6).toFixed(2) + " ms";
  if (ns >= 1e3) return (ns / 1e3).toFixed(2) + " µs";
  return ns.toFixed(1) + " ns";
}
function fmtInt(n) { return Math.round(n).toLocaleString("tr-TR"); }

function el(tag, attrs = {}, text = null) {
  const n = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  if (text !== null) n.textContent = text;
  return n;
}

const tooltip = document.getElementById("tooltip");
function showTooltip(ev, title, rows) {
  tooltip.innerHTML = "";
  const t = document.createElement("div");
  t.className = "tt-title";
  t.textContent = title;
  tooltip.appendChild(t);
  rows.forEach(([k, v]) => {
    const r = document.createElement("div");
    r.className = "tt-row";
    const ks = document.createElement("span");
    ks.className = "tt-k";
    ks.textContent = k;
    const vs = document.createElement("span");
    vs.textContent = v;
    r.appendChild(ks);
    r.appendChild(vs);
    tooltip.appendChild(r);
  });
  tooltip.style.display = "block";
  const pad = 14;
  let x = ev.clientX + pad, y = ev.clientY + pad;
  const rect = tooltip.getBoundingClientRect();
  if (x + rect.width > window.innerWidth - 8) x = ev.clientX - rect.width - pad;
  if (y + rect.height > window.innerHeight - 8) y = ev.clientY - rect.height - pad;
  tooltip.style.left = Math.max(8, x) + "px";
  tooltip.style.top = Math.max(8, y) + "px";
}
function hideTooltip() { tooltip.style.display = "none"; }

function bucketPercentile(buckets, targetP) {
  const total = buckets.reduce((a, b) => a + b[1], 0);
  if (!total) return 0;
  const rank = Math.max(1, Math.ceil((targetP / 100) * total));
  let seen = 0;
  for (const [u, c] of buckets) {
    seen += c;
    if (seen >= rank) return u;
  }
  return buckets[buckets.length - 1][0];
}

// --- Üst meta & kartlar ---
function renderHeader() {
  const pills = document.getElementById("metaPills");
  DATA.datasets.forEach((ds) => {
    const m = ds.meta || {};
    const p = document.createElement("span");
    p.className = "pill";
    p.innerHTML = `<strong>${ds.label}</strong> · ${m.mode || "?"} · ${m.clock || "?"} (${(m.ghz || 0).toFixed(3)} GHz) · vergi ${(m.overhead_ns || 0).toFixed(1)} ns`;
    pills.appendChild(p);
  });

  const cards = document.getElementById("summaryCards");
  const totalCalls = SERIES.reduce((a, s) => a + (s.entry.calls || 0), 0);
  const fastest = SERIES.reduce((best, s) => !best || s.entry.percentiles_ns["50"] < best.entry.percentiles_ns["50"] ? s : best, null);
  const worstTail = SERIES.reduce((best, s) => !best || s.entry.percentiles_ns["99.9"] > best.entry.percentiles_ns["99.9"] ? s : best, null);
  const items = [
    ["Ölçüm Girişi", String(SERIES.length), `${DATA.datasets.length} dosya`],
    ["Toplam Çağrı", fmtInt(totalCalls), "tüm seriler"],
    ["En Düşük p50", fastest ? fmtNs(fastest.entry.percentiles_ns["50"]) : "-", fastest ? fastest.label : ""],
    ["En Yüksek p99.9", worstTail ? fmtNs(worstTail.entry.percentiles_ns["99.9"]) : "-", worstTail ? worstTail.label : ""],
  ];
  items.forEach(([lbl, val, sub]) => {
    const d = document.createElement("div");
    d.className = "card";
    d.innerHTML = `<div class="label"></div><div class="value"></div><div class="sub"></div>`;
    d.children[0].textContent = lbl;
    d.children[1].textContent = val;
    d.children[2].textContent = sub;
    cards.appendChild(d);
  });
}

// --- Global Legend ---
function renderLegend() {
  const box = document.getElementById("globalLegend");
  box.innerHTML = "";
  SERIES.forEach((s) => {
    const item = document.createElement("span");
    item.className = "legend-item" + (s.hidden ? " hidden" : "");
    const sw = document.createElement("span");
    sw.className = "swatch";
    sw.style.background = s.color;
    const tx = document.createElement("span");
    tx.textContent = `${s.label} (n=${fmtInt(s.entry.calls)})`;
    item.appendChild(sw);
    item.appendChild(tx);
    item.onclick = () => {
      s.hidden = !s.hidden;
      renderLegend();
      renderAllCharts();
    };
    box.appendChild(item);
  });
}

// --- 1) Yüzdelik Eğrisi ---
function renderPercentile() {
  const svg = document.getElementById("svgPercentile");
  svg.innerHTML = "";
  const W = 1100, H = 480;
  const pad = { l: 82, r: 28, t: 24, b: 48 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  const logY = document.getElementById("pctLogY").checked;

  const visible = SERIES.filter((s) => !s.hidden && (s.entry.buckets || []).length > 0);
  if (!visible.length) {
    svg.appendChild(el("text", { x: W / 2, y: H / 2, fill: "#8b95ab", "text-anchor": "middle" }, "Görünür veri yok"));
    return;
  }

  let maxX = 10, minY = Infinity, maxY = 0;
  const curves = visible.map((s) => {
    const buckets = s.entry.buckets;
    const total = buckets.reduce((a, b) => a + b[1], 0);
    let seen = 0;
    const pts = [];
    for (const [upper, count] of buckets) {
      seen += count;
      let p = seen / total;
      const rawP = p * 100;
      if (p >= 1.0) p = 1.0 - 1.0 / (total * 10);
      const x = 1.0 / (1.0 - p);
      const y = Math.max(upper, 0.1);
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;
      pts.push({ x, y, rawP, upper, count, seen, total });
    }
    return { s, pts };
  });

  const maxPowX = Math.ceil(Math.log10(maxX));
  const xScale = (x) => pad.l + (Math.log10(Math.max(1, x)) / Math.max(1, maxPowX)) * pw;

  const yLo = logY ? Math.pow(10, Math.floor(Math.log10(Math.max(0.1, minY)))) : 0;
  const yHi = logY ? Math.pow(10, Math.ceil(Math.log10(Math.max(1, maxY)))) : maxY * 1.08;
  const yScale = (y) => {
    if (logY) {
      const f = (Math.log10(Math.max(yLo, y)) - Math.log10(yLo)) / Math.max(1e-6, Math.log10(yHi) - Math.log10(yLo));
      return pad.t + ph * (1 - f);
    }
    return pad.t + ph * (1 - (y - yLo) / Math.max(1e-6, yHi - yLo));
  };

  // X grid & ticks
  for (let k = 0; k <= maxPowX; ++k) {
    const x = xScale(Math.pow(10, k));
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#252b3a" }));
    const lbl = k === 0 ? "0%" : k === 1 ? "90%" : k === 2 ? "99%" : "99." + "9".repeat(k - 2) + "%";
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, lbl));
  }
  svg.appendChild(el("text", { x: pad.l + pw / 2, y: H - 8, fill: "#8b95ab", "font-size": 12, "text-anchor": "middle" }, "Yüzdelik (log kuyruk ölçeği)"));

  // Y grid & ticks
  const yTicks = [];
  if (logY) {
    for (let p = Math.floor(Math.log10(yLo)); p <= Math.ceil(Math.log10(yHi)); ++p) yTicks.push(Math.pow(10, p));
  } else {
    for (let i = 0; i <= 5; ++i) yTicks.push(yLo + (yHi - yLo) * (i / 5));
  }
  yTicks.forEach((yv) => {
    const y = yScale(yv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#8b95ab", "font-size": 11, "text-anchor": "end" }, fmtNs(yv)));
  });

  // Curves + hover markers
  curves.forEach(({ s, pts }) => {
    const d = pts.map((p, i) => `${i === 0 ? "M" : "L"}${xScale(p.x).toFixed(1)},${yScale(p.y).toFixed(1)}`).join(" ");
    svg.appendChild(el("path", { d, fill: "none", stroke: s.color, "stroke-width": 2.1 }));
  });

  // Interactive crosshair
  const vline = el("line", { x1: 0, y1: pad.t, x2: 0, y2: pad.t + ph, stroke: "#5b9bff", "stroke-dasharray": "4,3", opacity: 0 });
  svg.appendChild(vline);
  const overlay = el("rect", { x: pad.l, y: pad.t, width: pw, height: ph, fill: "transparent" });
  overlay.addEventListener("mousemove", (ev) => {
    const rect = svg.getBoundingClientRect();
    const mx = ((ev.clientX - rect.left) / rect.width) * W;
    const frac = Math.max(0, Math.min(1, (mx - pad.l) / pw));
    const xVal = Math.pow(10, frac * Math.max(1, maxPowX));
    const pct = (1 - 1 / xVal) * 100;
    vline.setAttribute("x1", mx);
    vline.setAttribute("x2", mx);
    vline.setAttribute("opacity", "0.75");

    const rows = curves.map(({ s, pts }) => {
      let best = pts[pts.length - 1];
      for (const p of pts) { if (p.x >= xVal) { best = p; break; } }
      return [s.label, fmtNs(best.upper)];
    });
    showTooltip(ev, `Yüzdelik ≈ p${pct.toFixed(pct >= 99 ? 3 : 1)}`, rows);
  });
  overlay.addEventListener("mouseleave", () => { vline.setAttribute("opacity", "0"); hideTooltip(); });
  svg.appendChild(overlay);
}

// --- 2) Dağılım Histogramı (PDF) ---
function renderHist() {
  const svg = document.getElementById("svgHist");
  svg.innerHTML = "";
  const W = 1100, H = 440;
  const pad = { l: 74, r: 28, t: 28, b: 50 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;

  const sel = document.getElementById("histSelect");
  const s = SERIES[Number(sel.value)] || SERIES[0];
  if (!s || !(s.entry.buckets || []).length) return;

  const zoom = document.getElementById("histZoom").checked;
  const logY = document.getElementById("histLogY").checked;
  const buckets = s.entry.buckets;
  const total = buckets.reduce((a, b) => a + b[1], 0);
  const xMin = Math.max(0, s.entry.min_ns * 0.98);
  const p995 = bucketPercentile(buckets, 99.5);
  const xMax = Math.max(xMin + 1, zoom ? p995 * 1.03 : s.entry.max_ns * 1.02);

  // Eşit genişlikli 64 kutuya yeniden grupla (böylece log-kova genişliği tepeyi çarpıtmaz)
  const nBins = 64;
  const step = (xMax - xMin) / nBins;
  const bins = new Array(nBins).fill(0);
  let tailCount = 0;
  for (const [u, c] of buckets) {
    if (u > xMax) { tailCount += c; continue; }
    let bi = Math.floor((u - xMin) / step);
    if (bi < 0) bi = 0;
    if (bi >= nBins) bi = nBins - 1;
    bins[bi] += c;
  }

  const maxCount = Math.max(1, ...bins);
  const xScale = (v) => pad.l + ((v - xMin) / (xMax - xMin)) * pw;
  const yScale = (c) => {
    if (logY) {
      if (c <= 0) return pad.t + ph;
      return pad.t + ph * (1 - Math.log10(c + 1) / Math.log10(maxCount + 1));
    }
    return pad.t + ph * (1 - c / (maxCount * 1.08));
  };

  // Grid
  for (let i = 0; i <= 5; ++i) {
    const xv = xMin + (xMax - xMin) * (i / 5);
    const x = xScale(xv);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, fmtNs(xv)));
  }
  for (let i = 0; i <= 4; ++i) {
    const cv = logY ? Math.pow(10, Math.log10(maxCount + 1) * (i / 4)) - 1 : maxCount * (i / 4);
    const y = yScale(cv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#8b95ab", "font-size": 11, "text-anchor": "end" }, fmtInt(cv)));
  }

  // Bars
  const bw = Math.max(2, pw / nBins - 1);
  bins.forEach((c, i) => {
    if (!c) return;
    const bx = pad.l + (i / nBins) * pw;
    const by = yScale(c);
    const bh = Math.max(1, pad.t + ph - by);
    const rect = el("rect", { x: bx, y: by, width: bw, height: bh, fill: s.color, opacity: 0.85, rx: 1.5 });
    const lo = xMin + i * step, hi = lo + step;
    rect.addEventListener("mousemove", (ev) => {
      rect.setAttribute("opacity", "1");
      showTooltip(ev, s.label, [
        ["Aralık", `${fmtNs(lo)} – ${fmtNs(hi)}`],
        ["Örnek sayısı", `${fmtInt(c)} (%${((c / total) * 100).toFixed(2)})`],
      ]);
    });
    rect.addEventListener("mouseleave", () => { rect.setAttribute("opacity", "0.85"); hideTooltip(); });
    svg.appendChild(rect);
  });

  // p50 / p99 markers
  [
    ["p50", s.entry.percentiles_ns["50"], "#34d399"],
    ["p99", s.entry.percentiles_ns["99"], "#fbbf24"],
  ].forEach(([lbl, val, col]) => {
    if (val < xMin || val > xMax) return;
    const x = xScale(val);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: col, "stroke-width": 1.6, "stroke-dasharray": "5,4" }));
    svg.appendChild(el("text", { x: x + 4, y: pad.t + 14, fill: col, "font-size": 11.5, "font-weight": 600 }, `${lbl}: ${fmtNs(val)}`));
  });

  if (tailCount > 0) {
    svg.appendChild(el("text", {
      x: pad.l + pw - 6, y: pad.t + 14, fill: "#f87171", "font-size": 11.5, "text-anchor": "end"
    }, `zoom dışı kuyruk: ${fmtInt(tailCount)} örnek (max ${fmtNs(s.entry.max_ns)})`));
  }
}

// --- 3) Yüzdelik Aralık Kıyaslaması (Range / Dumbbell) ---
function renderSummary() {
  const svg = document.getElementById("svgSummary");
  svg.innerHTML = "";
  const visible = SERIES.filter((s) => !s.hidden);
  const rowH = 44;
  const W = 1100, H = Math.max(220, 86 + visible.length * rowH);
  svg.setAttribute("viewBox", `0 0 ${W} ${H}`);
  const pad = { l: 250, r: 40, t: 32, b: 46 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;

  if (!visible.length) return;
  const logX = document.getElementById("sumLogX").checked;
  const showMax = document.getElementById("sumShowMax").checked;

  let minV = Infinity, maxV = 0;
  visible.forEach((s) => {
    const e = s.entry;
    minV = Math.min(minV, Math.max(0.1, e.min_ns));
    const hi = showMax ? e.max_ns : e.percentiles_ns["99.9"];
    maxV = Math.max(maxV, hi);
  });
  const xLo = logX ? Math.pow(10, Math.floor(Math.log10(Math.max(0.1, minV)))) : 0;
  const xHi = logX ? Math.pow(10, Math.ceil(Math.log10(Math.max(1, maxV)))) : maxV * 1.08;
  const xScale = (v) => {
    if (logX) {
      const f = (Math.log10(Math.max(xLo, v)) - Math.log10(xLo)) / Math.max(1e-6, Math.log10(xHi) - Math.log10(xLo));
      return pad.l + f * pw;
    }
    return pad.l + ((v - xLo) / Math.max(1e-6, xHi - xLo)) * pw;
  };

  // Grid
  const xTicks = [];
  if (logX) {
    for (let p = Math.floor(Math.log10(xLo)); p <= Math.ceil(Math.log10(xHi)); ++p) xTicks.push(Math.pow(10, p));
  } else {
    for (let i = 0; i <= 5; ++i) xTicks.push(xLo + (xHi - xLo) * (i / 5));
  }
  xTicks.forEach((xv) => {
    const x = xScale(xv);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, fmtNs(xv)));
  });

  // Mini legend inside chart
  const lItems = [["p50", "#34d399"], ["p90", "#5b9bff"], ["p99", "#fbbf24"], ["p99.9", "#f87171"]];
  if (showMax) lItems.push(["max", "#c084fc"]);
  lItems.forEach(([txt, col], idx) => {
    const lx = pad.l + idx * 78;
    svg.appendChild(el("circle", { cx: lx, cy: 14, r: 4.5, fill: col }));
    svg.appendChild(el("text", { x: lx + 9, y: 18, fill: "#c5cde0", "font-size": 11.5 }, txt));
  });

  visible.forEach((s, idx) => {
    const e = s.entry, p = e.percentiles_ns;
    const cy = pad.t + idx * rowH + rowH / 2;
    const lbl = s.label.length > 34 ? s.label.slice(0, 31) + "..." : s.label;
    svg.appendChild(el("text", { x: pad.l - 12, y: cy + 4, fill: "#e6ebf5", "font-size": 12, "text-anchor": "end" }, lbl));

    const xMin = xScale(Math.max(xLo, e.min_ns));
    const x50 = xScale(p["50"]), x90 = xScale(p["90"]), x99 = xScale(p["99"]), x999 = xScale(p["99.9"]);
    const xEnd = showMax ? xScale(e.max_ns) : x999;

    // İnce çizgi min -> p99.9 (veya max)
    svg.appendChild(el("line", { x1: xMin, y1: cy, x2: xEnd, y2: cy, stroke: "#3b445b", "stroke-width": 2 }));
    // Kalın bant p50 -> p99
    svg.appendChild(el("line", { x1: x50, y1: cy, x2: x99, y2: cy, stroke: s.color, "stroke-width": 7, "stroke-linecap": "round", opacity: 0.7 }));

    const dots = [[x50, "#34d399"], [x90, "#5b9bff"], [x99, "#fbbf24"], [x999, "#f87171"]];
    if (showMax) dots.push([xScale(e.max_ns), "#c084fc"]);
    dots.forEach(([cx, col]) => svg.appendChild(el("circle", { cx, cy, r: 4.5, fill: col, stroke: "#13161f", "stroke-width": 1.2 })));

    const hit = el("rect", { x: pad.l, y: cy - rowH / 2, width: pw, height: rowH, fill: "transparent" });
    hit.addEventListener("mousemove", (ev) => {
      showTooltip(ev, s.label, [
        ["min", fmtNs(e.min_ns)], ["p50", fmtNs(p["50"])], ["p90", fmtNs(p["90"])],
        ["p99", fmtNs(p["99"])], ["p99.9", fmtNs(p["99.9"])], ["max", fmtNs(e.max_ns)],
      ]);
    });
    hit.addEventListener("mouseleave", hideTooltip);
    svg.appendChild(hit);
  });
}

// --- 4) Darboğaz Kırılımı (Pareto + Calls vs p99 Scatter) ---
function renderBreakdown() {
  const visible = SERIES.filter((s) => !s.hidden);
  const svgP = document.getElementById("svgPareto");
  const svgS = document.getElementById("svgScatter");
  svgP.innerHTML = "";
  svgS.innerHTML = "";
  if (!visible.length) return;

  // Sol: Pareto bar (total_ns)
  const sorted = [...visible].sort((a, b) => b.entry.total_ns - a.entry.total_ns).slice(0, 12);
  const totalSum = sorted.reduce((a, s) => a + s.entry.total_ns, 0) || 1;
  const maxTot = sorted[0].entry.total_ns || 1;
  const W = 560, H = 400;
  const pad = { l: 175, r: 78, t: 28, b: 36 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  svgP.appendChild(el("text", { x: pad.l, y: 16, fill: "#c5cde0", "font-size": 12.5, "font-weight": 600 }, "Toplam Süre Payı (total_ns)"));

  const rowH = ph / sorted.length;
  sorted.forEach((s, i) => {
    const y = pad.t + i * rowH;
    const bh = Math.max(8, Math.min(24, rowH * 0.65));
    const cy = y + rowH / 2;
    const bw = (s.entry.total_ns / maxTot) * pw;
    const share = (s.entry.total_ns / totalSum) * 100;
    const lbl = s.label.length > 24 ? s.label.slice(0, 21) + "..." : s.label;
    svgP.appendChild(el("text", { x: pad.l - 8, y: cy + 4, fill: "#e6ebf5", "font-size": 11, "text-anchor": "end" }, lbl));
    const r = el("rect", { x: pad.l, y: cy - bh / 2, width: Math.max(2, bw), height: bh, fill: s.color, rx: 3, opacity: 0.88 });
    r.addEventListener("mousemove", (ev) => {
      showTooltip(ev, s.label, [
        ["Toplam süre", fmtNs(s.entry.total_ns)],
        ["Pay", `%${share.toFixed(1)}`],
        ["Çağrı", fmtInt(s.entry.calls)],
      ]);
    });
    r.addEventListener("mouseleave", hideTooltip);
    svgP.appendChild(r);
    svgP.appendChild(el("text", { x: pad.l + bw + 6, y: cy + 4, fill: "#8b95ab", "font-size": 10.5 }, `%${share.toFixed(1)} (${fmtNs(s.entry.total_ns)})`));
  });

  // Sağ: Scatter (X = calls, Y = p99, R = total_ns)
  const sp = { l: 68, r: 24, t: 28, b: 44 };
  const sw = W - sp.l - sp.r, sh = H - sp.t - sp.b;
  svgS.appendChild(el("text", { x: sp.l, y: 16, fill: "#c5cde0", "font-size": 12.5, "font-weight": 600 }, "Çağrı Sayısı vs p99 (Boyut = Toplam Süre)"));

  const callsVals = visible.map((s) => Math.max(1, s.entry.calls));
  const p99Vals = visible.map((s) => Math.max(0.1, s.entry.percentiles_ns["99"]));
  const cLo = Math.pow(10, Math.floor(Math.log10(Math.min(...callsVals))));
  const cHi = Math.pow(10, Math.ceil(Math.log10(Math.max(...callsVals) * 1.5)));
  const yLo = Math.pow(10, Math.floor(Math.log10(Math.min(...p99Vals))));
  const yHi = Math.pow(10, Math.ceil(Math.log10(Math.max(...p99Vals) * 1.5)));

  const sx = (c) => {
    const den = Math.log10(cHi) - Math.log10(cLo);
    return den < 1e-6 ? sp.l + sw / 2 : sp.l + ((Math.log10(Math.max(cLo, c)) - Math.log10(cLo)) / den) * sw;
  };
  const sy = (y) => {
    const den = Math.log10(yHi) - Math.log10(yLo);
    return den < 1e-6 ? sp.t + sh / 2 : sp.t + sh * (1 - (Math.log10(Math.max(yLo, y)) - Math.log10(yLo)) / den);
  };

  for (let p = Math.floor(Math.log10(cLo)); p <= Math.ceil(Math.log10(cHi)); ++p) {
    const x = sx(Math.pow(10, p));
    svgS.appendChild(el("line", { x1: x, y1: sp.t, x2: x, y2: sp.t + sh, stroke: "#252b3a" }));
    svgS.appendChild(el("text", { x, y: sp.t + sh + 18, fill: "#8b95ab", "font-size": 10.5, "text-anchor": "middle" }, `10^${p}`));
  }
  for (let p = Math.floor(Math.log10(yLo)); p <= Math.ceil(Math.log10(yHi)); ++p) {
    const y = sy(Math.pow(10, p));
    svgS.appendChild(el("line", { x1: sp.l, y1: y, x2: sp.l + sw, y2: y, stroke: "#252b3a" }));
    svgS.appendChild(el("text", { x: sp.l - 8, y: y + 4, fill: "#8b95ab", "font-size": 10.5, "text-anchor": "end" }, fmtNs(Math.pow(10, p))));
  }
  svgS.appendChild(el("text", { x: sp.l + sw / 2, y: H - 8, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, "Çağrı sayısı (log)"));

  visible.forEach((s) => {
    const e = s.entry;
    const cx = sx(Math.max(1, e.calls));
    const cy = sy(Math.max(0.1, e.percentiles_ns["99"]));
    const r = 6 + 18 * Math.sqrt(e.total_ns / maxTot);
    const circ = el("circle", { cx, cy, r, fill: s.color, opacity: 0.65, stroke: s.color, "stroke-width": 1.6 });
    circ.addEventListener("mousemove", (ev) => {
      circ.setAttribute("opacity", "0.95");
      showTooltip(ev, s.label, [
        ["Çağrı", fmtInt(e.calls)],
        ["p50", fmtNs(e.percentiles_ns["50"])],
        ["p99", fmtNs(e.percentiles_ns["99"])],
        ["Toplam", fmtNs(e.total_ns)],
      ]);
    });
    circ.addEventListener("mouseleave", () => { circ.setAttribute("opacity", "0.65"); hideTooltip(); });
    svgS.appendChild(circ);
  });
}

// --- 5) Diff / Speedup ---
function metricVal(entry, key) {
  return key === "mean" ? entry.mean_ns : entry.percentiles_ns[key];
}

function renderDiff() {
  if (DATA.datasets.length < 2) return;
  const baseDs = DATA.datasets[Number(document.getElementById("diffBase").value)];
  const candDs = DATA.datasets[Number(document.getElementById("diffCand").value)];
  const metric = document.getElementById("diffMetric").value;

  const candMap = new Map(candDs.entries.map((e) => [e.name, e]));
  const pairs = [];
  baseDs.entries.forEach((be) => {
    const ce = candMap.get(be.name);
    if (!ce) return;
    const bv = metricVal(be, metric), cv = metricVal(ce, metric);
    const speedup = cv > 0 ? bv / cv : 1;
    const pct = bv > 0 ? ((cv - bv) / bv) * 100 : 0;
    pairs.push({ name: be.name, be, ce, bv, cv, speedup, pct });
  });

  const svg = document.getElementById("svgDiff");
  svg.innerHTML = "";
  const rowH = 42;
  const W = 1100, H = Math.max(200, 72 + pairs.length * rowH);
  svg.setAttribute("viewBox", `0 0 ${W} ${H}`);
  const pad = { l: 250, r: 160, t: 26, b: 36 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;

  if (!pairs.length) {
    svg.appendChild(el("text", { x: W / 2, y: H / 2, fill: "#8b95ab", "text-anchor": "middle" }, "İki dosyada ortak isimli giriş bulunamadı"));
    return;
  }

  const maxLog = Math.max(0.4, ...pairs.map((p) => Math.abs(Math.log2(Math.max(0.05, p.speedup)))));
  const xZero = pad.l + pw / 2;
  const xScale = (sp) => xZero + (Math.log2(Math.max(0.05, sp)) / (maxLog * 1.15)) * (pw / 2);

  svg.appendChild(el("line", { x1: xZero, y1: pad.t, x2: xZero, y2: pad.t + ph, stroke: "#8b95ab", "stroke-dasharray": "4,3" }));
  svg.appendChild(el("text", { x: xZero, y: pad.t + ph + 20, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, "1.0x (değişim yok)"));
  svg.appendChild(el("text", { x: pad.l + pw - 4, y: pad.t - 8, fill: "#34d399", "font-size": 11.5, "text-anchor": "end" }, "Daha hızlı →"));
  svg.appendChild(el("text", { x: pad.l + 4, y: pad.t - 8, fill: "#f87171", "font-size": 11.5 }, "← Daha yavaş"));

  pairs.forEach((p, i) => {
    const cy = pad.t + i * rowH + rowH / 2;
    const x = xScale(p.speedup);
    const col = p.speedup >= 1.03 ? "#34d399" : p.speedup <= 0.97 ? "#f87171" : "#8b95ab";
    const lbl = p.name.length > 34 ? p.name.slice(0, 31) + "..." : p.name;
    svg.appendChild(el("text", { x: pad.l - 12, y: cy + 4, fill: "#e6ebf5", "font-size": 12, "text-anchor": "end" }, lbl));
    const bx = Math.min(xZero, x), bw = Math.max(3, Math.abs(x - xZero));
    const bar = el("rect", { x: bx, y: cy - 11, width: bw, height: 22, fill: col, rx: 3, opacity: 0.85 });
    bar.addEventListener("mousemove", (ev) => {
      showTooltip(ev, `${p.name} (${metric === "mean" ? "ort" : "p" + metric})`, [
        [baseDs.label, fmtNs(p.bv)],
        [candDs.label, fmtNs(p.cv)],
        ["Hızlanma", `${p.speedup.toFixed(2)}x (${p.pct >= 0 ? "+" : ""}${p.pct.toFixed(1)}%)`],
      ]);
    });
    bar.addEventListener("mouseleave", hideTooltip);
    svg.appendChild(bar);
    const txt = `${p.speedup.toFixed(2)}x (${p.pct >= 0 ? "+" : ""}${p.pct.toFixed(1)}%)`;
    svg.appendChild(el("text", { x: pad.l + pw + 10, y: cy + 4, fill: col, "font-size": 12, "font-weight": 600 }, txt));
  });

  // Diff table
  const tbl = document.getElementById("diffTable");
  tbl.innerHTML = "";
  const thead = document.createElement("thead");
  thead.innerHTML = `<tr><th>İsim</th><th>p50 (baz → yeni)</th><th>p50 fark</th><th>p99 (baz → yeni)</th><th>p99 fark</th><th>p99.9 (baz → yeni)</th><th>p99.9 fark</th></tr>`;
  tbl.appendChild(thead);
  const tbody = document.createElement("tbody");
  pairs.forEach((p) => {
    const tr = document.createElement("tr");
    const tdName = document.createElement("td");
    tdName.textContent = p.name;
    tr.appendChild(tdName);
    ["50", "99", "99.9"].forEach((k) => {
      const bv = p.be.percentiles_ns[k], cv = p.ce.percentiles_ns[k];
      const sp = cv > 0 ? bv / cv : 1;
      const pct = bv > 0 ? ((cv - bv) / bv) * 100 : 0;
      const tdV = document.createElement("td");
      tdV.textContent = `${fmtNs(bv)} → ${fmtNs(cv)}`;
      const tdD = document.createElement("td");
      const cls = sp >= 1.03 ? "good" : sp <= 0.97 ? "bad" : "neutral";
      tdD.innerHTML = `<span class="badge ${cls}">${sp.toFixed(2)}x (${pct >= 0 ? "+" : ""}${pct.toFixed(1)}%)</span>`;
      tr.appendChild(tdV);
      tr.appendChild(tdD);
    });
    tbody.appendChild(tr);
  });
  tbl.appendChild(tbody);
}

// --- Sıralanabilir Metrik Tablosu ---
let sortKey = "total_ns", sortAsc = false;
function renderTable() {
  const tbl = document.getElementById("metricsTable");
  tbl.innerHTML = "";
  const cols = [
    ["label", "İsim"], ["calls", "Çağrı"], ["total_ns", "Toplam"], ["min_ns", "min"],
    ["mean_ns", "ort"], ["p50", "p50"], ["p90", "p90"], ["p99", "p99"], ["p999", "p99.9"], ["p9999", "p99.99"], ["max_ns", "max"]
  ];
  const valOf = (s, k) => {
    const e = s.entry;
    if (k === "label") return s.label;
    if (k === "p50") return e.percentiles_ns["50"];
    if (k === "p90") return e.percentiles_ns["90"];
    if (k === "p99") return e.percentiles_ns["99"];
    if (k === "p999") return e.percentiles_ns["99.9"];
    if (k === "p9999") return e.percentiles_ns["99.99"];
    return e[k];
  };

  const thead = document.createElement("thead");
  const htr = document.createElement("tr");
  cols.forEach(([k, lbl]) => {
    const th = document.createElement("th");
    th.textContent = lbl + (sortKey === k ? (sortAsc ? " ▲" : " ▼") : "");
    th.onclick = () => {
      if (sortKey === k) sortAsc = !sortAsc; else { sortKey = k; sortAsc = k === "label"; }
      renderTable();
    };
    htr.appendChild(th);
  });
  thead.appendChild(htr);
  tbl.appendChild(thead);

  const rows = [...SERIES].sort((a, b) => {
    const va = valOf(a, sortKey), vb = valOf(b, sortKey);
    const cmp = typeof va === "string" ? va.localeCompare(vb) : va - vb;
    return sortAsc ? cmp : -cmp;
  });

  const tbody = document.createElement("tbody");
  rows.forEach((s) => {
    const tr = document.createElement("tr");
    cols.forEach(([k], ci) => {
      const td = document.createElement("td");
      const v = valOf(s, k);
      if (ci === 0) {
        const sw = document.createElement("span");
        sw.className = "swatch";
        sw.style.cssText = `display:inline-block;margin-right:8px;vertical-align:middle;background:${s.color}`;
        td.appendChild(sw);
        td.appendChild(document.createTextNode(v));
      } else if (k === "calls") {
        td.textContent = fmtInt(v);
      } else {
        td.textContent = fmtNs(v);
      }
      tr.appendChild(td);
    });
    tbody.appendChild(tr);
  });
  tbl.appendChild(tbody);
}

function renderAllCharts() {
  renderPercentile();
  renderHist();
  renderSummary();
  renderBreakdown();
  renderDiff();
}

// --- Başlatma ---
renderHeader();
renderLegend();

const histSel = document.getElementById("histSelect");
SERIES.forEach((s) => {
  const o = document.createElement("option");
  o.value = s.idx;
  o.textContent = s.label;
  histSel.appendChild(o);
});

if (DATA.datasets.length >= 2) {
  document.getElementById("diffTabBtn").style.display = "";
  const db = document.getElementById("diffBase");
  const dc = document.getElementById("diffCand");
  DATA.datasets.forEach((ds, i) => {
    const ob = document.createElement("option"); ob.value = i; ob.textContent = ds.label; db.appendChild(ob);
    const oc = document.createElement("option"); oc.value = i; oc.textContent = ds.label; dc.appendChild(oc);
  });
  db.value = 0;
  dc.value = DATA.datasets.length - 1;
}

document.querySelectorAll(".tab").forEach((btn) => {
  btn.onclick = () => {
    document.querySelectorAll(".tab").forEach((b) => b.classList.remove("active"));
    document.querySelectorAll(".panel").forEach((p) => p.classList.remove("active"));
    btn.classList.add("active");
    document.getElementById("panel-" + btn.dataset.tab).classList.add("active");
  };
});

["pctLogY", "histSelect", "histZoom", "histLogY", "sumLogX", "sumShowMax", "diffBase", "diffCand", "diffMetric"]
  .forEach((id) => document.getElementById(id).addEventListener("change", renderAllCharts));

renderAllCharts();
renderTable();
</script>
</body>
</html>
"""

_TS_HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root { --bg:#0f1117; --surface:#171a23; --surface-2:#1f2430; --border:#2a3040; --text:#e6ebf5; --muted:#8b95ab; --accent:#5b9bff; }
* { box-sizing:border-box; }
body { margin:0; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif; background:var(--bg); color:var(--text); line-height:1.5; }
.wrap { max-width:1320px; margin:0 auto; padding:24px 20px 56px; }
header { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:baseline; gap:12px; border-bottom:1px solid var(--border); padding-bottom:14px; margin-bottom:18px; }
header h1 { margin:0; font-size:22px; font-weight:650; }
.pill { background:var(--surface); border:1px solid var(--border); color:var(--muted); font-size:12px; padding:4px 10px; border-radius:999px; }
.pill strong { color:var(--text); }
.cards { display:grid; grid-template-columns:repeat(auto-fit,minmax(180px,1fr)); gap:12px; margin-bottom:18px; }
.card { background:var(--surface); border:1px solid var(--border); border-radius:10px; padding:13px 15px; }
.card .label { font-size:12px; color:var(--muted); }
.card .value { font-size:20px; font-weight:650; font-variant-numeric:tabular-nums; margin-top:2px; }
.card .sub { font-size:11px; color:var(--muted); }
.panel { background:var(--surface); border:1px solid var(--border); border-radius:12px; padding:16px 18px; margin-bottom:18px; }
.panel-head { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:10px; margin-bottom:10px; }
.panel-head h2 { margin:0; font-size:16px; }
.panel-desc { margin:2px 0 0; font-size:12.5px; color:var(--muted); }
.controls { display:flex; flex-wrap:wrap; gap:10px; font-size:12.5px; color:var(--muted); align-items:center; }
label.toggle { display:inline-flex; align-items:center; gap:5px; cursor:pointer; user-select:none; }
svg.chart { display:block; width:100%; height:auto; background:#13161f; border-radius:8px; border:1px solid var(--border); }
.tt { position:fixed; pointer-events:none; display:none; z-index:999; background:rgba(15,17,23,0.96); border:1px solid #3f4a63; border-radius:8px; padding:8px 11px; font-size:12px; box-shadow:0 8px 24px rgba(0,0,0,0.45); font-variant-numeric:tabular-nums; }
.tt .t { font-weight:650; color:#fff; margin-bottom:4px; }
.tt .r { display:flex; justify-content:space-between; gap:14px; color:var(--muted); }
.tt .r span:last-child { color:var(--text); }
table { width:100%; border-collapse:collapse; font-size:12.5px; font-variant-numeric:tabular-nums; }
th, td { text-align:right; padding:7px 10px; border-bottom:1px solid var(--border); white-space:nowrap; }
th:first-child, td:first-child { text-align:left; }
th { color:var(--muted); font-weight:600; }
tr:hover td { background:rgba(91,155,255,0.06); }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <h1 id="pageTitle">__TITLE__</h1>
    <span class="pill" id="metaPill"></span>
  </header>
  <section class="cards" id="cards"></section>

  <section class="panel">
    <div class="panel-head">
      <div>
        <h2>Zaman İçinde Gecikme (Latency over Time)</h2>
        <p class="panel-desc">Isınma fazını, periyodik sıçramaları (GC/flush) ve yük değişimlerini zaman ekseninde izleyin.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="tsLogY" checked> Log Y</label>
        <label class="toggle"><input type="checkbox" id="tsShowMax" checked> max göster</label>
      </div>
    </div>
    <svg class="chart" id="svgLine" viewBox="0 0 1100 360"></svg>
  </section>

  <section class="panel">
    <div class="panel-head">
      <div>
        <h2>2D Gecikme Isı Haritası (Latency Heatmap)</h2>
        <p class="panel-desc">X = zaman, Y = gecikme (log), renk = örnek yoğunluğu (log ölçek — nadir kuyruk sıçramaları da görünür).</p>
      </div>
    </div>
    <svg class="chart" id="svgHeat" viewBox="0 0 1100 390"></svg>
  </section>

  <section class="panel" style="overflow-x:auto">
    <div class="panel-head"><h2>Zaman Dilimleri</h2></div>
    <table id="sliceTable"></table>
  </section>
</div>
<div class="tt" id="tt"></div>

<script>
const DATA = __PAYLOAD__;
const TS = DATA.ts;
const SLICES = TS.slices || [];

function fmtNs(ns) {
  if (!isFinite(ns)) return "-";
  if (ns >= 1e6) return (ns / 1e6).toFixed(2) + " ms";
  if (ns >= 1e3) return (ns / 1e3).toFixed(2) + " µs";
  return ns.toFixed(1) + " ns";
}
function fmtInt(n) { return Math.round(n).toLocaleString("tr-TR"); }
function el(tag, attrs = {}, text = null) {
  const n = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  if (text !== null) n.textContent = text;
  return n;
}
const tt = document.getElementById("tt");
function showTT(ev, title, rows) {
  tt.innerHTML = "";
  const t = document.createElement("div"); t.className = "t"; t.textContent = title; tt.appendChild(t);
  rows.forEach(([k, v]) => {
    const r = document.createElement("div"); r.className = "r";
    const s1 = document.createElement("span"); s1.textContent = k;
    const s2 = document.createElement("span"); s2.textContent = v;
    r.appendChild(s1); r.appendChild(s2); tt.appendChild(r);
  });
  tt.style.display = "block";
  let x = ev.clientX + 14, y = ev.clientY + 14;
  const b = tt.getBoundingClientRect();
  if (x + b.width > window.innerWidth - 8) x = ev.clientX - b.width - 14;
  if (y + b.height > window.innerHeight - 8) y = ev.clientY - b.height - 14;
  tt.style.left = Math.max(8, x) + "px";
  tt.style.top = Math.max(8, y) + "px";
}
function hideTT() { tt.style.display = "none"; }

// Inferno benzeri renk skalası (0..1 -> rgb)
const RAMP = [
  [21, 24, 36], [59, 15, 112], [140, 41, 129], [222, 73, 104], [254, 159, 109], [252, 253, 191]
];
function heatColor(t) {
  const clamped = Math.max(0, Math.min(1, t));
  const scaled = clamped * (RAMP.length - 1);
  const i = Math.min(RAMP.length - 2, Math.floor(scaled));
  const f = scaled - i;
  const c0 = RAMP[i], c1 = RAMP[i + 1];
  const r = Math.round(c0[0] + (c1[0] - c0[0]) * f);
  const g = Math.round(c0[1] + (c1[1] - c0[1]) * f);
  const b = Math.round(c0[2] + (c1[2] - c0[2]) * f);
  return `rgb(${r},${g},${b})`;
}

function renderMeta() {
  document.getElementById("metaPill").innerHTML =
    `<strong>${TS.name || "timeseries"}</strong> · ${TS.clock || "?"} (${(TS.ghz || 0).toFixed(3)} GHz) · dilim ${TS.slice_ms} ms · vergi ${(TS.overhead_ns || 0).toFixed(1)} ns`;
  const totalCalls = SLICES.reduce((a, s) => a + (s.calls || 0), 0);
  const nonEmpty = SLICES.filter((s) => s.calls > 0);
  const maxP99 = nonEmpty.length ? Math.max(...nonEmpty.map((s) => s.p99_ns)) : 0;
  const maxSpike = nonEmpty.length ? Math.max(...nonEmpty.map((s) => s.max_ns)) : 0;
  const durMs = SLICES.length * (TS.slice_ms || 0);
  const cards = document.getElementById("cards");
  [
    ["Toplam Ölçüm", fmtInt(totalCalls), `${SLICES.length} dilim (${durMs.toFixed(0)} ms)`],
    ["Dilim Genişliği", `${TS.slice_ms} ms`, TS.dropped ? `atlanan: ${fmtInt(TS.dropped)}` : "taşma yok"],
    ["Tepe p99", fmtNs(maxP99), "dilimler arası max"],
    ["En Büyük Sıçrama", fmtNs(maxSpike), "tekil max"],
  ].forEach(([l, v, sub]) => {
    const d = document.createElement("div");
    d.className = "card";
    d.innerHTML = `<div class="label"></div><div class="value"></div><div class="sub"></div>`;
    d.children[0].textContent = l;
    d.children[1].textContent = v;
    d.children[2].textContent = sub;
    cards.appendChild(d);
  });
}

function renderLine() {
  const svg = document.getElementById("svgLine");
  svg.innerHTML = "";
  const W = 1100, H = 360;
  const pad = { l: 82, r: 26, t: 28, b: 44 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  const nonEmpty = SLICES.filter((s) => s.calls > 0);
  if (!nonEmpty.length) return;

  const logY = document.getElementById("tsLogY").checked;
  const showMax = document.getElementById("tsShowMax").checked;
  const lines = [
    ["p50", "p50_ns", "#34d399"],
    ["p90", "p90_ns", "#5b9bff"],
    ["p99", "p99_ns", "#fbbf24"],
    ["p99.9", "p999_ns", "#f87171"],
  ];
  if (showMax) lines.push(["max", "max_ns", "#c084fc"]);

  let minY = Infinity, maxY = 0;
  nonEmpty.forEach((s) => {
    lines.forEach(([, k]) => {
      if (s[k] > 0) minY = Math.min(minY, s[k]);
      maxY = Math.max(maxY, s[k]);
    });
  });
  if (!isFinite(minY)) minY = 1;
  const yLo = logY ? Math.pow(10, Math.floor(Math.log10(Math.max(1, minY)))) : 0;
  const yHi = logY ? Math.pow(10, Math.ceil(Math.log10(Math.max(10, maxY)))) : maxY * 1.08;

  const tMax = Math.max(TS.slice_ms, (SLICES.length - 1) * TS.slice_ms);
  const xScale = (t) => pad.l + (t / tMax) * pw;
  const yScale = (y) => {
    if (logY) {
      const f = (Math.log10(Math.max(yLo, y)) - Math.log10(yLo)) / Math.max(1e-6, Math.log10(yHi) - Math.log10(yLo));
      return pad.t + ph * (1 - f);
    }
    return pad.t + ph * (1 - (y - yLo) / Math.max(1e-6, yHi - yLo));
  };

  // Grid X & Y
  for (let i = 0; i <= 6; ++i) {
    const tv = tMax * (i / 6);
    const x = xScale(tv);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 18, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, `${tv.toFixed(0)} ms`));
  }
  const yTicks = [];
  if (logY) { for (let p = Math.floor(Math.log10(yLo)); p <= Math.ceil(Math.log10(yHi)); ++p) yTicks.push(Math.pow(10, p)); }
  else { for (let i = 0; i <= 5; ++i) yTicks.push(yLo + (yHi - yLo) * (i / 5)); }
  yTicks.forEach((yv) => {
    const y = yScale(yv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#252b3a" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#8b95ab", "font-size": 11, "text-anchor": "end" }, fmtNs(yv)));
  });

  // Legend
  lines.forEach(([lbl, , col], i) => {
    const lx = pad.l + i * 78;
    svg.appendChild(el("line", { x1: lx, y1: 12, x2: lx + 16, y2: 12, stroke: col, "stroke-width": 2.4 }));
    svg.appendChild(el("text", { x: lx + 21, y: 16, fill: "#c5cde0", "font-size": 11.5 }, lbl));
  });

  lines.forEach(([, key, col]) => {
    let d = "";
    SLICES.forEach((s) => {
      if (!s.calls) return;
      d += `${d ? "L" : "M"}${xScale(s.t_ms).toFixed(1)},${yScale(Math.max(yLo, s[key])).toFixed(1)} `;
    });
    svg.appendChild(el("path", { d, fill: "none", stroke: col, "stroke-width": key === "max_ns" ? 1.4 : 2.0, opacity: key === "max_ns" ? 0.75 : 0.95 }));
  });

  const vline = el("line", { x1: 0, y1: pad.t, x2: 0, y2: pad.t + ph, stroke: "#5b9bff", "stroke-dasharray": "4,3", opacity: 0 });
  svg.appendChild(vline);
  const ov = el("rect", { x: pad.l, y: pad.t, width: pw, height: ph, fill: "transparent" });
  ov.addEventListener("mousemove", (ev) => {
    const r = svg.getBoundingClientRect();
    const mx = ((ev.clientX - r.left) / r.width) * W;
    const idx = Math.max(0, Math.min(SLICES.length - 1, Math.round(((mx - pad.l) / pw) * (SLICES.length - 1))));
    const s = SLICES[idx];
    const x = xScale(s.t_ms);
    vline.setAttribute("x1", x); vline.setAttribute("x2", x); vline.setAttribute("opacity", "0.75");
    showTT(ev, `t = ${s.t_ms.toFixed(1)} ms (n=${fmtInt(s.calls)})`, [
      ["p50", fmtNs(s.p50_ns)], ["p90", fmtNs(s.p90_ns)], ["p99", fmtNs(s.p99_ns)],
      ["p99.9", fmtNs(s.p999_ns)], ["max", fmtNs(s.max_ns)],
    ]);
  });
  ov.addEventListener("mouseleave", () => { vline.setAttribute("opacity", "0"); hideTT(); });
  svg.appendChild(ov);
}

function renderHeatmap() {
  const svg = document.getElementById("svgHeat");
  svg.innerHTML = "";
  const W = 1100, H = 390;
  const pad = { l: 82, r: 70, t: 22, b: 44 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  if (!SLICES.length) return;

  let yMin = Infinity, yMax = 0;
  SLICES.forEach((s) => (s.buckets || []).forEach(([u, c]) => {
    if (!c) return;
    if (u > 0) yMin = Math.min(yMin, u);
    yMax = Math.max(yMax, u);
  }));
  if (!isFinite(yMin) || yMax <= 0) return;
  const logLo = Math.floor(Math.log10(Math.max(1, yMin)) * 2) / 2;
  const logHi = Math.ceil(Math.log10(Math.max(10, yMax)) * 2) / 2;
  const nY = 44;
  const nX = SLICES.length;

  const grid = Array.from({ length: nY }, () => new Array(nX).fill(0));
  let maxCell = 1;
  SLICES.forEach((s, xi) => {
    (s.buckets || []).forEach(([u, c]) => {
      if (!c) return;
      const ly = Math.log10(Math.max(Math.pow(10, logLo), u));
      let yi = Math.floor(((ly - logLo) / Math.max(1e-6, logHi - logLo)) * nY);
      yi = Math.max(0, Math.min(nY - 1, yi));
      grid[yi][xi] += c;
      if (grid[yi][xi] > maxCell) maxCell = grid[yi][xi];
    });
  });

  const cw = pw / nX, ch = ph / nY;
  for (let yi = 0; yi < nY; ++yi) {
    const yLo = Math.pow(10, logLo + (yi / nY) * (logHi - logLo));
    const yHi = Math.pow(10, logLo + ((yi + 1) / nY) * (logHi - logLo));
    const py = pad.t + ph - (yi + 1) * ch;
    for (let xi = 0; xi < nX; ++xi) {
      const c = grid[yi][xi];
      if (!c) continue;
      const intensity = Math.log1p(c) / Math.log1p(maxCell);
      const rect = el("rect", {
        x: (pad.l + xi * cw).toFixed(2), y: py.toFixed(2),
        width: Math.max(1, cw + 0.3).toFixed(2), height: Math.max(1, ch + 0.3).toFixed(2),
        fill: heatColor(intensity)
      });
      const s = SLICES[xi];
      rect.addEventListener("mousemove", (ev) => {
        showTT(ev, `t = ${s.t_ms.toFixed(1)} ms`, [
          ["Gecikme bandı", `${fmtNs(yLo)} – ${fmtNs(yHi)}`],
          ["Örnek", `${fmtInt(c)} (%${s.calls ? ((c / s.calls) * 100).toFixed(2) : "0"})`],
        ]);
      });
      rect.addEventListener("mouseleave", hideTT);
      svg.appendChild(rect);
    }
  }

  // Eksenler
  for (let i = 0; i <= 6; ++i) {
    const idx = Math.round((nX - 1) * (i / 6));
    const x = pad.l + (idx + 0.5) * cw;
    svg.appendChild(el("text", { x, y: pad.t + ph + 18, fill: "#8b95ab", "font-size": 11, "text-anchor": "middle" }, `${SLICES[idx].t_ms.toFixed(0)} ms`));
  }
  for (let p = Math.ceil(logLo); p <= Math.floor(logHi); ++p) {
    const f = (p - logLo) / Math.max(1e-6, logHi - logLo);
    const y = pad.t + ph * (1 - f);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "rgba(255,255,255,0.12)", "stroke-dasharray": "3,3" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#8b95ab", "font-size": 11, "text-anchor": "end" }, fmtNs(Math.pow(10, p))));
  }

  // Sağda mini colorbar
  const cbX = pad.l + pw + 16, cbW = 14;
  for (let k = 0; k < 32; ++k) {
    const t = k / 31;
    svg.appendChild(el("rect", { x: cbX, y: pad.t + ph * (1 - (k + 1) / 32), width: cbW, height: ph / 32 + 0.5, fill: heatColor(t) }));
  }
  svg.appendChild(el("text", { x: cbX + cbW + 6, y: pad.t + 10, fill: "#8b95ab", "font-size": 10.5 }, fmtInt(maxCell)));
  svg.appendChild(el("text", { x: cbX + cbW + 6, y: pad.t + ph, fill: "#8b95ab", "font-size": 10.5 }, "1"));
}

function renderTable() {
  const tbl = document.getElementById("sliceTable");
  tbl.innerHTML = "<thead><tr><th>t (ms)</th><th>Çağrı</th><th>min</th><th>p50</th><th>p90</th><th>p99</th><th>p99.9</th><th>max</th></tr></thead>";
  const tb = document.createElement("tbody");
  SLICES.forEach((s) => {
    const tr = document.createElement("tr");
    [s.t_ms.toFixed(1), fmtInt(s.calls), fmtNs(s.min_ns), fmtNs(s.p50_ns), fmtNs(s.p90_ns), fmtNs(s.p99_ns), fmtNs(s.p999_ns), fmtNs(s.max_ns)]
      .forEach((txt) => { const td = document.createElement("td"); td.textContent = txt; tr.appendChild(td); });
    tb.appendChild(tr);
  });
  tbl.appendChild(tb);
}

renderMeta();
renderLine();
renderHeatmap();
renderTable();
document.getElementById("tsLogY").addEventListener("change", renderLine);
document.getElementById("tsShowMax").addEventListener("change", renderLine);
</script>
</body>
</html>
"""
