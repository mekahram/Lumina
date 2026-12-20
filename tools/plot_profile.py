#!/usr/bin/env python3
"""lat JSON çıktısından gecikme grafikleri ve etkileşimli HTML rapor üretir.

Kullanım:
    # 1) Klasik yüzdelik eğrisi ("kaç dokuz", varsayılan)
    python3 tools/plot_profile.py profil.json -o grafik.png

    # 2) Diğer grafik türleri (--kind):
    #    percentile : HdrHistogram tarzı log-kuyruk yüzdelik eğrisi (varsayılan)
    #    hist       : Dağılım histogramı (PDF — bimodal tepeler, p99.5 zoom)
    #    summary    : Yatay yüzdelik aralığı (min / p50 / p90 / p99 / p99.9)
    #    breakdown  : Darboğaz kırılımı (total_ns Pareto + calls vs p99 scatter)
    #    diff       : 2 dosya arası hızlanma / regresyon (v0.json vs v1.json)
    #    all        : Çok-panelli özet PNG/SVG/PDF panosu
    #    timeseries : Zaman serisi + 2D gecikme ısı haritası (mode="timeseries" JSON)
    #    heatmap    : Sadece 2D gecikme ısı haritası (mode="timeseries" JSON)
    python3 tools/plot_profile.py micro_v0.json --kind all -o pano.png
    python3 tools/plot_profile.py micro_v0.json micro_v2.json --kind diff -o speedup.png
    python3 tools/plot_profile.py ts.json --kind timeseries -o ts.png

    # 3) Tek-dosya etkileşimli HTML rapor (matplotlib GEREKTİRMEZ!)
    python3 tools/plot_profile.py micro_v0.json micro_v2.json -o rapor.html
    python3 tools/plot_profile.py ts.json -o ts.html

    # 4) Mod B Flame Graph (.folded -> etkileşimli HTML veya saf SVG, matplotlib GEREKTİRMEZ!)
    python3 tools/plot_profile.py stacks.folded -o flame.html
    python3 tools/plot_profile.py stacks.folded -o flame.svg

Gereksinim:
    HTML çıktı için ek paket gerekmez.
    PNG/SVG/PDF için: pip install matplotlib (veya: uv run --with matplotlib ...)
"""
import argparse
import json
import math
import sys
from pathlib import Path

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import flamegraph  # noqa: E402
import html_report  # noqa: E402


# --- Veri yükleme ve saf Python hesaplamalar (bağımlılıksız) ----------------

def fmt_ns(ns: float) -> str:
    if ns >= 1e6:
        return f"{ns / 1e6:.2f} ms"
    if ns >= 1e3:
        return f"{ns / 1e3:.2f} us"
    return f"{ns:.1f} ns"


def load_datasets(paths: list, only=None) -> list:
    """JSON dosyalarını yükler ve isteğe bağlı --only alt dize filtresi uygular."""
    datasets = []
    for path in paths:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        entries = []
        for e in data.get("entries", []):
            if only and not any(s in e.get("name", "") for s in only):
                continue
            entries.append(e)
        datasets.append({
            "path": path,
            "label": Path(path).name,
            "meta": {
                "mode": data.get("mode", ""),
                "clock": data.get("clock", ""),
                "ghz": data.get("ghz", 0.0),
                "overhead_ns": data.get("overhead_ns", 0.0),
                "hook_tax_ns": data.get("hook_tax_ns", 0.0),
            },
            "entries": entries,
        })
    return datasets


def flatten_entries(datasets: list) -> list:
    multi = len(datasets) > 1
    out = []
    for ds in datasets:
        prefix = f"{ds['label']}: " if multi else ""
        for e in ds["entries"]:
            out.append({"label": f"{prefix}{e['name']}", "dataset": ds["label"], "entry": e})
    return out


def percentile_curve(buckets):
    """[[üst_sınır_ns, adet], ...] -> (x = 1/(1-p), y = ns) noktaları."""
    total = sum(c for _, c in buckets)
    if total == 0:
        return [], []
    xs, ys, seen = [], [], 0
    for upper, count in buckets:
        seen += count
        p = seen / total
        if p >= 1.0:
            # son kova: eğriyi max'ta bitir (sonsuz yerine son dokuzun bir adım ötesi)
            p = 1.0 - 1.0 / (total * 10)
        xs.append(1.0 / (1.0 - p))
        ys.append(max(upper, 0.1))
    return xs, ys


def bucket_percentile(buckets, target_p: float) -> float:
    total = sum(c for _, c in buckets)
    if total == 0:
        return 0.0
    rank = max(1, math.ceil((target_p / 100.0) * total))
    seen = 0
    for upper, count in buckets:
        seen += count
        if seen >= rank:
            return float(upper)
    return float(buckets[-1][0])


def rebin_histogram(buckets, x_min: float, x_max: float, n_bins: int = 50):
    """Log-lineer lat kovalarını eşit genişlikli PDF kutularına toplar."""
    if not buckets or x_max <= x_min or n_bins < 1:
        return [], [], 0
    step = (x_max - x_min) / n_bins
    counts = [0] * n_bins
    tail = 0
    for upper, c in buckets:
        if upper > x_max:
            tail += c
            continue
        idx = int((upper - x_min) / step)
        idx = max(0, min(n_bins - 1, idx))
        counts[idx] += c
    centers = [x_min + (i + 0.5) * step for i in range(n_bins)]
    return centers, counts, tail


def compute_diff(base_ds: dict, cand_ds: dict, metric: str = "99") -> list:
    """İki veri kümesindeki ortak isimli girişler için hızlanma oranlarını hesaplar."""
    cand_map = {e["name"]: e for e in cand_ds["entries"]}
    rows = []
    for be in base_ds["entries"]:
        ce = cand_map.get(be["name"])
        if ce is None:
            continue
        bv = be["mean_ns"] if metric == "mean" else be["percentiles_ns"].get(metric, 0.0)
        cv = ce["mean_ns"] if metric == "mean" else ce["percentiles_ns"].get(metric, 0.0)
        speedup = (bv / cv) if cv > 0 else 1.0
        pct = ((cv - bv) / bv * 100.0) if bv > 0 else 0.0
        rows.append({
            "name": be["name"],
            "base": bv,
            "cand": cv,
            "speedup": speedup,
            "pct_change": pct,
        })
    return rows


# --- Matplotlib çizicileri --------------------------------------------------

def _draw_percentile(ax, items: list):
    max_x = 10.0
    plotted = 0
    for it in items:
        e = it["entry"]
        xs, ys = percentile_curve(e.get("buckets", []))
        if not xs:
            continue
        max_x = max(max_x, xs[-1])
        ax.plot(xs, ys, label=f"{it['label']}  (n={e['calls']:,})", linewidth=1.7)
        plotted += 1
    if plotted == 0:
        raise SystemExit("hata: cizilecek bos olmayan veri bulunamadi")

    ax.set_xscale("log")
    ax.set_yscale("log")
    ticks = [10 ** k for k in range(0, int(math.log10(max_x)) + 2)]

    def nines(k):
        return ["0", "90", "99"][k] if k < 3 else "99." + "9" * (k - 2)

    ax.set_xticks(ticks)
    ax.set_xticklabels([nines(k) for k in range(len(ticks))])
    ax.set_xlabel("yuzdelik (%)")
    ax.set_ylabel("gecikme (ns)")
    ax.set_title("Yuzdelik egrisi (kac dokuz)")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend(fontsize=8)


def _draw_summary(ax, items: list):
    if not items:
        raise SystemExit("hata: ozet cizilecek veri bulunamadi")
    y_pos = list(range(len(items)))
    labels = [it["label"] if len(it["label"]) <= 34 else it["label"][:31] + "..." for it in items]

    for y, it in zip(y_pos, items):
        e = it["entry"]
        p = e["percentiles_ns"]
        lo = max(e["min_ns"], 0.1)
        p50, p90, p99, p999 = max(p["50"], 0.1), max(p["90"], 0.1), max(p["99"], 0.1), max(p["99.9"], 0.1)
        ax.plot([lo, p999], [y, y], color="#94a3b8", linewidth=1.6, zorder=1)
        ax.plot([p50, p99], [y, y], color="#3b82f6", linewidth=6.0, solid_capstyle="round", alpha=0.65, zorder=2)
        ax.scatter([p50], [y], color="#10b981", s=38, zorder=3, label="p50" if y == 0 else None)
        ax.scatter([p90], [y], color="#2563eb", s=38, zorder=3, label="p90" if y == 0 else None)
        ax.scatter([p99], [y], color="#f59e0b", s=40, zorder=3, label="p99" if y == 0 else None)
        ax.scatter([p999], [y], color="#ef4444", s=40, zorder=3, label="p99.9" if y == 0 else None)

    ax.set_xscale("log")
    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.invert_yaxis()
    ax.set_xlabel("gecikme (ns, log)")
    ax.set_title("Yuzdelik araligi (min - p50 - p90 - p99 - p99.9)")
    ax.grid(True, axis="x", which="both", alpha=0.3)
    ax.legend(fontsize=8, loc="lower right")


def _draw_pareto(ax, items: list):
    ordered = sorted(items, key=lambda it: it["entry"]["total_ns"], reverse=True)[:12]
    if not ordered:
        return
    tot = sum(it["entry"]["total_ns"] for it in ordered) or 1.0
    labels = [it["label"] if len(it["label"]) <= 28 else it["label"][:25] + "..." for it in ordered]
    vals_ms = [it["entry"]["total_ns"] / 1e6 for it in ordered]
    y_pos = list(range(len(ordered)))

    bars = ax.barh(y_pos, vals_ms, color="#3b82f6", alpha=0.85)
    for bar, it in zip(bars, ordered):
        share = it["entry"]["total_ns"] / tot * 100.0
        ax.text(bar.get_width(), bar.get_y() + bar.get_height() / 2,
                f"  %{share:.1f} ({fmt_ns(it['entry']['total_ns'])})", va="center", fontsize=8)
    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.invert_yaxis()
    ax.set_xlim(0, max(vals_ms) * 1.32 if vals_ms else 1.0)
    ax.set_xlabel("toplam sure (ms)")
    ax.set_title("Darbogaz kirilimi (toplam sure payi)")
    ax.grid(True, axis="x", alpha=0.3)


def _draw_scatter(ax, items: list):
    if not items:
        return
    max_tot = max(it["entry"]["total_ns"] for it in items) or 1.0
    seen_pos = {}
    for it in items:
        e = it["entry"]
        calls = max(1, e["calls"])
        p99 = max(0.1, e["percentiles_ns"]["99"])
        size = 40 + 420 * (e["total_ns"] / max_tot)
        ax.scatter([calls], [p99], s=size, alpha=0.65, edgecolors="#1e293b", linewidths=0.8)
        short = it["label"] if len(it["label"]) <= 22 else it["label"][:19] + "..."
        key = (calls, round(p99, 1))
        slot = seen_pos.get(key, 0)
        seen_pos[key] = slot + 1
        # Çakışan noktaların etiketlerini dikeyde kaydırarak okunabilir tut.
        dy = 4 + (slot // 2 + 1) * 11 * (1 if slot % 2 == 1 else -1) if slot else 4
        ax.annotate(short, (calls, p99), textcoords="offset points", xytext=(8, dy), fontsize=7.5)
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("cagri sayisi (log)")
    ax.set_ylabel("p99 gecikme (ns, log)")
    ax.set_title("Cagri sayisi vs p99 (boyut = toplam sure)")
    ax.grid(True, which="both", alpha=0.3)


def _draw_diff(ax, base_ds: dict, cand_ds: dict, metric: str):
    rows = compute_diff(base_ds, cand_ds, metric=metric)
    if not rows:
        raise SystemExit("hata: iki dosyada ortak isimli giris bulunamadi")

    y_pos = list(range(len(rows)))
    labels = [r["name"] if len(r["name"]) <= 32 else r["name"][:29] + "..." for r in rows]
    log_vals = [math.log2(max(0.05, r["speedup"])) for r in rows]
    colors = ["#10b981" if r["speedup"] >= 1.03 else "#ef4444" if r["speedup"] <= 0.97 else "#94a3b8"
              for r in rows]

    ax.barh(y_pos, log_vals, color=colors, alpha=0.85)
    ax.axvline(0.0, color="#475569", linestyle="--", linewidth=1.2)
    max_abs = max(0.5, max(abs(v) for v in log_vals))
    ax.set_xlim(-max_abs * 1.35, max_abs * 1.45)

    for y, lv, r in zip(y_pos, log_vals, rows):
        txt = f"{r['speedup']:.2f}x ({r['pct_change']:+.1f}%)"
        ha = "left" if lv >= 0 else "right"
        pad = 0.04 * max_abs * (1 if lv >= 0 else -1)
        ax.text(lv + pad, y, txt, va="center", ha=ha, fontsize=8.5, fontweight="bold")

    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.invert_yaxis()
    metric_lbl = "ortalama" if metric == "mean" else f"p{metric}"
    ax.set_xlabel("log2(hizlanma)  [+ daha hizli, - daha yavas]")
    ax.set_title(f"Hizlanma ({metric_lbl}): {base_ds['label']} -> {cand_ds['label']}")
    ax.grid(True, axis="x", alpha=0.3)


def render_matplotlib(datasets: list, kind: str, output: str, diff_metric: str, title: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    items = flatten_entries(datasets)
    if not items:
        raise SystemExit("hata: cizilecek veri bulunamadi")

    if kind == "percentile":
        fig, ax = plt.subplots(figsize=(10, 6))
        _draw_percentile(ax, items)
        if title:
            ax.set_title(title)

    elif kind == "summary":
        fig, ax = plt.subplots(figsize=(10, max(4.2, 1.4 + 0.65 * len(items))))
        _draw_summary(ax, items)
        if title:
            ax.set_title(title)

    elif kind == "hist":
        valid = [it for it in items if sum(c for _, c in it["entry"].get("buckets", [])) > 0]
        if not valid:
            raise SystemExit("hata: histogram icin bos olmayan kova bulunamadi")
        n = len(valid)
        fig, axes = plt.subplots(n, 1, figsize=(10, max(3.6, 2.7 * n)), squeeze=False)
        for idx, it in enumerate(valid):
            ax = axes[idx][0]
            e = it["entry"]
            buckets = e["buckets"]
            x_min = max(0.0, e["min_ns"] * 0.98)
            p995 = bucket_percentile(buckets, 99.5)
            x_max = max(x_min + 1.0, p995 * 1.03)
            centers, counts, tail = rebin_histogram(buckets, x_min, x_max, n_bins=56)
            width = (x_max - x_min) / 56.0 * 0.9
            ax.bar(centers, counts, width=width, color="#3b82f6", alpha=0.82)
            p50, p99 = e["percentiles_ns"]["50"], e["percentiles_ns"]["99"]
            if x_min <= p50 <= x_max:
                ax.axvline(p50, color="#10b981", linestyle="--", linewidth=1.4, label=f"p50={fmt_ns(p50)}")
            if x_min <= p99 <= x_max:
                ax.axvline(p99, color="#f59e0b", linestyle="--", linewidth=1.4, label=f"p99={fmt_ns(p99)}")
            suffix = f" | p99.5+ kuyruk: {tail:,} (max {fmt_ns(e['max_ns'])})" if tail else ""
            ax.set_title(f"{it['label']}  (n={e['calls']:,}){suffix}", fontsize=9.5)
            ax.set_ylabel("adet")
            ax.grid(True, alpha=0.3)
            ax.legend(fontsize=8, loc="upper right")
        axes[-1][0].set_xlabel("gecikme (ns, p99.5'e odakli)")
        if title:
            fig.suptitle(title, fontsize=12)

    elif kind == "breakdown":
        fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13, 5.4))
        _draw_pareto(ax1, items)
        _draw_scatter(ax2, items)
        if title:
            fig.suptitle(title, fontsize=12)

    elif kind == "diff":
        if len(datasets) < 2:
            raise SystemExit("hata: --kind diff en az 2 JSON dosyasi gerektirir (baz.json yeni.json)")
        fig, ax = plt.subplots(figsize=(10.5, max(4.2, 1.4 + 0.65 * len(datasets[0]["entries"]))))
        _draw_diff(ax, datasets[0], datasets[-1], metric=diff_metric)
        if title:
            ax.set_title(title)

    elif kind == "all":
        fig, axes = plt.subplots(2, 2, figsize=(15, 10))
        _draw_percentile(axes[0][0], items)
        _draw_summary(axes[0][1], items)
        _draw_pareto(axes[1][0], items)
        if len(datasets) >= 2 and compute_diff(datasets[0], datasets[-1], metric=diff_metric):
            _draw_diff(axes[1][1], datasets[0], datasets[-1], metric=diff_metric)
        else:
            _draw_scatter(axes[1][1], items)
        fig.suptitle(title or "lat Performans Panosu", fontsize=13, fontweight="bold")

    fig.tight_layout()
    fig.savefig(output, dpi=135)
    print(f"yazildi: {output}")


def build_heatmap_grid(slices: list, n_y_bins: int = 48):
    """Zaman dilimi kovalarından 2D log-gecikme ısı haritası matrisi üretir."""
    y_vals = [u for s in slices for u, c in s.get("buckets", []) if c > 0 and u > 0]
    if not y_vals or not slices:
        return [], [], []
    log_lo = math.floor(math.log10(max(1.0, min(y_vals))) * 2.0) / 2.0
    log_hi = math.ceil(math.log10(max(10.0, max(y_vals))) * 2.0) / 2.0
    if log_hi <= log_lo:
        log_hi = log_lo + 1.0

    y_edges = [10.0 ** (log_lo + (i / n_y_bins) * (log_hi - log_lo)) for i in range(n_y_bins + 1)]
    grid = [[0] * len(slices) for _ in range(n_y_bins)]
    for xi, s in enumerate(slices):
        for u, c in s.get("buckets", []):
            if c <= 0:
                continue
            ly = math.log10(max(10.0 ** log_lo, u))
            yi = int((ly - log_lo) / (log_hi - log_lo) * n_y_bins)
            yi = max(0, min(n_y_bins - 1, yi))
            grid[yi][xi] += c
    t_edges = [s["t_ms"] for s in slices]
    step = (t_edges[1] - t_edges[0]) if len(t_edges) > 1 else 1.0
    t_edges.append(t_edges[-1] + step)
    return t_edges, y_edges, grid


def render_timeseries_matplotlib(ts_data: dict, kind: str, output: str, title: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import LogNorm

    slices = ts_data.get("slices", [])
    non_empty = [s for s in slices if s.get("calls", 0) > 0]
    if not non_empty:
        raise SystemExit("hata: zaman serisinde bos olmayan dilim bulunamadi")

    t_edges, y_edges, grid = build_heatmap_grid(slices, n_y_bins=48)
    max_cell = max((max(row) for row in grid), default=1)
    # 0 olan hücreleri şeffaf (NaN) yapıp temiz koyu arka plan bırak.
    heat_data = [[float(v) if v > 0 else float("nan") for v in row] for row in grid]

    def draw_heat(ax):
        ax.set_facecolor("#13161f")
        cmap = plt.get_cmap("inferno").copy()
        cmap.set_bad("#13161f")
        pcm = ax.pcolormesh(t_edges, y_edges, heat_data, cmap=cmap,
                            norm=LogNorm(vmin=1, vmax=max(2, max_cell)), shading="flat")
        ax.set_yscale("log")
        ax.set_xlabel("zaman (ms)")
        ax.set_ylabel("gecikme (ns, log)")
        ax.set_title("2D Gecikme Isi Haritasi (Heatmap)")
        ax.grid(True, axis="y", which="major", alpha=0.2, color="white")
        return pcm

    if kind == "heatmap":
        fig, ax = plt.subplots(figsize=(12, 5.4))
        pcm = draw_heat(ax)
        fig.colorbar(pcm, ax=ax, label="ornek sayisi (log)")
        if title:
            ax.set_title(title)
    else:
        fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(12, 8.2), sharex=True,
                                       gridspec_kw={"height_ratios": [1.0, 1.15]})
        ts_x = [s["t_ms"] for s in non_empty]
        ax1.plot(ts_x, [max(s["p50_ns"], 0.1) for s in non_empty], label="p50", color="#10b981", linewidth=1.7)
        ax1.plot(ts_x, [max(s["p90_ns"], 0.1) for s in non_empty], label="p90", color="#3b82f6", linewidth=1.6)
        ax1.plot(ts_x, [max(s["p99_ns"], 0.1) for s in non_empty], label="p99", color="#f59e0b", linewidth=1.7)
        ax1.plot(ts_x, [max(s["p999_ns"], 0.1) for s in non_empty], label="p99.9", color="#ef4444", linewidth=1.5)
        ax1.plot(ts_x, [max(s["max_ns"], 0.1) for s in non_empty], label="max", color="#a855f7",
                 linewidth=1.1, alpha=0.7, linestyle="--")
        ax1.set_yscale("log")
        ax1.set_ylabel("gecikme (ns, log)")
        ax1.set_title(f"Zaman Icinde Gecikme: {ts_data.get('name', '')} (dilim={ts_data.get('slice_ms')} ms)")
        ax1.grid(True, which="both", alpha=0.3)
        ax1.legend(fontsize=8.5, ncol=5, loc="upper right")

        pcm = draw_heat(ax2)
        fig.colorbar(pcm, ax=[ax1, ax2], label="ornek sayisi (log)", pad=0.02, shrink=0.52, anchor=(0.0, 0.0))
        if title:
            fig.suptitle(title, fontsize=13, fontweight="bold")

    if kind == "heatmap":
        fig.tight_layout()
    fig.savefig(output, dpi=135, bbox_inches="tight")
    print(f"yazildi: {output}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", help="lat JSON dosyaları (veya Mod B .folded dosyası)")
    ap.add_argument("-o", "--output", default="latency.png",
                    help="çıktı dosyası (.png/.svg/.pdf veya etkileşimli .html)")
    ap.add_argument("--kind",
                    choices=["percentile", "hist", "summary", "breakdown", "diff", "all", "timeseries", "heatmap"],
                    default="percentile", help="grafik türü (PNG/SVG/PDF çıktılar için)")
    ap.add_argument("--html", metavar="PATH",
                    help="ek olarak (veya tek başına) etkileşimli HTML rapor dosyası yaz")
    ap.add_argument("--diff-metric", choices=["50", "90", "99", "99.9", "mean"], default="99",
                    help="diff grafiğinde kıyaslanacak metrik (varsayılan: 99)")
    ap.add_argument("--only", nargs="*", help="sadece bu isimleri çiz (alt dize eşleşmesi)")
    ap.add_argument("--title", default="", help="özel başlık")
    args = ap.parse_args()

    # 1) Mod B .folded dosyası -> Flame Graph (HTML veya SVG, matplotlib gerektirmez)
    if len(args.files) == 1 and args.files[0].lower().endswith(".folded"):
        out = args.output
        if out == "latency.png":
            out = "flamegraph.html"
        flamegraph.render_flamegraph(args.files[0], out, title=args.title)
        if args.html:
            flamegraph.render_flamegraph(args.files[0], args.html, title=args.title)
        return

    # 2) mode="timeseries" JSON otomatik algılama
    with open(args.files[0], encoding="utf-8") as f:
        first_doc = json.load(f)
    if first_doc.get("mode") == "timeseries":
        out_is_html = args.output.lower().endswith((".html", ".htm"))
        ts_title = args.title or f"lat Zaman Serisi — {first_doc.get('name', Path(args.files[0]).name)}"
        if out_is_html:
            html_report.write_timeseries_html(first_doc, args.output, title=ts_title)
            print(f"yazildi (TimeSeries HTML): {args.output}")
        else:
            ts_kind = "heatmap" if args.kind == "heatmap" else "timeseries"
            render_timeseries_matplotlib(first_doc, kind=ts_kind, output=args.output, title=args.title)
        if args.html:
            html_report.write_timeseries_html(first_doc, args.html, title=ts_title)
            print(f"yazildi (TimeSeries HTML): {args.html}")
        return

    # 3) Standart profil / benchmark / rate JSON dosyaları
    datasets = load_datasets(args.files, only=args.only)
    if not flatten_entries(datasets):
        raise SystemExit("hata: eslesen veri bulunamadi")

    out_is_html = args.output.lower().endswith((".html", ".htm"))
    report_title = args.title or "lat Performans Raporu"

    if out_is_html:
        html_report.write_html_report(datasets, args.output, title=report_title)
        print(f"yazildi (HTML): {args.output}")
    else:
        render_matplotlib(datasets, kind=args.kind, output=args.output,
                          diff_metric=args.diff_metric, title=args.title)

    if args.html:
        html_report.write_html_report(datasets, args.html, title=report_title)
        print(f"yazildi (HTML): {args.html}")


if __name__ == "__main__":
    main()
