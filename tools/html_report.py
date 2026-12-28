"""Offline performance reports with embedded SVG charts and data."""
import json
import math
from pathlib import Path


def _safe_json_for_script(obj) -> str:
    """JSON'ı <script> etiketi içinde güvenle gömülecek hale getirir."""
    return json.dumps(obj, ensure_ascii=False).replace("</", "<\\/")


def build_html_report(datasets: list, title: str = "lat Performance Report") -> str:
    """datasets: [{'label': str, 'meta': dict, 'entries': list}, ...] -> HTML metni."""
    payload = _safe_json_for_script({"title": title, "datasets": datasets})
    if any(ds.get("sources") for ds in datasets):
        # Source comments may contain HTML parser control sequences.
        payload = payload.replace("<", r"\u003c")
    safe_title = (
        title.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )
    template = _HTML_TEMPLATE
    if any(ds.get("sources") for ds in datasets):
        template = template.replace("// SOURCE_VIEW", Path(__file__).with_name("source_view.js").read_text(encoding="utf-8"))
    return template.replace("__TITLE__", safe_title).replace("__PAYLOAD__", payload)


def write_html_report(datasets: list, output_path: str, title: str = "lat Performance Report") -> None:
    html = build_html_report(datasets, title=title)
    Path(output_path).write_text(html, encoding="utf-8")


def write_timeline_html(doc: dict, output_path: str, title: str = "TimePoint Correlation") -> None:
    """Validate raw integer timestamps before embedding them in a portable report."""
    names, rows, rate = doc.get("names"), doc.get("ticks"), doc.get("ticks_per_ns")
    if doc.get("mode") != "timeline" or doc.get("version") != 1:
        raise ValueError("Expected a version 1 timeline")
    if (not isinstance(names, list) or len(names) < 2 or
            not all(isinstance(n, str) and n for n in names) or len(set(names)) != len(names)):
        raise ValueError("Expected at least two distinct checkpoint names")
    if type(rate) not in (int, float) or not 0 < rate <= 1e308 or not math.isfinite((2**64 - 1) / rate):
        raise ValueError("Invalid timeline ticks_per_ns")
    if not isinstance(rows, list) or not rows:
        raise ValueError("No complete iterations")
    for i, row in enumerate(rows, 1):
        if not isinstance(row, list) or len(row) != len(names):
            raise ValueError(f"Incomplete iteration {i}")
        previous = 0
        for value in row:
            if not (isinstance(value, str) and value.isascii() and value.isdecimal()
                    and len(value) <= 20 and previous <= int(value) < 2**64):
                raise ValueError(f"Invalid or decreasing tick in iteration {i}")
            previous = int(value)
    template = Path(__file__).with_name("timeline.html").read_text(encoding="utf-8")
    data = json.dumps(dict(doc, title=title), allow_nan=False).replace("<", r"\u003c")
    Path(output_path).write_text(template.replace("__TIMELINE__", data), encoding="utf-8")


def build_timeseries_html(ts_data: dict, title: str = "lat Time Series & Heatmap") -> str:
    """mode='timeseries' JSON verisinden etkileşimli Latency-over-Time + 2D Heatmap HTML üretir."""
    payload = _safe_json_for_script({"title": title, "ts": ts_data})
    safe_title = (
        title.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )
    return _TS_HTML_TEMPLATE.replace("__TITLE__", safe_title).replace("__PAYLOAD__", payload)


def write_timeseries_html(ts_data: dict, output_path: str, title: str = "lat Time Series & Heatmap") -> None:
    html = build_timeseries_html(ts_data, title=title)
    Path(output_path).write_text(html, encoding="utf-8")


_AXIS_JS = r"""
function fmtNs(ns) {
  if (!Number.isFinite(ns)) return "–";
  const unit = ns >= 1e6 ? 1e6 : ns >= 1000 ? 1000 : 1;
  return Number((ns / unit).toPrecision(7)) + (unit === 1 ? " ns" : unit === 1000 ? " µs" : " ms");
}

// Pad in display space, so tightly clustered samples still fill the plot.
function axis(min, max, log, steps = 5, margin = .08) {
  const transform = v => log ? Math.log10(Math.max(.1, v)) : v;
  const inverse = v => log ? 10 ** v : v;
  const a = transform(min), b = Math.max(a, transform(max));
  const pad = (b - a) * margin || (log ? .04 : Math.max(.1, a * .05));
  const lo = log ? a - pad : Math.max(0, a - pad);
  const span = b + pad - lo;
  // Prefer round ticks, keeping enough digits to distinguish narrow ranges.
  const ticks = [];
  if (log && span >= .7) {
    const step = Math.ceil(span / (steps + 1));
    for (let p = Math.ceil(lo); p <= lo + span; p += step) ticks.push(10 ** p);
    if (ticks.length < 3) {
      ticks.length = 0;
      for (let i = 0; i <= steps; i++) ticks.push(inverse(lo + span * i / steps));
    }
  } else {
    const low = inverse(lo), high = inverse(lo + span);
    const raw = (high - low) / steps;
    const base = 10 ** Math.floor(Math.log10(raw));
    const step = base * ([1, 2, 2.5, 5].find(n => n * base >= raw) || 10);
    for (let i = 0; i <= steps; i++) {
      const tick = (Math.ceil(low / step) + i) * step;
      if (tick > high) break;
      ticks.push(tick);
    }
  }
  return {
    scale: v => (transform(v) - lo) / span,
    ticks,
  };
}

function shortName(name, length) {
  const left = Math.floor(length / 2);
  return name.length <= length ? name : name.slice(0, left) + "…" + name.slice(1 + left - length);
}
"""

_REPORT_STYLE = r"""
body { accent-color:#76baff; font-variant-numeric:tabular-nums; }
.card .label { text-transform:uppercase; font-size:11px; font-weight:700; letter-spacing:.09em; }
.card:nth-child(3) .value { color:#77beff; }
.card:last-child .value { color:#ff6170; }
.panel-head h2 { border-left:3px solid #347fff; padding-left:10px; }
.panel, .table-panel { box-shadow:inset 0 1px #455771; }
.card + .card { border-left:1px solid var(--border); }
.cards { gap:0; border-bottom:1px solid var(--border); padding-bottom:16px; }
.card { background:none; border:0; border-radius:0; padding:4px 12px; min-width:0; }
.card .value { font-size:25px; letter-spacing:-.04em; color:#e8eef8; }
.card .sub { overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }
.panel, .table-panel { border-radius:5px; overflow:auto; }
.panel-head h2, .table-panel h2 { font-size:20px; letter-spacing:-.035em; }
svg.chart { border:0; min-width:860px; }
.grid-2 svg.chart { min-width:500px; }
.controls, .controls label, select { max-width:100%; }
.legend { display:grid; grid-template-columns:repeat(auto-fit,minmax(min(100%,305px),1fr)); max-height:108px; overflow:auto; }
.legend-item { color:var(--text); min-width:0; height:30px; }
.legend-item span:last-child { overflow:hidden; white-space:nowrap; text-overflow:ellipsis; }
.legend-item.hidden .swatch { background:transparent !important; border:1px solid var(--muted); }
#seriesTools { margin-bottom:16px; }
#seriesTools input { background:var(--surface); color:var(--text); border:1px solid var(--border); border-radius:8px; padding:7px 10px; }
#seriesTools input::placeholder { color:var(--muted); }
#seriesTools button:hover { border-color:#60bcff; }
.tooltip, .tt { overflow-wrap:anywhere; max-width:min(420px,90vw); }
.tt-row span:last-child { white-space:nowrap; }
@media(max-width:640px) {
  .wrap { padding:16px 10px; }
  .cards { grid-template-columns:repeat(2,minmax(0,1fr)); gap:12px; }
  .card, .card + .card { padding:0; border-left:none; }
  .card .value { font-size:21px; }
  .tabs { flex-wrap:nowrap; overflow:auto; white-space:nowrap; }
  .panel { padding:12px; }
}
"""

_HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root {
  color-scheme:dark;
  --bg: #090e17;
  --surface: #101824;
  --surface-2: #1c283b;
  --border: #344359;
  --text: #e8eef8;
  --muted: #a6b5cc;
  --accent: #488aff;
  --good: #60bcff;
  --bad: #ff5362;
  --warn: #d2dceb;
  --grid: #263447;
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
header h1::before {
  content:""; display:inline-block; width:.22em; height:.75em; transform:skewX(-17deg);
  background:#fa3348; box-shadow:.31em 0 #3078ff, .62em 0 #b5c3d9; margin-right:1em;
}
header h1 { margin:0; font: italic 850 clamp(22px, 3vw, 32px) system-ui, sans-serif; text-transform:uppercase; letter-spacing:-.04em; }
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
  border-radius: 4px;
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
  cursor: pointer;
  background: transparent;
  border: 0;
  border-bottom: 3px solid transparent;
  color: var(--muted);
  padding: 10px 12px;
  font: 650 14px  system-ui, sans-serif;
}
.tab:hover, .tab.active { color: #76baff; border-color: #f32c43; }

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
.legend-item.hidden { background: transparent; color: var(--muted); }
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
  background: #101824;
  border-radius: 8px;
  border: 1px solid var(--border);
}
.grid-2 {
  display: grid;
  grid-template-columns: repeat(auto-fit, minmax(min(460px, 100%), 1fr));
  gap: 16px;
}

.tooltip {
  position: fixed;
  pointer-events: none;
  z-index: 9999;
  background: #101824;
  border: 1px solid #344359;
  border-radius: 8px;
  padding: 8px 11px;
  font-size: 12px;
  color: var(--text);
  box-shadow: 0 8px 24px rgba(0,0,0,.42);
  display: none;
  max-width: 340px;
  font-variant-numeric: tabular-nums;
}
.tooltip .tt-title { font-weight: 650; margin-bottom: 4px; color: #76baff; }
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
  border-radius: 4px;
  font-size: 11px;
  font-weight: 600;
}
.badge.good { background: rgba(50,121,240,.18); color: var(--good); }
.badge.bad { background: rgba(248, 113, 113, 0.14); color: var(--bad); }
""" + _REPORT_STYLE + r"""</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1 id="pageTitle">__TITLE__</h1>
    </div>
    <div class="meta-pills" id="metaPills"></div>
  </header>

  <div id="timingTools" hidden>
    <label>Timing <select id="timingMode"><option value="corrected">Corrected</option><option value="raw">Raw</option></select></label>
    <span class="panel-desc">Corrected times estimate work after removing recording costs. Series without raw data stay unchanged.</span>
  </div>
  <section class="cards" id="summaryCards"></section>

  <nav class="tabs" id="tabs">
    <button class="tab active" data-tab="percentile">Percentiles</button>
    <button class="tab" data-tab="hist">Histogram</button>
    <button class="tab" data-tab="iterations" id="iterationsTab" style="display:none">Iterations</button>
    <button class="tab" data-tab="summary">Ranges</button>
    <button class="tab" data-tab="breakdown">Bottlenecks</button>
    <button class="tab" data-tab="diff" id="diffTabBtn" style="display:none">Compare runs</button>
  </nav>

  <div id="seriesTools">
    <div class="controls">
      <input type="search" id="search" placeholder="Find a function" aria-label="Find a function">
      <button class="btn" id="top">Top 6 by total time</button>
      <button class="btn" id="all">Show all</button>
      <button class="btn" id="clear">Clear selection</button>
      <span id="count" aria-live="polite"></span>
    </div>
    <div class="legend" id="globalLegend"></div>
  </div>

  <section class="panel active" id="panel-percentile">
    <div class="panel-head">
      <div>
        <h2>Latency by percentile</h2>
        <p class="panel-desc">Lower curves indicate faster calls. A steep rise on the right reveals slower requests in the tail.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="pctLogY" checked> Log Y</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgPercentile" viewBox="0 0 1100 480"></svg></div>
  </section>

  <section class="panel" id="panel-iterations">
    <div class="panel-head">
      <div>
        <h2>Latency by iteration</h2>
        <p class="panel-desc" id="iterationRange" aria-live="polite"></p>
      </div>
      <div class="controls">
        <label>Measurement <select id="iterationSelect"></select></label>
        <button class="btn" id="iterationPrev">Previous</button>
        <button class="btn" id="iterationNext">Next</button>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgIterations" viewBox="0 0 1100 380"></svg></div>
  </section>

  <section class="panel" id="panel-hist">
    <div class="panel-head">
      <div>
        <h2>Latency distribution</h2>
        <p class="panel-desc">Focus on the first 99.5% of samples to see where most calls cluster.</p>
      </div>
      <div class="controls">
        <label>Function <select id="histSelect"></select></label>
        <label class="toggle"><input type="checkbox" id="histZoom" checked> Focus on p99.5</label>
        <label class="toggle"><input type="checkbox" id="histLogY"> Log Y</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgHist" viewBox="0 0 1100 440"></svg></div>
  </section>

  <section class="panel" id="panel-summary">
    <div class="panel-head">
      <div>
        <h2>Latency by function</h2>
        <p class="panel-desc">Compare the median with the slowest calls. Stacked dots indicate similar values.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="sumLogX" checked> Log X</label>
        <label class="toggle"><input type="checkbox" id="sumShowMax"> Show maximum</label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgSummary" viewBox="0 0 1100 420"></svg></div>
  </section>

  <section class="panel" id="panel-breakdown">
    <div class="panel-head">
      <div>
        <h2>Where time is spent</h2>
        <p class="panel-desc">Bars show the top 12 shares of selected time. Larger circles indicate more total time.</p>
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
        <h2>Performance by run</h2>
        <p class="panel-desc">A speedup above 1× means the candidate took less time than the baseline. N/A indicates a zero denominator. Only positive, finite ratios have a bar.</p>
      </div>
      <div class="controls">
        <label>Baseline <select id="diffBase"></select></label>
        <label>Candidate <select id="diffCand"></select></label>
        <label>Metric
          <select id="diffMetric">
            <option value="50">p50</option>
            <option value="90">p90</option>
            <option value="99" selected>p99</option>
            <option value="99.9">p99.9</option>
            <option value="mean">mean</option>
          </select>
        </label>
      </div>
    </div>
    <div class="chart-box"><svg class="chart" id="svgDiff" viewBox="0 0 1100 400"></svg></div>
    <div style="margin-top:14px; overflow-x:auto"><table id="diffTable"></table></div>
  </section>

  <div id="sourceHost"></div>
  <section class="table-panel">
    <h2>All measurements</h2>
    <table id="metricsTable"></table>
  </section>
</div>
<div class="tooltip" id="tooltip"></div>

<script>
const DATA = __PAYLOAD__;
const COLORS = ["#448aff", "#ff505d", "#e1e7f0", "#75d5ff", "#ffa6a5", "#94a6c0"];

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
      color: null,
      hidden: false,
      entry: e,
    });
  });
});

""" + _AXIS_JS + r"""function fmtInt(n) { return Math.round(n).toLocaleString("en-US"); }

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
  const rank = Math.max(1, Math.ceil(targetP * total / 100));
  let seen = 0;
  for (const [u, c] of buckets) {
    seen += c;
    if (seen >= rank) return u;
  }
  return buckets[buckets.length - 1][0];
}

function renderHeader() {
  const pills = document.getElementById("metaPills");
  pills.replaceChildren();
  DATA.datasets.forEach((ds) => {
    const m = ds.meta || {};
    const p = document.createElement("span");
    p.className = "pill";
    p.textContent = `${ds.label} · ${m.mode || "?"} · ${m.clock || "?"} (${(m.ghz || 0).toFixed(3)} GHz) · overhead ${(m.overhead_ns || 0).toFixed(1)} ns`;
    pills.appendChild(p);
    if (m.rejected || m.dropped || m.dropped_stacks) {
      const warning = document.createElement("span");
      warning.className = "pill";
      warning.style.color = "#ff929f";
      warning.textContent = ds.label + " · Partial capture · " + fmtInt(m.rejected || 0) +
        " rejected workers · " + fmtInt(m.dropped || 0) + " dropped calls · " +
        fmtInt(m.dropped_stacks || 0) + " dropped stack samples";
      pills.appendChild(warning);
    }
  });

  const cards = document.getElementById("summaryCards");
  cards.replaceChildren();
  const totalCalls = SERIES.reduce((a, s) => a + (s.entry.calls || 0), 0);
  const fastest = SERIES.reduce((best, s) => !best || s.entry.percentiles_ns["50"] < best.entry.percentiles_ns["50"] ? s : best, null);
  const worstTail = SERIES.reduce((best, s) => !best || s.entry.percentiles_ns["99.9"] > best.entry.percentiles_ns["99.9"] ? s : best, null);
  const items = [
    ["Functions", String(SERIES.length), `${DATA.datasets.length} input file${DATA.datasets.length === 1 ? "" : "s"}`],
    ["Total calls", fmtInt(totalCalls), "across all functions"],
    ["Lowest p50", fastest ? fmtNs(fastest.entry.percentiles_ns["50"]) : "-", fastest ? fastest.label : ""],
    ["Highest p99.9", worstTail ? fmtNs(worstTail.entry.percentiles_ns["99.9"]) : "-", worstTail ? worstTail.label : ""],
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

const search = document.getElementById("search");
const ranked = [...SERIES].sort((a, b) => b.entry.total_ns - a.entry.total_ns);
ranked.forEach((s, i) => { s.color = COLORS[i % COLORS.length]; });
function selectSeries(list) {
  const chosen = new Set(list);
  SERIES.forEach(s => { s.hidden = !chosen.has(s); });
  renderLegend();
  renderAllCharts();
}
document.getElementById("top").onclick = () => { search.value = ""; selectSeries(ranked.slice(0, 6)); };
document.getElementById("all").onclick = () => { search.value = ""; selectSeries(SERIES); };
document.getElementById("clear").onclick = () => { search.value = ""; selectSeries([]); };
search.oninput = () => {
  const query = search.value.trim().toLowerCase();
  selectSeries(SERIES.filter(s => s.label.toLowerCase().includes(query)));
};
if (ranked.length > 8) ranked.slice(6).forEach(s => { s.hidden = true; });

function renderLegend() {
  const box = document.getElementById("globalLegend");
  box.innerHTML = "";
  const count = SERIES.filter(s => !s.hidden).length;
  document.getElementById("count").textContent = `${count} / ${SERIES.length} selected`;
  ranked.forEach((s) => {
    if (!s.label.toLowerCase().includes(search.value.trim().toLowerCase())) return;
    const item = document.createElement("button");
    item.setAttribute("aria-pressed", !s.hidden);
    item.title = s.label;
    item.onmouseenter = () => {
      document.querySelectorAll("#svgPercentile [data-series]").forEach(path => {
        const active = Number(path.dataset.series) === s.idx;
        path.style.opacity = s.hidden || active ? 1 : .12;
        path.style.strokeWidth = active ? "3.5" : "";
      });
    };
    item.onmouseleave = () => {
      document.querySelectorAll("#svgPercentile [data-series]").forEach(path => { path.style.opacity = ""; path.style.strokeWidth = ""; });
    };
    item.className = "legend-item" + (s.hidden ? " hidden" : "");
    const sw = document.createElement("span");
    sw.className = "swatch";
    sw.style.background = s.color;
    const tx = document.createElement("span");
    tx.textContent = `${shortName(s.label, 38)} (n=${fmtInt(s.entry.calls)})`;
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

// --- 1) Percentiles ---
function renderPercentile() {
  const svg = document.getElementById("svgPercentile");
  svg.innerHTML = "";
  const W = 1100, H = 480;
  const pad = { l: 100, r: 60, t: 24, b: 48 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  const logY = document.getElementById("pctLogY").checked;

  const visible = ranked.filter((s) => !s.hidden && (s.entry.buckets || []).some(b => b[1] > 0));
  if (!visible.length) {
    svg.appendChild(el("text", { x: W / 2, y: H / 2, fill: "#a6b5cc", "text-anchor": "middle" }, "No data to display"));
    return;
  }

  let maxX = 10, minY = Infinity, maxY = 0;
  const curves = visible.map((s) => {
    const buckets = s.entry.buckets;
    const total = buckets.reduce((a, b) => a + b[1], 0);
    let seen = 0;
    const pts = [];
    function point(x, upper) {
      const y = logY ? Math.max(upper, 0.1) : upper;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;
      pts.push({ x, y, upper });
    }
    for (const [bound, count] of buckets) {
      if (!count) continue;
      const upper = Math.min(bound, s.entry.max_ns ?? bound);
      // Match percentile_curve on the log-tail axis. Bucket ends can skip p0 and p50.
      if (seen === 0) point(1, s.entry.min_ns ?? upper);
      if (2 * seen < total && total < 2 * (seen + count)) point(2, upper);
      seen += count;
      point(seen < total ? total / (total - seen) : total * 10, upper);
    }
    return { s, pts };
  });

  const maxPowX = Math.ceil(Math.log10(maxX));
  const xScale = (x) => pad.l + (Math.log10(Math.max(1, x)) / Math.max(1, maxPowX)) * pw;

  const yAxis = axis(minY, maxY, logY);
  const yScale = y => pad.t + ph * (1 - yAxis.scale(y));

  // X grid & ticks
  function tick(x, lbl) {
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#263447" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, lbl));
  }
  tick(xScale(1), "0%");
  if (xScale(2) - pad.l >= 30) tick(xScale(2), "50%");
  for (let k = 1; k <= maxPowX; ++k) {
    tick(xScale(10 ** k), k === 1 ? "90%" : k === 2 ? "99%" : "99." + "9".repeat(k - 2) + "%");
  }
  svg.appendChild(el("text", { x: pad.l + pw / 2, y: H - 8, fill: "#a6b5cc", "font-size": 12, "text-anchor": "middle" }, "Percentile (log tail scale)"));

  // Y grid & ticks
  const yTicks = yAxis.ticks;
  yTicks.forEach((yv) => {
    const y = yScale(yv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#263447" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#a6b5cc", "font-size": 11, "text-anchor": "end" }, fmtNs(yv)));
  });

  // Curves + hover markers
  curves.forEach(({ s, pts }) => {
    const d = pts.map((p, i) => `${i === 0 ? "M" : "L"}${xScale(p.x).toFixed(1)},${yScale(p.y).toFixed(1)}`).join(" ");
    const attrs = { "data-series": s.idx, fill: "none", stroke: s.color, "stroke-width": 2.2 };
    svg.appendChild(el("path", { ...attrs, d }));
  });

  // Interactive crosshair
  const vline = el("line", { x1: 0, y1: pad.t, x2: 0, y2: pad.t + ph, stroke: "#488aff", "stroke-dasharray": "4,3", opacity: 0 });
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

    const rows = curves.slice(0, 8).map(({ s, pts }) => {
      let best = pts[pts.length - 1];
      for (const p of pts) { if (p.x >= xVal) { best = p; break; } }
      return [shortName(s.label, 34), fmtNs(best.upper)];
    });
    if (curves.length > 8) rows.push(["Other functions", "+" + (curves.length - 8)]);
    showTooltip(ev, `Percentile ≈ p${pct.toFixed(pct >= 99 ? 3 : 1)}`, rows);
  });
  overlay.addEventListener("mouseleave", () => { vline.setAttribute("opacity", "0"); hideTooltip(); });
  svg.appendChild(overlay);
}

// --- 2) Histogram ---
function renderHist() {
  const svg = document.getElementById("svgHist");
  svg.innerHTML = "";
  const W = 1100, H = 440;
  const pad = { l: 90, r: 56, t: 42, b: 50 };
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
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#263447" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, fmtNs(xv)));
  }
  for (let i = 0; i <= 4; ++i) {
    const cv = logY ? Math.pow(10, Math.log10(maxCount + 1) * (i / 4)) - 1 : maxCount * (i / 4);
    const y = yScale(cv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#263447" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#a6b5cc", "font-size": 11, "text-anchor": "end" }, fmtInt(cv)));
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
        ["Range", `${fmtNs(lo)} – ${fmtNs(hi)}`],
        ["Samples", `${fmtInt(c)} (${((c / total) * 100).toFixed(2)}%)`],
      ]);
    });
    rect.addEventListener("mouseleave", () => { rect.setAttribute("opacity", "0.85"); hideTooltip(); });
    svg.appendChild(rect);
  });

  // p50 / p99 markers
  [
    ["p50", s.entry.percentiles_ns["50"], "#60bcff"],
    ["p99", s.entry.percentiles_ns["99"], "#ff5362"],
  ].forEach(([lbl, val, col], i) => {
    if (val < xMin || val > xMax) return;
    const x = xScale(val);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: col, "stroke-width": 1.6, "stroke-dasharray": "5,4" }));
    svg.appendChild(el("text", { x: pad.l + i * 165, y: 22, fill: col, "font-size": 11.5, "font-weight": 600 }, `${lbl}: ${fmtNs(val)}`));
  });

  if (tailCount > 0) {
    svg.appendChild(el("text", {
      x: pad.l + pw - 6, y: 22, fill: "#ff5362", "font-size": 11.5, "text-anchor": "end"
    }, `Outside range ${fmtInt(tailCount)} samples (max ${fmtNs(s.entry.max_ns)})`));
  }
}

function renderSummary() {
  const svg = document.getElementById("svgSummary");
  svg.innerHTML = "";
  const visible = SERIES.filter((s) => !s.hidden);
  const rowH = 56;
  const W = 1100, H = Math.max(220, 86 + visible.length * rowH);
  svg.setAttribute("viewBox", `0 0 ${W} ${H}`);
  const pad = { l: 250, r: 60, t: 32, b: 46 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;

  if (!visible.length) return;
  const logX = document.getElementById("sumLogX").checked;
  const showMax = document.getElementById("sumShowMax").checked;

  let minV = Infinity, maxV = 0;
  visible.forEach((s) => {
    const e = s.entry;
    minV = Math.min(minV, e.min_ns);
    const hi = showMax ? e.max_ns : e.percentiles_ns["99.9"];
    maxV = Math.max(maxV, hi);
  });
  const xAxis = axis(minV, maxV, logX);
  const xScale = x => pad.l + pw * xAxis.scale(x);

  // Grid
  const xTicks = xAxis.ticks;
  xTicks.forEach((xv) => {
    const x = xScale(xv);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#263447" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 20, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, fmtNs(xv)));
  });

  // Mini legend inside chart
  const lItems = [["p50", "#60bcff"], ["p90", "#488aff"], ["p99", "#d2dceb"], ["p99.9", "#ff5362"]];
  if (showMax) lItems.push(["max", "#ffa3a8"]);
  lItems.forEach(([txt, col], idx) => {
    const lx = pad.l + idx * 78;
    svg.appendChild(el("circle", { cx: lx, cy: 14, r: 4.5, fill: col }));
    svg.appendChild(el("text", { x: lx + 9, y: 18, fill: "#e8eef8", "font-size": 11.5 }, txt));
  });

  visible.forEach((s, idx) => {
    const e = s.entry, p = e.percentiles_ns;
    const cy = pad.t + idx * rowH + rowH / 2;
    const lbl = shortName(s.label, 28);
    svg.appendChild(el("text", { x: pad.l - 12, y: cy + 4, fill: "#e8eef8", "font-size": 12, "text-anchor": "end" }, lbl));

    const xMin = xScale(e.min_ns);
    const x50 = xScale(p["50"]), x90 = xScale(p["90"]), x99 = xScale(p["99"]), x999 = xScale(p["99.9"]);
    const xEnd = showMax ? xScale(e.max_ns) : x999;

    svg.appendChild(el("line", { x1: xMin, y1: cy, x2: xEnd, y2: cy, stroke: "#657690", "stroke-width": 2 }));

    svg.appendChild(el("line", { x1: x50, y1: cy, x2: x99, y2: cy, stroke: s.color, "stroke-width": 7, "stroke-linecap": "round", opacity: 0.7 }));

    const dots = [[x50, "#60bcff"], [x90, "#488aff"], [x99, "#d2dceb"], [x999, "#ff5362"]];
    if (showMax) dots.push([xScale(e.max_ns), "#ffa3a8"]);
    const crowded = dots.some(([x], i) => i && Math.abs(x - dots[i-1][0]) < 10);
    dots.forEach(([cx, col], i) => svg.appendChild(el("circle", {
      cx, cy: crowded ? cy + (i - (dots.length - 1) / 2) * 10 : cy, r: 4.5, fill: col, stroke: "#101824", "stroke-width": 1.2 })));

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

// --- 4) Bottlenecks (Pareto + Calls vs p99 Scatter) ---
function renderBreakdown() {
  const visible = SERIES.filter((s) => !s.hidden);
  const svgP = document.getElementById("svgPareto");
  const svgS = document.getElementById("svgScatter");
  svgP.innerHTML = "";
  svgS.innerHTML = "";
  if (!visible.length) return;

  // Pareto bars (total_ns)
  const sorted = [...visible].sort((a, b) => b.entry.total_ns - a.entry.total_ns).slice(0, 12);
  const totalSum = visible.reduce((a, s) => a + s.entry.total_ns, 0) || 1;
  const maxTot = sorted[0].entry.total_ns || 1;
  const W = 560, H = 400;
  const pad = { l: 175, r: 134, t: 28, b: 36 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  svgP.appendChild(el("text", { x: pad.l, y: 16, fill: "#e8eef8", "font-size": 12.5, "font-weight": 600 }, "Share of total time"));

  const rowH = ph / sorted.length;
  sorted.forEach((s, i) => {
    const y = pad.t + i * rowH;
    const bh = Math.max(8, Math.min(24, rowH * 0.65));
    const cy = y + rowH / 2;
    const bw = (s.entry.total_ns / maxTot) * pw;
    const share = (s.entry.total_ns / totalSum) * 100;
    const lbl = shortName(s.label, 20);
    svgP.appendChild(el("text", { x: pad.l - 8, y: cy + 4, fill: "#e8eef8", "font-size": 11, "text-anchor": "end" }, lbl));
    const r = el("rect", { x: pad.l, y: cy - bh / 2, width: bw, height: bh, fill: s.color, rx: 3, opacity: 0.88 });
    r.addEventListener("mousemove", (ev) => {
      showTooltip(ev, s.label, [
        ["Total time", fmtNs(s.entry.total_ns)],
        ["Share", `${share.toFixed(1)}%`],
        ["Calls", fmtInt(s.entry.calls)],
      ]);
    });
    r.addEventListener("mouseleave", hideTooltip);
    svgP.appendChild(r);
    svgP.appendChild(el("text", { x: pad.l + bw + 6, y: cy + 4, fill: "#a6b5cc", "font-size": 10.5 }, `${share.toFixed(1)}% (${fmtNs(s.entry.total_ns)})`));
  });

  const sp = { l: 96, r: 44, t: 28, b: 44 };
  const sw = W - sp.l - sp.r, sh = H - sp.t - sp.b;
  svgS.appendChild(el("text", { x: sp.l, y: 16, fill: "#e8eef8", "font-size": 12.5, "font-weight": 600 }, "Calls vs. p99 latency"));

  const callsVals = visible.map((s) => Math.max(1, s.entry.calls));
  const p99Vals = visible.map((s) => Math.max(0.1, s.entry.percentiles_ns["99"]));
  const calls = axis(Math.min(...callsVals), Math.max(...callsVals), true, 4, .14);
  const latency = axis(Math.min(...p99Vals), Math.max(...p99Vals), true, 5, .14);
  const sx = c => sp.l + sw * calls.scale(c);
  const sy = y => sp.t + sh * (1 - latency.scale(y));
  calls.ticks.forEach(v => {
    const x = sx(v);
    svgS.appendChild(el("line", { x1:x, y1:sp.t, x2:x, y2:sp.t+sh, stroke:"#263447" }));
    svgS.appendChild(el("text", { x, y:sp.t+sh+18, fill:"#a6b5cc", "font-size":11, "text-anchor":"middle" }, String(+v.toPrecision(7))));
  });
  latency.ticks.forEach(v => {
    const y = sy(v);
    svgS.appendChild(el("line", { x1:sp.l, y1:y, x2:sp.l+sw, y2:y, stroke:"#263447" }));
    svgS.appendChild(el("text", { x:sp.l-8, y:y+4, fill:"#a6b5cc", "font-size":11, "text-anchor":"end" }, fmtNs(v)));
  });
  svgS.appendChild(el("text", { x:sp.l+sw/2, y:H-8, fill:"#a6b5cc", "font-size":11, "text-anchor":"middle" }, "Calls (log)"));

  const clusters = new Map();
  visible.forEach(s => {
    const key = [s.entry.calls, s.entry.percentiles_ns["99"]].join("/");
    if (!clusters.has(key)) clusters.set(key, []);
    clusters.get(key).push(s);
  });
  // Scale all circles equally when several centers share a 40 px cell.
  const density = new Map();
  let peak = 1;
  clusters.forEach(([{entry}]) => {
    const cell = [sx(Math.max(1, entry.calls)), sy(entry.percentiles_ns["99"])]
      .map(v => Math.floor(v / 40)).join("/");
    const count = (density.get(cell) || 0) + 1;
    density.set(cell, count);
    peak = Math.max(peak, count);
  });
  const radius = Math.max(3, 19 / peak);
  clusters.forEach(group => {
    const s = group.reduce((a,b) => a.entry.total_ns > b.entry.total_ns ? a : b);
    const e = s.entry;
    const cx = sx(Math.max(1, e.calls));
    const cy = sy(Math.max(0.1, e.percentiles_ns["99"]));
    const r = Math.max(2, radius * Math.sqrt(e.total_ns / maxTot));
    const circ = el("circle", { cx, cy, r, fill: s.color, opacity: 0.65, stroke: s.color, "stroke-width": .8 });
    circ.addEventListener("mousemove", (ev) => {
      circ.setAttribute("opacity", "0.95");
      if (group.length > 1) {
        const rows = group.slice(0, 6).map(item => [shortName(item.label, 36), fmtNs(item.entry.total_ns)]);
        if (group.length > 6) rows.push(["Other functions", "+" + (group.length - 6)]);
        showTooltip(ev, `${group.length} functions · ${fmtInt(e.calls)} calls · p99 ${fmtNs(e.percentiles_ns["99"])}`, rows);
        return;
      }
      showTooltip(ev, s.label, [
        ["Calls", fmtInt(e.calls)],
        ["p50", fmtNs(e.percentiles_ns["50"])],
        ["p99", fmtNs(e.percentiles_ns["99"])],
        ["Total", fmtNs(e.total_ns)],
      ]);
    });
    circ.addEventListener("mouseleave", () => { circ.setAttribute("opacity", "0.65"); hideTooltip(); });
    svgS.appendChild(circ);
    if (group.length > 1) {
      svgS.appendChild(el("text", {x:cx, y:cy+4, "text-anchor":"middle", "font-size":11,
        "pointer-events":"none", fill:"#e8eef8", stroke:"#101824", "stroke-width":3,
        "paint-order":"stroke"}, String(group.length)));
    }
  });
}

// --- 5) Diff / Speedup ---
function comparison(bv, cv) {
  const speedup = cv > 0 ? bv / cv : null;
  const pct = bv > 0 ? Number((((cv - bv) / bv) * 100).toPrecision(3)) : null;
  const ratio = speedup === null ? "N/A" : Number(speedup.toPrecision(5)) + "×";
  const change = pct === null ? "N/A" : (pct > 0 ? "+" : "") + pct + "%";
  const label = bv === 0 && cv === 0 ? "Both 0 ns" : ratio + " (" + change + ")";
  const cls = bv > cv * 1.03 ? "good" : bv < cv * 0.97 ? "bad" : "neutral";
  return {label, cls, log: speedup > 0 && Number.isFinite(speedup) ? Math.log2(speedup) : null};
}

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
    pairs.push({ name: be.name, be, ce, bv, cv, ...comparison(bv, cv) });
  });

  const svg = document.getElementById("svgDiff");
  svg.innerHTML = "";
  const rowH = 42;
  const W = 1100, H = Math.max(200, 72 + pairs.length * rowH);
  svg.setAttribute("viewBox", `0 0 ${W} ${H}`);
  const pad = { l: 250, r: 160, t: 26, b: 36 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;

  document.getElementById("diffTable").replaceChildren();
  if (!pairs.length) {
    svg.appendChild(el("text", { x: W / 2, y: H / 2, fill: "#a6b5cc", "text-anchor": "middle" }, "No matching functions in these runs"));
    return;
  }

  const maxLog = pairs.reduce((largest, p) =>
    Math.max(largest, Math.abs(p.log ?? 0)), 0) || 1;
  const xZero = pad.l + pw / 2;
  const xScale = (log) => xZero + (log / (maxLog * 1.15)) * (pw / 2);

  svg.appendChild(el("line", { x1: xZero, y1: pad.t, x2: xZero, y2: pad.t + ph, stroke: "#a6b5cc", "stroke-dasharray": "4,3" }));
  svg.appendChild(el("text", { x: xZero, y: pad.t + ph + 20, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, "1.0x (no change)"));
  svg.appendChild(el("text", { x: pad.l + pw - 4, y: pad.t - 8, fill: "#60bcff", "font-size": 11.5, "text-anchor": "end" }, "Faster →"));
  svg.appendChild(el("text", { x: pad.l + 4, y: pad.t - 8, fill: "#ff5362", "font-size": 11.5 }, "← Slower"));

  pairs.forEach((p, i) => {
    const cy = pad.t + i * rowH + rowH / 2;
    const col = p.cls === "good" ? "#60bcff" : p.cls === "bad" ? "#ff5362" : "#a6b5cc";
    const lbl = shortName(p.name, 28);
    svg.appendChild(el("text", { x: pad.l - 12, y: cy + 4, fill: "#e8eef8", "font-size": 12, "text-anchor": "end" }, lbl));
    if (p.log === null) {
      svg.appendChild(el("text", { x: pad.l + 8, y: cy + 4, fill: col, "font-size": 12 }, fmtNs(p.bv) + " → " + fmtNs(p.cv)));
      svg.appendChild(el("text", { x: pad.l + pw + 10, y: cy + 4, fill: col, "font-size": 12 }, p.label));
      return;
    }
    const x = xScale(p.log);
    const bx = Math.min(xZero, x), bw = Math.abs(x - xZero);
    const bar = el("rect", { x: bx, y: cy - 11, width: bw, height: 22, fill: col, rx: 3, opacity: 0.85 });
    bar.addEventListener("mousemove", (ev) => {
      showTooltip(ev, `${p.name} (${metric === "mean" ? "mean" : "p" + metric})`, [
        [baseDs.label, fmtNs(p.bv)],
        [candDs.label, fmtNs(p.cv)],
        ["Speedup", p.label],
      ]);
    });
    bar.addEventListener("mouseleave", hideTooltip);
    svg.appendChild(bar);
    const txt = p.label;
    svg.appendChild(el("text", { x: pad.l + pw + 10, y: cy + 4, fill: col, "font-size": 12, "font-weight": 600 }, txt));
  });

  // Diff table
  const tbl = document.getElementById("diffTable");
  tbl.innerHTML = "";
  const thead = document.createElement("thead");
  thead.innerHTML = `<tr><th>Name</th><th>p50 (baseline → candidate)</th><th>p50 change</th><th>p99 (baseline → candidate)</th><th>p99 change</th><th>p99.9 (baseline → candidate)</th><th>p99.9 change</th></tr>`;
  tbl.appendChild(thead);
  const tbody = document.createElement("tbody");
  pairs.forEach((p) => {
    const tr = document.createElement("tr");
    const tdName = document.createElement("td");
    tdName.textContent = p.name;
    tr.appendChild(tdName);
    ["50", "99", "99.9"].forEach((k) => {
      const bv = p.be.percentiles_ns[k], cv = p.ce.percentiles_ns[k];
      const {label, cls} = comparison(bv, cv);
      const tdV = document.createElement("td");
      tdV.textContent = `${fmtNs(bv)} → ${fmtNs(cv)}`;
      const tdD = document.createElement("td");
      tdD.innerHTML = `<span class="badge ${cls}">${label}</span>`;
      tr.appendChild(tdV);
      tr.appendChild(tdD);
    });
    tbody.appendChild(tr);
  });
  tbl.appendChild(tbody);
}

// SOURCE_VIEW
let openSource = typeof sourceView === "function"
  ? sourceView(document.getElementById("sourceHost"), DATA.datasets, fmtNs) : null;
let sortKey = "total_ns", sortAsc = false;
function renderTable() {
  const tbl = document.getElementById("metricsTable");
  tbl.innerHTML = "";
  const cols = [
    ["label", "Name"], ["calls", "Calls"], ["total_ns", "Total"], ["min_ns", "min"],
    ["mean_ns", "mean"], ["p50", "p50"], ["p90", "p90"], ["p99", "p99"], ["p999", "p99.9"], ["p9999", "p99.99"], ["max_ns", "max"]
  ];
  if (SERIES.some(s => s.entry.raw)) {
    cols.push(["self_ns","Self"],["child_calls","Child calls"],["descendant_calls","Descendant calls"],
              ["instrumentation_overhead_ns","Overhead"],["overhead_ratio","Share"]);
  }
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
        if (openSource && s.entry.source_ref) {
          const link = document.createElement("button");
          link.textContent = v;
          link.className = "btn";
          link.onclick = () => openSource(s.entry);
          td.appendChild(link);
        } else td.appendChild(document.createTextNode(v));
      } else if (v == null) {
        td.textContent = "—";
      } else if (k === "overhead_ratio") {
        td.textContent = (100 * v).toFixed(1) + "%";
      } else if (["calls", "child_calls", "descendant_calls"].includes(k)) {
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

function setupIterations() {
  const series = SERIES.filter(s => Array.isArray(s.entry.samples_ns) && s.entry.samples_ns.length);
  if (!series.length) return;
  document.getElementById("iterationsTab").style.display = "";
  const select = document.getElementById("iterationSelect");
  const prev = document.getElementById("iterationPrev"), next = document.getElementById("iterationNext");
  const svg = document.getElementById("svgIterations");
  for (const s of series) {
    const option = document.createElement("option");
    option.textContent = s.label;
    select.appendChild(option);
  }
  const page = 256;
  let start = 0;
  function draw() {
    const s = series[select.selectedIndex];
    const all = s.entry.samples_ns;
    start = Math.min(start, Math.floor((all.length - 1) / page) * page);
    const values = all.slice(start, start + page);
    prev.disabled = start === 0;
    next.disabled = start + page >= all.length;
    const range = fmtInt(start + 1) + "–" + fmtInt(start + values.length);
    document.getElementById("iterationRange").textContent = "Iterations " + range +
      " · Retained " + fmtInt(all.length) + " of " + fmtInt(s.entry.calls) + " samples";
    svg.innerHTML = "";
    const left = 108, width = 944, bottom = 328;
    const scale = axis(0, Math.max(...values), false);
    const x = i => left + width * (values.length === 1 ? 0.5 : i / (values.length - 1));
    const y = v => bottom - 304 * scale.scale(v);
    const label = (px, py, text, anchor) => svg.appendChild(el("text",
      {x:px, y:py, fill:"#a6b5cc", "font-size":13, "text-anchor":anchor}, text));
    for (const v of scale.ticks) {
      svg.appendChild(el("line", {x1:left, x2:left+width, y1:y(v), y2:y(v), stroke:"#263447"}));
      label(left-12, y(v)+4, fmtNs(v), "end");
    }
    const stride = Math.max(1, Math.ceil(values.length / 8));
    label(x(0), bottom+24, fmtInt(start+1), "middle");
    for (let i = stride-1; i < values.length-1; i += stride) {
      if (x(i)-x(0) >= 80 && x(values.length-1)-x(i) >= 80)
        label(x(i), bottom+24, fmtInt(start+i+1), "middle");
    }
    if (values.length > 1) label(x(values.length-1), bottom+24, fmtInt(start+values.length), "middle");
    const points = values.map((v,i) => x(i).toFixed(2) + "," + y(v).toFixed(2)).join(" ");
    svg.appendChild(el("polyline", {points, fill:"none", stroke:"#448aff", "stroke-width":2}));
    const peak = values.indexOf(Math.max(...values));
    svg.appendChild(el("circle", {cx:x(peak), cy:y(values[peak]), r:4, fill:"#ff5362"}));
    const side = peak < values.length / 2 ? 1 : -1;
    label(x(peak)+side*10, y(values[peak])-9, "#" + fmtInt(start+peak+1) + " · " +
      fmtNs(values[peak]), side > 0 ? "start" : "end");
    const cursor = el("circle", {r:4, fill:"#e8eef8", opacity:0});
    svg.appendChild(cursor);
    const overlay = el("rect", {x:left, y:0, width, height:bottom, fill:"transparent"});
    overlay.addEventListener("mousemove", ev => {
      const rect = overlay.getBoundingClientRect();
      const fraction = Math.max(0, Math.min(1, (ev.clientX - rect.left) / rect.width));
      const i = Math.round(fraction * (values.length - 1));
      cursor.setAttribute("cx", x(i));
      cursor.setAttribute("cy", y(values[i]));
      cursor.setAttribute("opacity", 1);
      showTooltip(ev, "Iteration " + fmtInt(start+i+1), [[s.label, fmtNs(values[i])]]);
    });
    overlay.addEventListener("mouseleave", () => { cursor.setAttribute("opacity", 0); hideTooltip(); });
    svg.appendChild(overlay);
  }
  select.onchange = draw;
  prev.onclick = () => { start -= page; draw(); };
  next.onclick = () => { start += page; draw(); };
  draw();
}

function renderAllCharts() {
  renderPercentile();
  renderHist();
  renderSummary();
  renderBreakdown();
  renderDiff();
}

function setupTiming() {
  const pairs = SERIES.filter(s => s.entry.raw).map(s => [s.entry, {...s.entry}]);
  if (!pairs.length) return;
  document.getElementById("timingTools").hidden = false;
  const mode = document.getElementById("timingMode");
  mode.onchange = () => {
    for (const [entry, original] of pairs) {
      Object.assign(entry, mode.value === "raw" ? original.raw : original);
    }
    if (openSource) {
      const host = document.getElementById("sourceHost");
      host.replaceChildren();
      openSource = sourceView(host, DATA.datasets, fmtNs);
    }
    renderHeader();
    renderAllCharts();
    renderTable();
  };
}

setupTiming();
renderHeader();
renderLegend();
setupIterations();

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
    document.getElementById("seriesTools").hidden = ["hist", "iterations", "diff"].includes(btn.dataset.tab);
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
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root { color-scheme:dark; --bg:#090e17; --surface:#101824; --surface-2:#1c283b; --border:#344359; --text:#e8eef8; --muted:#a6b5cc; --accent:#488aff; }
* { box-sizing:border-box; }
body { margin:0; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif; background:var(--bg); color:var(--text); line-height:1.5; }
.wrap { max-width:1320px; margin:0 auto; padding:24px 20px 56px; }
header { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:baseline; gap:12px; border-bottom:1px solid var(--border); padding-bottom:14px; margin-bottom:18px; }
header h1::before {
  content:""; display:inline-block; width:.22em; height:.75em; transform:skewX(-17deg);
  background:#fa3348; box-shadow:.31em 0 #3078ff, .62em 0 #b5c3d9; margin-right:1em;
}
header h1 { margin:0; font: italic 850 clamp(22px, 3vw, 32px) system-ui, sans-serif; text-transform:uppercase; letter-spacing:-.04em; }
.pill { background:var(--surface); border:1px solid var(--border); color:var(--muted); font-size:12px; padding:4px 10px; border-radius:4px; }
.pill strong { color:var(--text); }
.cards { display:grid; grid-template-columns:repeat(auto-fit,minmax(180px,1fr)); gap:12px; margin-bottom:18px; }
.card { background:var(--surface); border:1px solid var(--border); border-radius:5px; padding:13px 15px; }
.card .label { font-size:12px; color:var(--muted); }
.card .value { font-size:20px; font-weight:650; font-variant-numeric:tabular-nums; margin-top:2px; }
.card .sub { font-size:11px; color:var(--muted); }
.panel { background:var(--surface); border:1px solid var(--border); border-radius:12px; padding:16px 18px; margin-bottom:18px; }
.panel-head { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:10px; margin-bottom:10px; }
.panel-head h2 { margin:0; font-size:16px; }
.panel-desc { margin:2px 0 0; font-size:12.5px; color:var(--muted); }
.controls { display:flex; flex-wrap:wrap; gap:10px; font-size:12.5px; color:var(--muted); align-items:center; }
label.toggle { display:inline-flex; align-items:center; gap:5px; cursor:pointer; user-select:none; }
svg.chart { display:block; width:100%; height:auto; background:#101824; border-radius:8px; border:1px solid var(--border); }
.tt { position:fixed; pointer-events:none; display:none; z-index:999; background:#101824; border:1px solid #344359; border-radius:8px; padding:8px 11px; font-size:12px; box-shadow:0 8px 24px rgba(0,0,0,.42); font-variant-numeric:tabular-nums; }
.tt .t { font-weight:650; color:#76baff; margin-bottom:4px; }
.tt .r { display:flex; justify-content:space-between; gap:14px; color:var(--muted); }
.tt .r span:last-child { color:var(--text); }
table { width:100%; border-collapse:collapse; font-size:12.5px; font-variant-numeric:tabular-nums; }
th, td { text-align:right; padding:7px 10px; border-bottom:1px solid var(--border); white-space:nowrap; }
th:first-child, td:first-child { text-align:left; }
th { color:var(--muted); font-weight:600; }
tr:hover td { background:rgba(91,155,255,0.06); }
""" + _REPORT_STYLE + r"""</style>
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
        <h2>Latency over time</h2>
        <p class="panel-desc">Look for warm-up periods, recurring spikes and changes in load.</p>
      </div>
      <div class="controls">
        <label class="toggle"><input type="checkbox" id="tsLogY" checked> Log Y</label>
        <label class="toggle"><input type="checkbox" id="tsShowMax" checked> Show maximum</label>
      </div>
    </div>
    <svg class="chart" id="svgLine" viewBox="0 0 1100 360"></svg>
  </section>

  <section class="panel">
    <div class="panel-head">
      <div>
        <h2>Latency heatmap</h2>
        <p class="panel-desc">Brighter cells contain more samples. Both latency and sample count use logarithmic scales.</p>
      </div>
    </div>
    <svg class="chart" id="svgHeat" viewBox="0 0 1100 390"></svg>
  </section>

  <section class="panel" style="overflow-x:auto">
    <div class="panel-head"><h2>Time slices</h2></div>
    <table id="sliceTable"></table>
  </section>
</div>
<div class="tt" id="tt"></div>

<script>
const DATA = __PAYLOAD__;
const TS = DATA.ts;
const SLICES = TS.slices || [];

""" + _AXIS_JS + r"""function fmtInt(n) { return Math.round(n).toLocaleString("en-US"); }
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

const RAMP = [
  [35,60,107], [40,95,206], [105,183,255], [240,246,255]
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

function formatMs(t) { return Number(t.toPrecision(8)).toString(); }

function renderMeta() {
  document.getElementById("metaPill").textContent =
    `${TS.name || "timeseries"} · ${TS.clock || "?"} (${(TS.ghz || 0).toFixed(3)} GHz) · slice ${TS.slice_ms} ms · overhead ${(TS.overhead_ns || 0).toFixed(1)} ns`;
  const totalCalls = SLICES.reduce((a, s) => a + (s.calls || 0), 0);
  const nonEmpty = SLICES.filter((s) => s.calls > 0);
  const maxP99 = nonEmpty.reduce((n, s) => Math.max(n, s.p99_ns), 0);
  const maxSpike = nonEmpty.reduce((n, s) => Math.max(n, s.max_ns), 0);
  const durMs = SLICES.length * (TS.slice_ms || 0);
  const cards = document.getElementById("cards");
  [
    ["Samples", fmtInt(totalCalls), `${SLICES.length} slices (${formatMs(durMs)} ms)`],
    ["Slice duration", `${TS.slice_ms} ms`, TS.dropped ? `Dropped ${fmtInt(TS.dropped)}` : "No dropped samples"],
    ["Peak p99", fmtNs(maxP99), "across time slices"],
    ["Maximum latency", fmtNs(maxSpike), "single sample"],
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
  const pad = { l: 100, r: 48, t: 28, b: 44 };
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  const nonEmpty = SLICES.filter((s) => s.calls > 0);
  if (!nonEmpty.length) return;

  const logY = document.getElementById("tsLogY").checked;
  const showMax = document.getElementById("tsShowMax").checked;
  const lines = [
    ["p50", "p50_ns", "#60bcff"],
    ["p90", "p90_ns", "#488aff"],
    ["p99", "p99_ns", "#d2dceb"],
    ["p99.9", "p999_ns", "#ff5362"],
  ];
  if (showMax) lines.push(["max", "max_ns", "#ffa3a8"]);

  let minY = Infinity, maxY = 0;
  nonEmpty.forEach((s) => {
    lines.forEach(([, k]) => {
      minY = Math.min(minY, s[k]);
      maxY = Math.max(maxY, s[k]);
    });
  });
  if (!isFinite(minY)) minY = 1;
  const tMax = Math.max(TS.slice_ms, (SLICES.length - 1) * TS.slice_ms) || 1;
  const xScale = (t) => pad.l + (t / tMax) * pw;
  const yAxis = axis(minY, maxY, logY);
  const yScale = y => pad.t + ph * (1 - yAxis.scale(y));

  // Grid X & Y
  for (let i = 0; i <= 6; ++i) {
    const tv = tMax * (i / 6);
    const x = xScale(tv);
    svg.appendChild(el("line", { x1: x, y1: pad.t, x2: x, y2: pad.t + ph, stroke: "#263447" }));
    svg.appendChild(el("text", { x, y: pad.t + ph + 18, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, `${formatMs(tv)} ms`));
  }
  const yTicks = yAxis.ticks;
  yTicks.forEach((yv) => {
    const y = yScale(yv);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "#263447" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#a6b5cc", "font-size": 11, "text-anchor": "end" }, fmtNs(yv)));
  });

  // Legend
  lines.forEach(([lbl, , col], i) => {
    const lx = pad.l + i * 78;
    svg.appendChild(el("line", { x1: lx, y1: 12, x2: lx + 16, y2: 12, stroke: col, "stroke-width": 2.4 }));
    svg.appendChild(el("text", { x: lx + 21, y: 16, fill: "#e8eef8", "font-size": 11.5 }, lbl));
  });

  lines.forEach(([, key, col]) => {
    let d = "";
    SLICES.forEach((s) => {
      if (!s.calls) return;
      d += `${d ? "L" : "M"}${xScale(s.t_ms).toFixed(1)},${yScale(s[key]).toFixed(1)} `;
    });
    if (nonEmpty.length === 1) {
      svg.appendChild(el("circle", {cx:xScale(nonEmpty[0].t_ms), cy:yScale(nonEmpty[0][key]), r:3, fill:col}));
    }
    svg.appendChild(el("path", { d, fill: "none", stroke: col, "stroke-dasharray": key === "max_ns" ? "6 4" : key === "p999_ns" ? "2 3" : "none", "stroke-width": key === "max_ns" ? 1.4 : 2.0, opacity: key === "max_ns" ? 0.75 : 0.95 }));
  });

  const vline = el("line", { x1: 0, y1: pad.t, x2: 0, y2: pad.t + ph, stroke: "#488aff", "stroke-dasharray": "4,3", opacity: 0 });
  svg.appendChild(vline);
  const ov = el("rect", { x: pad.l, y: pad.t, width: pw, height: ph, fill: "transparent" });
  ov.addEventListener("mousemove", (ev) => {
    const r = svg.getBoundingClientRect();
    const mx = ((ev.clientX - r.left) / r.width) * W;
    const idx = Math.max(0, Math.min(SLICES.length - 1, Math.round(((mx - pad.l) / pw) * (SLICES.length - 1))));
    const s = SLICES[idx];
    const x = xScale(s.t_ms);
    vline.setAttribute("x1", x); vline.setAttribute("x2", x); vline.setAttribute("opacity", "0.75");
    showTT(ev, `t = ${formatMs(s.t_ms)} ms (n=${fmtInt(s.calls)})`, [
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
  const pad = { l: 100, r: 98, t: 22, b: 44 };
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
  const logHi = Math.max(logLo + .5, Math.ceil(Math.log10(Math.max(1, yMax)) * 2) / 2);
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
        showTT(ev, `t = ${formatMs(s.t_ms)} ms`, [
          ["Latency range", `${fmtNs(yLo)} – ${fmtNs(yHi)}`],
          ["Samples", `${fmtInt(c)} (${s.calls ? ((c / s.calls) * 100).toFixed(2) : "0"}%)`],
        ]);
      });
      rect.addEventListener("mouseleave", hideTT);
      svg.appendChild(rect);
    }
  }

  // Axes
  const steps = Math.min(6, nX - 1);
  for (let i = 0; i <= steps; ++i) {
    const idx = Math.round((nX - 1) * i / (steps || 1));
    const x = pad.l + (idx + 0.5) * cw;
    svg.appendChild(el("text", { x, y: pad.t + ph + 18, fill: "#a6b5cc", "font-size": 11, "text-anchor": "middle" }, `${formatMs(SLICES[idx].t_ms)} ms`));
  }
  for (let p = logLo; p <= logHi; p += Math.max(.5, Math.ceil((logHi-logLo)/4)/2)) {
    const f = (p - logLo) / Math.max(1e-6, logHi - logLo);
    const y = pad.t + ph * (1 - f);
    svg.appendChild(el("line", { x1: pad.l, y1: y, x2: pad.l + pw, y2: y, stroke: "rgba(255,255,255,0.12)", "stroke-dasharray": "3,3" }));
    svg.appendChild(el("text", { x: pad.l - 10, y: y + 4, fill: "#a6b5cc", "font-size": 11, "text-anchor": "end" }, fmtNs(Math.pow(10, p))));
  }

  const cbX = pad.l + pw + 16, cbW = 14;
  for (let k = 0; k < 32; ++k) {
    const t = k / 31;
    svg.appendChild(el("rect", { x: cbX, y: pad.t + ph * (1 - (k + 1) / 32), width: cbW, height: ph / 32 + 0.5, fill: heatColor(t) }));
  }
  svg.appendChild(el("text", { x: cbX + cbW + 6, y: pad.t + 10, fill: "#a6b5cc", "font-size": 10.5 }, fmtInt(maxCell)));
  svg.appendChild(el("text", { x: cbX + cbW + 6, y: pad.t + ph, fill: "#a6b5cc", "font-size": 10.5 }, "1"));
}

function renderTable() {
  const tbl = document.getElementById("sliceTable");
  tbl.innerHTML = "<thead><tr><th>t (ms)</th><th>Calls</th><th>min</th><th>p50</th><th>p90</th><th>p99</th><th>p99.9</th><th>max</th></tr></thead>";
  const tb = document.createElement("tbody");
  SLICES.forEach((s) => {
    const tr = document.createElement("tr");
    [formatMs(s.t_ms), fmtInt(s.calls), fmtNs(s.min_ns), fmtNs(s.p50_ns), fmtNs(s.p90_ns), fmtNs(s.p99_ns), fmtNs(s.p999_ns), fmtNs(s.max_ns)]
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
