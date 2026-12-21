#!/usr/bin/env python3
"""Render folded stacks as an interactive HTML report or an SVG flame graph."""
import argparse
import json
from pathlib import Path


def parse_folded(path: str) -> list:
    """'a;b;c 12345' satırlarını [(frames_list, weight_ns), ...] olarak okur."""
    rows = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.rsplit(" ", 1)
            if len(parts) != 2:
                continue
            try:
                weight = int(parts[1])
            except ValueError:
                continue
            if weight <= 0:
                continue
            frames = [fr for fr in parts[0].split(";") if fr]
            if frames:
                rows.append((frames, weight))
    return rows


def build_tree(rows: list) -> dict:
    """Folded satırlarından hiyerarşik çağrı ağacı kurar."""
    root = {"name": "all", "self": 0, "total": 0, "children": {}}
    for frames, weight in rows:
        node = root
        node["total"] += weight
        for fr in frames:
            ch = node["children"].get(fr)
            if ch is None:
                ch = {"name": fr, "self": 0, "total": 0, "children": {}}
                node["children"][fr] = ch
            node = ch
            node["total"] += weight
        node["self"] += weight

    def to_list(n: dict) -> dict:
        kids = [to_list(c) for _, c in sorted(n["children"].items(), key=lambda kv: kv[0])]
        return {"name": n["name"], "self": n["self"], "total": n["total"], "children": kids}

    return to_list(root)


_FRAME_COLORS = ("#1b50ad", "#b12338", "#465976", "#174288", "#344458", "#91182b")


def _flame_color(name: str) -> str:
    return _FRAME_COLORS[sum(map(ord, name)) % len(_FRAME_COLORS)]


def _xml_escape(s: str) -> str:
    return (
        s.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )


def _fmt_ns(ns: float) -> str:
    if ns >= 1e9:
        return f"{ns / 1e9:.2f} s"
    if ns >= 1e6:
        return f"{ns / 1e6:.2f} ms"
    if ns >= 1e3:
        return f"{ns / 1e3:.2f} us"
    return f"{ns:.0f} ns"


def _visible_depth(node: dict, threshold: float) -> int:
    """Exclude levels whose frames are all too small to render."""
    return max((1 + _visible_depth(c, threshold) for c in node["children"]
                if c["total"] >= threshold), default=0)


def build_svg(tree: dict, title: str = "lat Flame Graph", width: int = 1200) -> str:
    """Saf vektör SVG Flame Graph üretir (sıfır bağımlılık)."""
    total = tree["total"]
    if total <= 0:
        raise SystemExit("error: no stack samples to display")

    row_h = 28
    pad_x = 12
    top_pad = 42
    bot_pad = 16
    inner_w = width - 2 * pad_x
    if inner_w <= 0:
        raise ValueError("Flame graph width must exceed the side margins")
    depth = _visible_depth(tree, .8 * total / inner_w)
    height = top_pad + (depth + 1) * row_h + bot_pad

    rects = []

    def walk(node: dict, level: int, x0: float):
        w = (node["total"] / total) * inner_w
        if w < 0.8:
            return
        y = top_pad + (depth - level) * row_h
        col = "#354257" if level == 0 else _flame_color(node["name"])
        pct = node["total"] / total * 100.0
        tip = (
            f"{node['name']} | total: {_fmt_ns(node['total'])} ({pct:.2f}%)"
            f" | self: {_fmt_ns(node['self'])}"
        )
        label = ""
        max_chars = int((w - 6) / 7.2)
        if max_chars >= 3:
            nm = node["name"]
            label = nm if len(nm) <= max_chars else nm[: max_chars - 2] + ".."

        rects.append(
            f'<g><title>{_xml_escape(tip)}</title>'
            f'<rect x="{x0:.2f}" y="{y}" width="{max(0.8, w - 0.6):.2f}" height="{row_h - 1}" '
            f'rx="2" fill="{col}" stroke="#090e17" stroke-width="0.5"/>'
            + (
                f'<text x="{x0 + 4:.2f}" y="{y + 17}" font-size="11" fill="#e8eef8" '
                f'font-family="monospace">{_xml_escape(label)}</text>'
                if label
                else ""
            )
            + "</g>"
        )
        cx = x0
        for ch in node["children"]:
            walk(ch, level + 1, cx)
            cx += (ch["total"] / total) * inner_w

    walk(tree, 0, float(pad_x))
    return (
        f'<?xml version="1.0" encoding="UTF-8"?>\n'
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}">\n'
        f'<rect width="100%" height="100%" fill="#090e17"/>\n'
        '<path d="M16 28l5-16h6l-5 16Z" fill="#fa3348"/>'
        '<path d="M25 28l5-16h6l-5 16Z" fill="#3078ff"/>'
        '<path d="M34 28l5-16h6l-5 16Z" fill="#b5c3d9"/>'
        f'<text x="{width / 2:.1f}" y="25" text-anchor="middle" fill="#e8eef8" '
        f'font-family="-apple-system,Segoe UI,sans-serif" font-size="17" font-style="italic" font-weight="800">'
        f'{_xml_escape(title)} (total {_fmt_ns(total)})</text>\n'
        + "\n".join(rects)
        + "\n</svg>\n"
    )


def build_html(tree: dict, title: str = "lat Flame Graph") -> str:
    """Build a self-contained flame graph with filtering, navigation and export."""
    if tree["total"] <= 0:
        raise SystemExit("error: no stack samples to display")
    payload = json.dumps({"title": title, "tree": tree, "colors": _FRAME_COLORS}, ensure_ascii=False).replace("</", "<\\/")
    return _FLAME_HTML.replace("__TITLE__", _xml_escape(title)).replace("__PAYLOAD__", payload)


def render_flamegraph(folded_path: str, output_path: str, title: str = "") -> None:
    rows = parse_folded(folded_path)
    if not rows:
        raise SystemExit(f"error: no valid folded stacks in '{folded_path}'")
    tree = build_tree(rows)
    ttl = title or f"lat Flame Graph — {Path(folded_path).name}"
    if output_path.lower().endswith(".svg"):
        Path(output_path).write_text(build_svg(tree, title=ttl), encoding="utf-8")
        print(f"Wrote (Flame Graph SVG): {output_path}")
    else:
        Path(output_path).write_text(build_html(tree, title=ttl), encoding="utf-8")
        print(f"Wrote (Flame Graph HTML): {output_path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folded", help="folded stacks produced by LAT_FLAMEGRAPH")
    ap.add_argument("-o", "--output", default="flamegraph.html", help="output file (.html or .svg)")
    ap.add_argument("--title", default="", help="custom title")
    args = ap.parse_args()
    render_flamegraph(args.folded, args.output, title=args.title)


_VIEW_JS = r"""
// Keep original references for navigation. Recompute inclusive time only
// when isolating stacks. Hiding a wrapper promotes its children in place.
function buildView(focus, match, isolate, hidden, withinMatch = false) {
  let matched = withinMatch ? focus.total : 0;
  function visit(source, parent, inside, start, caller) {
    const hit = source !== ROOT && match(source.name);
    if (hit && !inside) matched += source.total;
    const self = !isolate || hit || inside ? source.self : 0;
    const skip = parent && hidden.some(part => source.name.includes(part));
    const frame = {source, caller, hit, self, start, children:[]};
    let total = 0;
    for (const child of source.children) {
      total += visit(child, skip ? parent : frame, inside || hit, skip ? start + total : total, frame);
    }
    frame.total = total + self;
    if (!parent) return frame;
    if (!skip && frame.total) parent.children.push(frame);
    return frame.total;
  }
  return {root:visit(focus, null, withinMatch, 0, null), matched};
}

// Count recursive functions once per stack for inclusive time.
function rankFrames(root, minimum) {
  const byName = new Map(), active = new Set();
  function walk(frame) {
    if (!frame.total || frame.total < minimum) return;
    const name = frame.source.name;
    const nested = active.has(name);
    if (frame.source !== ROOT) {
      const row = byName.get(name) || {name, self:0, total:0, largest:frame};
      row.self += frame.self;
      if (!nested) row.total += frame.total;
      if (frame.total > row.largest.total) row.largest = frame;
      byName.set(name, row);
      active.add(name);
    }
    frame.children.forEach(walk);
    if (!nested && frame.source !== ROOT) active.delete(name);
  }
  walk(root);
  return [...byName.values()];
}

"""

_FLAME_HTML = r"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root { color-scheme:dark; --bg:#090e17; --surface:#101824; --border:#344359; --text:#e8eef8; --muted:#a6b5cc; --accent:#488aff; }
* { box-sizing: border-box; }
body { margin:0; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif; background:var(--bg); color:var(--text); }
.wrap { max-width:1360px; margin:0 auto; padding:20px 18px 48px; }
header { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:12px; border-bottom:1px solid var(--border); padding-bottom:14px; margin-bottom:14px; }
header h1::before {
  content:""; display:inline-block; width:.22em; height:.75em; transform:skewX(-17deg);
  background:#fa3348; box-shadow:.31em 0 #3078ff, .62em 0 #b5c3d9; margin-right:1em;
}
header h1 { margin:0; font: italic 850 clamp(22px, 3vw, 32px) system-ui, sans-serif; text-transform:uppercase; letter-spacing:-.04em; }
.bar { display:flex; flex-wrap:wrap; gap:8px; align-items:center; }
input[type=search] { background:var(--surface); border:1px solid var(--border); color:var(--text); border-radius:7px; padding:6px 11px; font-size:13px; width:240px; }
button { background:var(--surface); border:1px solid var(--border); color:var(--text); border-radius:7px; padding:6px 12px; font-size:12.5px; cursor:pointer; }
button:hover { border-color:var(--accent); }
button:disabled { opacity:.45; cursor:default; }
button:focus-visible, input:focus-visible, select:focus-visible { outline:2px solid #77beff; }
input, select { background:var(--surface); color:var(--text); border:1px solid var(--border); padding:7px; border-radius:5px; }
input[type=number] { width:78px; }
input[type=checkbox] { accent-color:#3279f0; }
.filters { display:flex; flex-wrap:wrap; align-items:center; gap:12px; padding-bottom:14px; }
label, .hint, #matchInfo, #status, #error { color:var(--muted); font-size:13px; line-height:1.5; }
label { display:flex; align-items:center; gap:5px; }
#error { color:#ff7785; }
#status { overflow-wrap:anywhere; }
#matchInfo { color:#83c3ff; font-variant-numeric:tabular-nums; }
.layout { display:grid; grid-template-columns:minmax(0, 1fr) 330px; gap:14px; align-items:start; }
.panel { min-width:0; border:1px solid var(--border); border-radius:6px; background:var(--surface); }
.toolbar { display:flex; flex-wrap:wrap; align-items:center; justify-content:space-between; gap:10px; padding:12px; border-bottom:1px solid var(--border); }
h2 { margin:0; font-size:16px; letter-spacing:-.02em; }
.chart-wrap { overflow:auto; max-height:68vh; }
svg { display:block; width:100%; height:auto; touch-action:pan-y; user-select:none; }
.frame { cursor:pointer; }
.frame.linked rect, .frame:hover rect { stroke:white; stroke-width:1.5; }
.hint { margin:0; padding:12px; }
#path { display:flex; gap:6px; overflow:auto; padding:12px; align-items:center; }
#path button { white-space:nowrap; max-width:220px; overflow:hidden; text-overflow:ellipsis; flex-shrink:0; }
#path button:last-child { background:#1b50ad; border-color:#3279f0; }
#hot { max-height:62vh; overflow:auto; }
.rank { width:100%; text-align:left; border:0; border-bottom:1px solid #263447; border-radius:0; padding:10px 12px; }
.rank:hover { background:#1c283b; }
.rank span { display:block; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; font:12px ui-monospace,monospace; }
.rank small { display:block; color:var(--muted); margin:6px 0; font-size:12px; font-variant-numeric:tabular-nums; }
.rank i { display:block; height:3px; background:#488aff; }
#scale { font:12px ui-monospace,monospace; }
#empty { padding:32px; text-align:center; color:var(--muted); }
@media(max-width:920px) { .layout { grid-template-columns:100%; } .wrap { padding:14px 10px; } }
.tt { position:fixed; pointer-events:none; display:none; z-index:999; background:#101824; border:1px solid #344359; border-radius:8px; padding:8px 11px; font-size:12px; max-width:440px; word-break:break-all; box-shadow:0 8px 24px rgba(0,0,0,.42); font-variant-numeric:tabular-nums; }
.tt .t { font-weight:650; color:#76baff; margin-bottom:4px; }
.tt .r { display:flex; justify-content:space-between; gap:14px; color:var(--muted); }
.tt .r span:last-child { color:var(--text); }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <h1 id="title">__TITLE__</h1>
    <div class="bar">
      <button id="saveSvg">Export SVG</button>
      <button id="savePng">Export PNG</button>
    </div>
  </header>
  <div class="filters">
    <input type="search" id="search" aria-label="Find a function" placeholder="Find a function…  /">
    <label><input id="regex" type="checkbox">Regex</label>
    <label><input id="case" type="checkbox">Match case</label>
    <label><input id="only" type="checkbox">Matching stacks only</label>
    <label title="Hide names containing these comma-separated strings. Their children remain visible.">Hide frames <input id="hide" size="16" placeholder="std::, libc++"></label>
    <label>Min time <input id="minTime" type="number" min="0" step="any" placeholder="0">
      <select id="unit" aria-label="Time unit"><option value="1">ns</option><option value="1000">µs</option><option value="1000000">ms</option></select>
    </label>
    <label title="Minimum frame share of the filtered focus. Smaller frames leave gaps.">Min share <input id="minShare" type="number" min="0" max="100" step="any" placeholder="0">%</label>
    <button id="clear">Clear filters</button>
  </div>
  <div id="error" role="alert"></div>
  <div class="layout">
    <section class="panel">
      <div class="toolbar">
        <div><div id="status"></div><div id="matchInfo" aria-live="polite"></div></div>
        <div class="bar">
          <button id="minus" aria-label="Zoom out">−</button><span id="scale"></span>
          <button id="plus" aria-label="Zoom in">+</button>
          <button id="resetBtn">Reset zoom</button>
        </div>
      </div>
      <nav id="path" aria-label="Focus path"></nav>
      <div class="chart-wrap"><svg id="svg" aria-label="Flame graph"></svg></div>
      <div id="empty" hidden>No frames match these filters.</div>
      <p class="hint">Click to focus. Scroll to zoom, drag to pan. Use the path above to go back.</p>
    </section>
    <aside class="panel">
      <div class="toolbar"><h2>Hot functions</h2>
        <select id="sort" aria-label="Sort functions"><option value="self">Self time</option><option value="total">Total time</option></select>
      </div>
      <div id="hot"></div>
      <p class="hint">Hover to locate a function. Click to focus its largest occurrence. Percentages use the selected time column.</p>
    </aside>
  </div>
</div>
<div class="tt" id="tt"></div>
<script>
const PAYLOAD = __PAYLOAD__;
const ROOT = PAYLOAD.tree;
const $ = id => document.getElementById(id);
const svg = $("svg");
let trail = [ROOT];
let view, rows, scale = 1, offset = 0;

function fmtNs(ns) {
  if (ns >= 1e9) return (ns / 1e9).toFixed(2) + " s";
  if (ns >= 1e6) return (ns / 1e6).toFixed(2) + " ms";
  if (ns >= 1e3) return (ns / 1e3).toFixed(2) + " µs";
  return Math.round(ns) + " ns";
}
function hashColor(name) {
  const sum = Array.from(name).reduce((v, ch) => v + ch.codePointAt(0), 0);
  return PAYLOAD.colors[sum % PAYLOAD.colors.length];
}
function el(tag, attrs = {}, text = null) {
  const n = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  if (text !== null) n.textContent = text;
  return n;
}
""" + _VIEW_JS + r"""const tt = document.getElementById("tt");
function showTT(ev, node) {
  const pAll = (node.total / ROOT.total) * 100;
  const pZoom = (node.total / view.root.total) * 100;
  tt.innerHTML = "";
  const t = document.createElement("div"); t.className = "t"; t.textContent = node.source.name; tt.appendChild(t);
  [
    ["Total (inclusive)", `${fmtNs(node.total)} (${pAll.toFixed(2)}%)`],
    ["Self time", `${fmtNs(node.self)} (${((node.self / ROOT.total) * 100).toFixed(2)}%)`],
    ["Share of view", `${pZoom.toFixed(2)}%`],
  ].forEach(([k, v]) => {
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

function focusFrame(frame) {
  const path = [];
  for (let current = frame; current.caller; current = current.caller) path.push(current.source);
  trail.push(...path.reverse());
  refresh();
}

function renderRanks() {
  const key = $("sort").value;
  const box = $("hot");
  box.replaceChildren();
  box.scrollTop = 0;
  rows.sort((a,b) => b[key] - a[key] || b.total - a.total || a.name.localeCompare(b.name));
  let index = 0;
  function more() {
    const end = Math.min(index + 100, rows.length);
    while (index < end) {
      const row = rows[index++];
      const button = document.createElement("button");
      button.className = "rank";
      button.title = row.name;
      const label = document.createElement("span");
      label.textContent = row.name;
      const detail = document.createElement("small");
      detail.textContent = `Self ${fmtNs(row.self)}   ·   Total ${fmtNs(row.total)}   ·   ${(100*row[key]/view.root.total).toFixed(2)}%`;
      const bar = document.createElement("i");
      bar.style.width = (100 * row[key] / view.root.total) + "%";
      button.append(label, detail, bar);
      button.onmouseenter = () => {
        for (const g of svg.querySelectorAll(".frame")) {
          g.classList.toggle("linked", g.getAttribute("aria-label") === row.name);
        }
      };
      button.onmouseleave = () => {
        svg.querySelectorAll(".linked").forEach(g => g.classList.remove("linked"));
      };
      button.onclick = () => focusFrame(row.largest);
      box.append(button);
    }
    if (index < rows.length) {
      const next = document.createElement("button");
      next.textContent = "Show more";
      next.onclick = () => { next.remove(); more(); };
      box.append(next);
    }
  }
  more();
}

function refresh() {
  hideTT();
  $("error").textContent = "";
  const query = $("search").value.trim();
  const sensitive = $("case").checked;
  const normalize = s => sensitive ? s : s.toLowerCase();
  const needle = normalize(query);
  let match = name => !!query && normalize(name).includes(needle);
  if (query && $("regex").checked) {
    try {
      const expression = new RegExp(query, sensitive ? "" : "i");
      match = name => expression.test(name);
    } catch {
      $("error").textContent = "Invalid regular expression. Showing the previous view.";
      return;
    }
  }
  if (!$("minShare").validity.valid || !$("minTime").validity.valid) {
    $("error").textContent = "Enter a nonnegative time and a share between 0 and 100%. Showing the previous view.";
    return;
  }
  const hidden = $("hide").value.split(",").map(s => s.trim()).filter(Boolean);
  const focus = trail[trail.length - 1];
  const isolate = !!query && $("only").checked;
  // A descendant of an isolated match still belongs to the selected stacks.
  const withinMatch = isolate && trail.slice(1, -1).some(node => match(node.name));
  view = buildView(focus, match, isolate, hidden, withinMatch);
  view.minimum = Math.max($("minTime").value * $("unit").value,
                          view.root.total * ($("minShare").value / 100));
  rows = rankFrames(view.root, view.minimum);
  $("status").textContent = `${fmtNs(view.root.total)} in view · ${(100*view.root.total/ROOT.total).toFixed(2)}% of profile`;
  $("matchInfo").textContent = query
    ? `Matched ${fmtNs(view.matched)} · ${(100*view.matched/focus.total).toFixed(2)}% of focus`
    : `${rows.length} function${rows.length === 1 ? "" : "s"} · ${fmtNs(ROOT.total)} total`;
  const path = $("path");
  path.replaceChildren();
  trail.forEach((node, i) => {
    if (i && node !== focus && hidden.some(part => node.name.includes(part))) return;
    const button = document.createElement("button");
    button.textContent = i ? node.name : "All stacks";
    button.title = node.name;
    button.onclick = () => { trail.length = i + 1; refresh(); };
    path.append(button);
  });
  path.scrollLeft = path.scrollWidth;
  scale = 1;
  offset = 0;
  renderRanks();
  draw();
}

function draw() {
  hideTT();
  svg.replaceChildren();
  const empty = !rows.length;
  $("empty").hidden = !empty;
  $("saveSvg").disabled = $("savePng").disabled = empty;
  $("scale").textContent = Number(scale.toFixed(2)) + "×";
  $("minus").disabled = scale <= 1 || empty;
  $("plus").disabled = scale >= 1024 || empty;
  svg.style.display = empty ? "none" : "block";
  if (empty) return;
  const width = Math.max(1, svg.clientWidth), rowH = 29;
  const unit = width * scale / view.root.total;
  const minimum = Math.max(view.minimum, .65 / unit);
  const frames = [];
  let depth = 0;
  function layout(frame, level, start) {
    const left = (start * unit) - offset * width;
    const right = left + frame.total * unit;
    if (frame.total < minimum || right <= 0 || left >= width) return;
    const x = Math.max(left, 0);
    frames.push({frame, level, x, w:Math.min(width, right) - x});
    depth = Math.max(depth, level);
    for (const child of frame.children) layout(child, level + 1, start + child.start);
  }
  layout(view.root, 0, 0);
  const height = (depth + 1) * rowH + 12;
  svg.setAttribute("viewBox", `0 0 ${width} ${height}`);
  svg.append(el("rect", {width, height, fill:"#101824"}));
  for (const {frame, level, x, w} of frames) {
    const y = 6 + (depth - level) * rowH;
    const name = frame.source.name;
    const fill = frame.hit ? "#df213c" : frame.source === ROOT ? "#354257" : hashColor(name);
    const g = el("g", {class:"frame", "aria-label":name});
    g.append(el("rect", {x, y, width:Math.max(w*.7,w-1), height:rowH-1, rx:2, fill,
      stroke:frame.hit ? "#ffabb3" : "#090e17", "stroke-width":frame.hit ? 1.4 : .6}));
    const max = Math.floor((w-12)/7.5);
    if (max >= 3) {
      const label = name.length <= max ? name : name.slice(0, max-1) + "…";
      g.append(el("text", {x:x+5, y:y+18, "font-size":12, fill:"#f4f7ff",
        "font-family":"ui-monospace,Menlo,monospace", "pointer-events":"none"}, label));
    }
    g.onmousemove = event => { if (!drag) showTT(event, frame); };
    g.onmouseleave = hideTT;
    g.onclick = () => { if (!moved) focusFrame(frame); };
    svg.append(g);
  }
}

function zoom(factor, anchor=.5) {
  if (!rows.length) return;
  const next = Math.max(1, Math.min(1024, scale * factor));
  offset = Math.max(0, Math.min(next-1, (offset+anchor)*next/scale-anchor));
  scale = next;
  draw();
}
let drag = null, moved = false;
svg.addEventListener("wheel", event => {
  if (!event.deltaY || !rows.length) return;
  event.preventDefault();
  const bounds = svg.getBoundingClientRect();
  zoom(Math.exp(-Math.sign(event.deltaY)*.16), (event.clientX-bounds.left)/bounds.width);
}, {passive:false});
svg.onpointerdown = event => {
  moved = false;
  if (event.button === 0 && scale > 1) drag = {x:event.clientX, offset};
};
window.addEventListener("pointermove", event => {
  if (!drag) return;
  const dx = event.clientX - drag.x;
  if (!moved && Math.abs(dx) < 4) return;
  moved = true;
  offset = Math.max(0, Math.min(scale-1, drag.offset - dx/svg.clientWidth));
  draw();
});
window.addEventListener("pointerup", () => drag = null);
window.addEventListener("pointercancel", () => drag = null);
$("plus").onclick = () => zoom(2);
$("minus").onclick = () => zoom(.5);
function resetZoom() { trail = [ROOT]; refresh(); }
$("resetBtn").onclick = resetZoom;
$("sort").onchange = renderRanks;
document.querySelectorAll(".filters input, .filters select").forEach(input => {
  input.oninput = refresh;
});
$("clear").onclick = () => {
  for (const input of document.querySelectorAll(".filters input")) {
    if (input.type === "checkbox") input.checked = false;
    else input.value = "";
  }
  $("unit").value = "1";
  refresh();
};
window.addEventListener("resize", draw);
document.addEventListener("keydown", event => {
  if (event.ctrlKey || event.metaKey || event.altKey || event.target.matches("input,select")) return;
  if (event.key === "/") { event.preventDefault(); $("search").focus(); }
  if (event.key === "+" || event.key === "=") zoom(2);
  if (event.key === "-") zoom(.5);
  if (event.key === "0") resetZoom();
});

function download(blob, extension) {
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = "flamegraph." + extension;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 30000);
}

async function exportView(png) {
  const copy = svg.cloneNode(true);
  const {width,height} = svg.viewBox.baseVal;
  copy.setAttribute("width", width);
  copy.setAttribute("height", height);
  const blob = new Blob([new XMLSerializer().serializeToString(copy)], {type:"image/svg+xml"});
  if (!png) return download(blob, "svg");
  const url = URL.createObjectURL(blob);
  try {
    const image = new Image();
    image.src = url;
    await image.decode();
    const canvas = document.createElement("canvas");
    const ratio = Math.min(2, 8192/width, 8192/height);
    canvas.width = Math.ceil(width * ratio);
    canvas.height = Math.ceil(height * ratio);
    canvas.getContext("2d").drawImage(image, 0, 0, canvas.width, canvas.height);
    const result = await new Promise(resolve => canvas.toBlob(resolve));
    if (!result) throw new Error();
    download(result, "png");
  } catch {
    $("error").textContent = "PNG export failed. Try exporting SVG.";
  } finally {
    URL.revokeObjectURL(url);
  }
}
$("saveSvg").onclick = () => exportView(false);
$("savePng").onclick = () => exportView(true);
refresh();
</script>
</body>
</html>
"""

if __name__ == "__main__":
    main()
