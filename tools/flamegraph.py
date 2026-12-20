#!/usr/bin/env python3
"""lat Mod B (.folded) çıktısından etkileşimli HTML ve saf SVG Flame Graph üretir.

Harici paket (matplotlib vb.) GEREKTİRMEZ.

Kullanım:
    LAT_FLAMEGRAPH=stacks.folded ./build/profile_demo_instr
    python3 tools/flamegraph.py stacks.folded -o flame.html   # etkileşimli (zoom + arama)
    python3 tools/flamegraph.py stacks.folded -o flame.svg    # saf vektör SVG
"""
import argparse
import hashlib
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


def _flame_color(name: str) -> str:
    """İsme deterministik Brendan Gregg alev rengi (kırmızı-turuncu-sarı)."""
    h = hashlib.md5(name.encode("utf-8", errors="ignore")).digest()
    v1, v2, v3 = h[0] / 255.0, h[1] / 255.0, h[2] / 255.0
    r = int(205 + 50 * v1)
    g = int(75 + 135 * v2)
    b = int(35 + 45 * v3)
    return f"rgb({r},{g},{b})"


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


def _max_depth(node: dict, depth: int = 0) -> int:
    if not node["children"]:
        return depth
    return max(_max_depth(c, depth + 1) for c in node["children"])


def build_svg(tree: dict, title: str = "lat Flame Graph", width: int = 1200) -> str:
    """Saf vektör SVG Flame Graph üretir (sıfır bağımlılık)."""
    total = tree["total"]
    if total <= 0:
        raise SystemExit("hata: flamegraph icin bos olmayan yigin verisi bulunamadi")

    row_h = 20
    pad_x = 12
    top_pad = 42
    bot_pad = 16
    depth = _max_depth(tree)
    height = top_pad + (depth + 1) * row_h + bot_pad
    inner_w = width - 2 * pad_x

    rects = []

    def walk(node: dict, level: int, x0: float):
        w = (node["total"] / total) * inner_w
        if w < 0.8:
            return
        y = top_pad + (depth - level) * row_h
        col = "#475569" if level == 0 else _flame_color(node["name"])
        pct = node["total"] / total * 100.0
        tip = (
            f"{node['name']} | toplam: {_fmt_ns(node['total'])} (%{pct:.2f})"
            f" | self: {_fmt_ns(node['self'])}"
        )
        label = ""
        max_chars = int((w - 6) / 6.6)
        if max_chars >= 3:
            nm = node["name"]
            label = nm if len(nm) <= max_chars else nm[: max_chars - 2] + ".."

        rects.append(
            f'<g><title>{_xml_escape(tip)}</title>'
            f'<rect x="{x0:.2f}" y="{y}" width="{max(0.8, w - 0.6):.2f}" height="{row_h - 1}" '
            f'rx="2" fill="{col}" stroke="#0f1117" stroke-width="0.5"/>'
            + (
                f'<text x="{x0 + 4:.2f}" y="{y + 14}" font-size="11" fill="#0f1117" '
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
        f'<rect width="100%" height="100%" fill="#0f1117"/>\n'
        f'<text x="{width / 2:.1f}" y="25" text-anchor="middle" fill="#e6ebf5" '
        f'font-family="-apple-system,Segoe UI,sans-serif" font-size="15" font-weight="600">'
        f'{_xml_escape(title)} (toplam {_fmt_ns(total)})</text>\n'
        + "\n".join(rects)
        + "\n</svg>\n"
    )


def build_html(tree: dict, title: str = "lat Flame Graph") -> str:
    """Tıkla-zoom + canlı arama + hover tooltip destekli tek-dosya HTML Flame Graph."""
    if tree["total"] <= 0:
        raise SystemExit("hata: flamegraph icin bos olmayan yigin verisi bulunamadi")
    payload = json.dumps({"title": title, "tree": tree}, ensure_ascii=False).replace("</", "<\\/")
    return _FLAME_HTML.replace("__TITLE__", _xml_escape(title)).replace("__PAYLOAD__", payload)


def render_flamegraph(folded_path: str, output_path: str, title: str = "") -> None:
    rows = parse_folded(folded_path)
    if not rows:
        raise SystemExit(f"hata: '{folded_path}' icinde gecerli folded yigin bulunamadi")
    tree = build_tree(rows)
    ttl = title or f"lat Flame Graph — {Path(folded_path).name}"
    if output_path.lower().endswith(".svg"):
        Path(output_path).write_text(build_svg(tree, title=ttl), encoding="utf-8")
        print(f"yazildi (Flame Graph SVG): {output_path}")
    else:
        Path(output_path).write_text(build_html(tree, title=ttl), encoding="utf-8")
        print(f"yazildi (Flame Graph HTML): {output_path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folded", help="LAT_FLAMEGRAPH ile üretilen .folded dosyası")
    ap.add_argument("-o", "--output", default="flamegraph.html", help="çıktı dosyası (.html veya .svg)")
    ap.add_argument("--title", default="", help="özel başlık")
    args = ap.parse_args()
    render_flamegraph(args.folded, args.output, title=args.title)


_FLAME_HTML = r"""<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>__TITLE__</title>
<style>
:root { --bg:#0f1117; --surface:#171a23; --border:#2a3040; --text:#e6ebf5; --muted:#8b95ab; --accent:#5b9bff; }
* { box-sizing: border-box; }
body { margin:0; font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif; background:var(--bg); color:var(--text); }
.wrap { max-width:1360px; margin:0 auto; padding:20px 18px 48px; }
header { display:flex; flex-wrap:wrap; justify-content:space-between; align-items:center; gap:12px; border-bottom:1px solid var(--border); padding-bottom:14px; margin-bottom:14px; }
header h1 { margin:0; font-size:20px; font-weight:650; }
.bar { display:flex; flex-wrap:wrap; gap:8px; align-items:center; }
input[type=search] { background:var(--surface); border:1px solid var(--border); color:var(--text); border-radius:7px; padding:6px 11px; font-size:13px; width:240px; }
button { background:var(--surface); border:1px solid var(--border); color:var(--text); border-radius:7px; padding:6px 12px; font-size:12.5px; cursor:pointer; }
button:hover { border-color:var(--accent); }
.info { display:flex; flex-wrap:wrap; justify-content:space-between; gap:10px; font-size:12.5px; color:var(--muted); margin-bottom:10px; background:var(--surface); border:1px solid var(--border); border-radius:8px; padding:8px 12px; font-variant-numeric:tabular-nums; }
.info strong { color:var(--text); }
.chart-wrap { background:#13161f; border:1px solid var(--border); border-radius:10px; padding:10px; overflow-x:auto; }
svg { display:block; width:100%; height:auto; }
.frame rect { cursor:pointer; transition:opacity 0.12s; }
.frame:hover rect { stroke:#fff; stroke-width:1.2; }
.frame.dim rect { opacity:0.25; }
.frame.match rect { fill:#a855f7 !important; }
.tt { position:fixed; pointer-events:none; display:none; z-index:999; background:rgba(15,17,23,0.96); border:1px solid #3f4a63; border-radius:8px; padding:8px 11px; font-size:12px; max-width:440px; word-break:break-all; box-shadow:0 8px 24px rgba(0,0,0,0.45); font-variant-numeric:tabular-nums; }
.tt .t { font-weight:650; color:#fff; margin-bottom:4px; }
.tt .r { display:flex; justify-content:space-between; gap:14px; color:var(--muted); }
.tt .r span:last-child { color:var(--text); }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <h1 id="title">__TITLE__</h1>
    <div class="bar">
      <input type="search" id="search" placeholder="Fonksiyon ara (ör. parse)...">
      <button id="resetBtn">Zoom Sıfırla</button>
    </div>
  </header>
  <div class="info">
    <div id="status">Bir kareye tıklayarak <strong>zoom</strong> yapın; üstteki veya alttaki karelere tıklayarak gezinin.</div>
    <div id="matchInfo"></div>
  </div>
  <div class="chart-wrap"><svg id="svg"></svg></div>
</div>
<div class="tt" id="tt"></div>
<script>
const PAYLOAD = __PAYLOAD__;
const ROOT = PAYLOAD.tree;
let zoomNode = ROOT;
let searchTerm = "";

function fmtNs(ns) {
  if (ns >= 1e9) return (ns / 1e9).toFixed(2) + " s";
  if (ns >= 1e6) return (ns / 1e6).toFixed(2) + " ms";
  if (ns >= 1e3) return (ns / 1e3).toFixed(2) + " µs";
  return Math.round(ns) + " ns";
}
function hashColor(name) {
  let h = 2166136261;
  for (let i = 0; i < name.length; ++i) h = Math.imul(h ^ name.charCodeAt(i), 16777619);
  const v1 = ((h >>> 0) % 256) / 255, v2 = ((h >>> 8) % 256) / 255, v3 = ((h >>> 16) % 256) / 255;
  return `rgb(${Math.round(205 + 50 * v1)},${Math.round(75 + 135 * v2)},${Math.round(35 + 45 * v3)})`;
}
function el(tag, attrs = {}, text = null) {
  const n = document.createElementNS("http://www.w3.org/2000/svg", tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, String(v));
  if (text !== null) n.textContent = text;
  return n;
}
function maxDepth(n, d = 0) {
  if (!n.children || !n.children.length) return d;
  return Math.max(...n.children.map((c) => maxDepth(c, d + 1)));
}
function findPath(cur, target, acc = []) {
  const next = [...acc, cur];
  if (cur === target) return next;
  for (const c of cur.children || []) {
    const r = findPath(c, target, next);
    if (r) return r;
  }
  return null;
}

const tt = document.getElementById("tt");
function showTT(ev, node) {
  const pAll = (node.total / ROOT.total) * 100;
  const pZoom = (node.total / zoomNode.total) * 100;
  tt.innerHTML = "";
  const t = document.createElement("div"); t.className = "t"; t.textContent = node.name; tt.appendChild(t);
  [
    ["Toplam (inclusive)", `${fmtNs(node.total)} (%${pAll.toFixed(2)})`],
    ["Kendi süresi (self)", `${fmtNs(node.self)} (%${((node.self / ROOT.total) * 100).toFixed(2)})`],
    ["Zoom içi pay", `%${pZoom.toFixed(2)}`],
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

function render() {
  const svg = document.getElementById("svg");
  svg.innerHTML = "";
  const W = 1280, rowH = 22, pad = 8;
  const innerW = W - pad * 2;
  const ancestors = findPath(ROOT, zoomNode) || [ROOT];
  const subDepth = maxDepth(zoomNode);
  const totalLevels = ancestors.length - 1 + subDepth;
  const H = (totalLevels + 1) * rowH + pad * 2;
  svg.setAttribute("viewBox", `0 0 ${W} ${H}`);

  const q = searchTerm.trim().toLowerCase();
  let matchedTotal = 0;

  function drawFrame(node, level, x, w, isAncestor, alreadyMatched) {
    if (w < 1.2) return;
    const y = pad + (totalLevels - level) * rowH;
    const matched = q.length > 0 && node.name.toLowerCase().includes(q);
    if (matched && !alreadyMatched && !isAncestor) matchedTotal += node.total;

    const g = el("g", { class: "frame" + (isAncestor ? " dim" : "") + (matched ? " match" : "") });
    const col = level === 0 ? "#475569" : hashColor(node.name);
    g.appendChild(el("rect", {
      x: x.toFixed(2), y, width: Math.max(1, w - 0.8).toFixed(2), height: rowH - 1.5,
      rx: 2.5, fill: col, stroke: "#0f1117", "stroke-width": 0.6
    }));
    const maxCh = Math.floor((w - 8) / 6.8);
    if (maxCh >= 3) {
      const txt = node.name.length <= maxCh ? node.name : node.name.slice(0, maxCh - 2) + "..";
      g.appendChild(el("text", {
        x: (x + 4).toFixed(2), y: y + 14.5, "font-size": 11.5, fill: "#0f1117",
        "font-family": "ui-monospace,SFMono-Regular,Menlo,monospace", "pointer-events": "none"
      }, txt));
    }
    g.addEventListener("mousemove", (ev) => showTT(ev, node));
    g.addEventListener("mouseleave", hideTT);
    g.addEventListener("click", () => { zoomNode = node; hideTT(); render(); });
    svg.appendChild(g);

    if (!isAncestor) {
      let cx = x;
      for (const ch of node.children || []) {
        const cw = (ch.total / zoomNode.total) * innerW;
        drawFrame(ch, level + 1, cx, cw, false, alreadyMatched || matched);
        cx += cw;
      }
    }
  }

  // Ata kareler (tam genişlik, tıklayıp geri çıkılabilir)
  for (let i = 0; i < ancestors.length - 1; ++i) {
    drawFrame(ancestors[i], i, pad, innerW, true, false);
  }
  drawFrame(zoomNode, ancestors.length - 1, pad, innerW, false, false);

  document.getElementById("status").innerHTML =
    `Odak: <strong>${zoomNode.name}</strong> · ${fmtNs(zoomNode.total)} (%${((zoomNode.total / ROOT.total) * 100).toFixed(2)} toplam)`;
  document.getElementById("matchInfo").innerHTML = q
    ? `Arama eşleşmesi: <strong>%${((matchedTotal / zoomNode.total) * 100).toFixed(2)}</strong> (${fmtNs(matchedTotal)})`
    : `Toplam süre: <strong>${fmtNs(ROOT.total)}</strong>`;
}

document.getElementById("search").addEventListener("input", (e) => { searchTerm = e.target.value; render(); });
document.getElementById("resetBtn").addEventListener("click", () => { zoomNode = ROOT; render(); });
render();
</script>
</body>
</html>
"""

if __name__ == "__main__":
    main()
