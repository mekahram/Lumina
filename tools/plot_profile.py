#!/usr/bin/env python3
"""Render lat profiles, benchmarks, time series and folded stacks.

Examples:
  python3 tools/plot_profile.py run.json -o report.html
  python3 tools/plot_profile.py baseline.json candidate.json --kind diff -o diff.svg
  python3 tools/plot_profile.py timeseries.json --kind timeseries -o timeline.png
  python3 tools/plot_profile.py timeline.json -o correlation.html
  python3 tools/plot_profile.py stacks.folded -o flame.svg
  python3 tools/plot_profile.py session.lat -e ./app --source-root . -o source.html

HTML reports and folded stack SVG files work offline without extra packages.
Other PNG, SVG and PDF exports require Matplotlib."""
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
import trace_report  # noqa: E402
import resolve_symbols  # noqa: E402
import source_correlation  # noqa: E402


# --- Veri yükleme ve saf Python hesaplamalar (bağımlılıksız) ----------------

def fmt_ns(ns: float) -> str:
    if ns >= 1e6:
        return f"{ns / 1e6:.2f} ms"
    if ns >= 1e3:
        return f"{ns / 1e3:.2f} us"
    return f"{ns:.1f} ns"


def load_datasets(paths: list, only=None, source_options=None) -> list:
    """JSON dosyalarını yükler ve isteğe bağlı --only alt dize filtresi uygular."""
    datasets = []
    for path in paths:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        if source_options:
            source_correlation.enrich(data, source_options)
        entries = []
        for e in data.get("entries", []):
            if only and not any(s in e.get("name", "") for s in only):
                continue
            entries.append(e)
        datasets.append({
            "path": path,
            "label": Path(path).name,
            "sources": data.get("sources", {}),
            "line_samples": data.get("line_samples"),
            "meta": {
                "mode": data.get("mode", ""),
                "clock": data.get("clock", ""),
                "ghz": data.get("ghz", 0.0),
                "overhead_ns": data.get("overhead_ns", 0.0),
                "hook_tax_ns": data.get("hook_tax_ns", 0.0),
                "rejected": data.get("rejected", 0),
                "dropped": data.get("dropped", 0),
                "dropped_stacks": data.get("dropped_stacks", 0),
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


def percentile_curve(buckets, min_ns=None, max_ns=None):
    """Return log-tail coordinates (1 / (1 - p), latency in ns)."""
    total = sum(c for _, c in buckets)
    if total == 0:
        return [], []
    xs, ys, seen = [], [], 0
    for upper, count in buckets:
        if not count:
            continue
        if max_ns is not None:
            upper = min(upper, max_ns)
        if seen == 0:
            xs.append(1.0)
            ys.append(max(upper if min_ns is None else min_ns, 0.1))
        # Include the median when it falls strictly inside this bucket.
        if 2 * seen < total < 2 * (seen + count):
            xs.append(2.0)
            ys.append(max(upper, 0.1))
        seen += count
        # Keep the last point finite, one decade beyond the last sample rank.
        xs.append(total / (total - seen) if seen < total else total * 10.0)
        ys.append(max(upper, 0.1))
    return xs, ys


def bucket_percentile(buckets, target_p: float) -> float:
    total = sum(c for _, c in buckets)
    if total == 0:
        return 0.0
    rank = max(1, math.ceil(target_p * total / 100.0))
    seen = 0
    for upper, count in buckets:
        if not count:
            continue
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
        speedup = bv / cv if cv > 0 else None
        pct = (cv - bv) / bv * 100.0 if bv > 0 else None
        rows.append({
            "name": be["name"],
            "base": bv,
            "cand": cv,
            "speedup": speedup,
            "pct_change": pct,
        })
    return rows


# --- Matplotlib çizicileri --------------------------------------------------

_COLORS = ["#448aff", "#ff505d", "#e1e7f0", "#75d5ff", "#ffa6a5", "#94a6c0"]


def _short(name, width=26):
    if len(name) <= width:
        return name
    half = width // 2
    return name[:half] + "…" + name[half + 1 - width:]


def _style_figure(fig):
    from matplotlib.ticker import MaxNLocator, NullLocator, ScalarFormatter

    fig.set_facecolor("#090e17")
    for text in fig.texts:
        text.set_color("#e8eef8")
        text.set_fontstyle("italic")
    for ax in fig.axes:
        legend = ax.get_legend()
        if legend:
            legend.get_frame().set_facecolor("#101824")
            legend.get_frame().set_edgecolor("#344359")
            for text in legend.get_texts():
                text.set_color("#d2dceb")
        ax.set_facecolor("#101824")
        ax.set_axisbelow(True)
        for axis in (ax.xaxis, ax.yaxis):
            lo, hi = axis.get_view_interval()
            if axis.get_scale() == "log" and 0 < lo < hi < 2 * lo:
                axis.set_major_locator(MaxNLocator(nbins=5))
                axis.set_major_formatter(ScalarFormatter(useOffset=False))
                axis.set_minor_locator(NullLocator())
        ax.xaxis.get_offset_text().set_color("#a6b5cc")
        ax.yaxis.get_offset_text().set_color("#a6b5cc")
        ax.tick_params(colors="#a6b5cc", which="both", labelsize=8)
        for spine in ax.spines.values():
            spine.set_color("#344359")
        for label in (ax.title, ax.xaxis.label, ax.yaxis.label, *ax.texts):
            label.set_color("#e8eef8")
        ax.title.set_fontweight("semibold")
        ax.title.set_fontsize(min(11, ax.title.get_fontsize()))
        for line in ax.get_xgridlines() + ax.get_ygridlines():
            line.set_color("#495e7e")


def _draw_percentile(ax, items: list):
    max_x = 10.0
    plotted = 0
    for it in items:
        e = it["entry"]
        xs, ys = percentile_curve(e.get("buckets", []), e.get("min_ns"), e.get("max_ns"))
        if not xs:
            continue
        max_x = max(max_x, xs[-1])
        ax.plot(xs, ys, label=_short(it["label"]), linewidth=1.7,
                color=_COLORS[plotted % len(_COLORS)])
        plotted += 1
    if plotted == 0:
        raise SystemExit("error: no samples to plot")

    ax.set_xscale("log")
    ax.set_yscale("log")
    ticks = [10 ** k for k in range(0, math.ceil(math.log10(max_x)) + 1)]

    def nines(k):
        return ["0", "90", "99"][k] if k < 3 else "99." + "9" * (k - 2)

    labels = [nines(k) for k in range(len(ticks))]
    # Leave room for both labels on narrow panels with a long tail.
    decade_width_pt = ax.get_window_extent().width * 72 / ax.figure.dpi / (len(ticks) - 1)
    if decade_width_pt * math.log10(2) >= 20:
        ticks.insert(1, 2)
        labels.insert(1, "50")
    ax.set_xticks(ticks)
    ax.set_xticklabels(labels)
    ax.set_xlabel("Percentile (%)")
    ax.set_ylabel("Latency (ns)")
    ax.set_title("Latency by percentile")
    ax.grid(True, which="major", alpha=0.4)
    ax.legend(fontsize=8, loc="upper center", bbox_to_anchor=(.5, -.17), ncol=2, frameon=False)


def _draw_summary(ax, items: list):
    if not items:
        raise SystemExit("error: no data to summarize")
    y_pos = list(range(len(items)))
    labels = [_short(it["label"]) for it in items]

    lo_log = min(math.log10(max(.1, it["entry"]["min_ns"])) for it in items)
    hi_log = max(math.log10(max(.1, it["entry"]["percentiles_ns"]["99.9"])) for it in items)
    for y, it in zip(y_pos, items):
        e = it["entry"]
        p = e["percentiles_ns"]
        lo = max(e["min_ns"], 0.1)
        p50, p90, p99, p999 = max(p["50"], 0.1), max(p["90"], 0.1), max(p["99"], 0.1), max(p["99.9"], 0.1)
        ax.plot([lo, p999], [y, y], color="#8493ad", linewidth=1.6, zorder=1)
        ax.plot([p50, p99], [y, y], color="#3279f0", linewidth=6.0, solid_capstyle="round", alpha=0.65, zorder=2)
        # Keep exact x positions. Separate adjacent percentiles vertically.
        values = (p50, p90, p99, p999)
        crowded = any(math.log10(b / a) <= .025 * (hi_log - lo_log)
                      for a, b in zip(values, values[1:]))
        for i, (value, label, color) in enumerate(zip(
            values, ("p50", "p90", "p99", "p99.9"),
            ("#60bcff", "#488aff", "#d2dceb", "#ff5362")
        )):
            ax.scatter([value], [y + (i - 1.5) * .18 if crowded else y], color=color, s=22,
                       zorder=3, label=label if y == 0 else None)

    ax.set_xscale("log")
    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.set_ylim(-.6, len(items) - .4)
    ax.invert_yaxis()
    ax.set_xlabel("Latency (ns, log)")
    ax.set_title("Latency by function")
    ax.grid(True, axis="x", which="major", alpha=0.4)
    ax.legend(fontsize=8, loc="upper center", bbox_to_anchor=(.5, -.15), ncol=4, frameon=False)


def _draw_pareto(ax, items: list):
    ordered = sorted(items, key=lambda it: it["entry"]["total_ns"], reverse=True)[:12]
    if not ordered:
        return
    tot = sum(it["entry"]["total_ns"] for it in items) or 1.0
    labels = [_short(it["label"]) for it in ordered]
    vals_ms = [it["entry"]["total_ns"] / 1e6 for it in ordered]
    y_pos = list(range(len(ordered)))

    bars = ax.barh(y_pos, vals_ms, color=["#ed334b"] + ["#3279f0"] * (len(ordered) - 1), alpha=0.9)
    for bar, it in zip(bars, ordered):
        share = it["entry"]["total_ns"] / tot * 100.0
        ax.text(bar.get_width(), bar.get_y() + bar.get_height() / 2,
                f"  {share:.3g}% ({fmt_ns(it['entry']['total_ns'])})", va="center", fontsize=8)
    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.invert_yaxis()
    ax.set_xlim(0, (max(vals_ms) or 1) * 1.65)
    ax.set_xlabel("Total time (ms)")
    ax.set_title("Share of total time" + (" · top 12" if len(items) > 12 else ""))
    ax.grid(True, axis="x", alpha=0.3)


def _draw_scatter(ax, items: list):
    if not items:
        return
    max_tot = max(it["entry"]["total_ns"] for it in items) or 1.0
    groups = {}
    for it in items:
        e = it["entry"]
        point = (max(1, e["calls"]), max(.1, e["percentiles_ns"]["99"]))
        groups.setdefault(point, []).append(it)
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.margins(.14)
    ax.update_datalim(list(groups))
    ax.autoscale_view()
    density = {}
    for point in groups:
        x, y = ax.transAxes.inverted().transform(ax.transData.transform(point))
        cell = (int(x * 12), int(y * 9))
        density[cell] = density.get(cell, 0) + 1
    max_size = max(12, 310 / max(density.values()) ** 2)
    for point, group in groups.items():
        size = max(9, max_size * max(it["entry"]["total_ns"] for it in group) / max_tot)
        ax.scatter(*point, s=size, alpha=.65, color="#60bcff", edgecolors="#3279f0")
    # Reserve space in axes coordinates, including nearby but unequal points.
    occupied = []
    for point, group in groups.items():
        x, y = ax.transAxes.inverted().transform(ax.transData.transform(point))
        if any(abs(x - u) < .64 and abs(y - v) < .09 for u, v in occupied):
            continue
        occupied.append((x, y))
        label = _short(group[0]["label"], 18)
        if len(group) > 1:
            label += f" +{len(group) - 1}"
        ax.annotate(label, point, textcoords="offset points",
                    xytext=(7 if x < .5 else -7, 7), ha="left" if x < .5 else "right", fontsize=8)
    ax.set_xlabel("Calls (log)")
    ax.set_ylabel("p99 latency (ns, log)")
    ax.set_title("Calls vs. p99 latency · size represents total time")
    ax.grid(True, which="major", alpha=0.4)


def _draw_diff(ax, base_ds: dict, cand_ds: dict, metric: str, limit=None):
    rows = compute_diff(base_ds, cand_ds, metric=metric)
    if not rows:
        raise SystemExit("error: no matching functions in these files")

    truncated = limit and len(rows) > limit
    if truncated:
        rows = sorted(rows, key=lambda r: abs(r["pct_change"] or 0), reverse=True)[:limit]
    y_pos = list(range(len(rows)))
    labels = [_short(r["name"]) for r in rows]
    # Zero and undefined ratios have no finite position on a log scale.
    log_vals = [math.log2(r["speedup"]) if r["speedup"] else 0 for r in rows]
    colors = ["#60bcff" if r["base"] > 1.03 * r["cand"] else
              "#ff5362" if r["base"] < 0.97 * r["cand"] else "#8493ad" for r in rows]

    ax.barh(y_pos, log_vals, color=colors, alpha=0.85)
    ax.axvline(0.0, color="#475569", linestyle="--", linewidth=1.2)
    max_abs = max(abs(v) for v in log_vals) or 1
    ax.set_xlim(-max_abs * 1.85, max_abs * 1.85)

    for y, lv, r in zip(y_pos, log_vals, rows):
        ratio = "N/A" if r["speedup"] is None else f"{r['speedup']:.5g}×"
        change = "N/A" if r["pct_change"] is None else f"{r['pct_change']:+.3g}%"
        txt = "Both 0 ns" if r["base"] == r["cand"] == 0 else f"{ratio} ({change})"
        ha = "left" if lv >= 0 else "right"
        pad = 0.04 * max_abs * (1 if lv >= 0 else -1)
        ax.text(lv + pad, y, txt, va="center", ha=ha, fontsize=8.5, fontweight="bold")

    ax.set_yticks(y_pos)
    ax.set_yticklabels(labels, fontsize=8.5)
    ax.invert_yaxis()
    metric_lbl = "mean" if metric == "mean" else f"p{metric}"
    ax.set_xlabel("Speedup (log₂) · slower ← 0 → faster")
    ax.set_title(f"Speedup ({metric_lbl}) · {_short(base_ds['label'], 20)} → {_short(cand_ds['label'], 20)}")
    if truncated:
        ax.set_title(f"Speedup ({metric_lbl}) · {limit} largest percentage changes")
    ax.grid(True, axis="x", alpha=0.3)


def render_matplotlib(datasets: list, kind: str, output: str, diff_metric: str, title: str):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    items = flatten_entries(datasets)
    if not items:
        raise SystemExit("error: no data to plot")

    if kind == "percentile":
        valid = [it for it in items if any(c for _, c in it["entry"].get("buckets", []))]
        groups = [valid[i:i+6] for i in range(0, len(valid), 6)] or [[]]
        fig, axes = plt.subplots(len(groups), 1, figsize=(10, 5.8 * len(groups)), squeeze=False)
        for row, group in zip(axes, groups):
            _draw_percentile(row[0], group)
        if title:
            fig.suptitle(title)

    elif kind == "summary":
        fig, ax = plt.subplots(figsize=(10, max(4.2, 1.4 + 0.65 * len(items))))
        _draw_summary(ax, items)
        if title:
            ax.set_title(title)

    elif kind == "hist":
        valid = [it for it in items if sum(c for _, c in it["entry"].get("buckets", [])) > 0]
        if not valid:
            raise SystemExit("error: no histogram samples")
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
            ax.bar(centers, counts, width=width, color="#3279f0", alpha=0.82)
            p50, p99 = e["percentiles_ns"]["50"], e["percentiles_ns"]["99"]
            if x_min <= p50 <= x_max:
                ax.axvline(p50, color="#60bcff", linestyle="--", linewidth=1.4, label=f"p50={fmt_ns(p50)}")
            if x_min <= p99 <= x_max:
                ax.axvline(p99, color="#ff5362", linestyle="--", linewidth=1.4, label=f"p99={fmt_ns(p99)}")
            suffix = f" | Above range: {tail:,} (max {fmt_ns(e['max_ns'])})" if tail else ""
            ax.set_title(f"{_short(it['label'], 55)}  (n={e['calls']:,}){suffix}", fontsize=9.5)
            ax.set_ylabel("Samples")
            ax.grid(True, alpha=0.3)
            ax.legend(fontsize=8, loc="upper right")
        axes[-1][0].set_xlabel("Latency (ns, through p99.5)")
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
            raise SystemExit("error: --kind diff requires a baseline and a candidate JSON file")
        fig, ax = plt.subplots(figsize=(10.5, max(4.2, 1.4 + 0.65 * len(datasets[0]["entries"]))))
        _draw_diff(ax, datasets[0], datasets[-1], metric=diff_metric)
        if title:
            ax.set_title(title)

    elif kind == "all":
        height = max(6, 2 + .52 * min(len(items), 12))
        bottom = max(5, height if len(datasets) > 1 else 5)
        fig, axes = plt.subplots(2, 2, figsize=(17, height + bottom),
                                 gridspec_kw={"height_ratios": [height, bottom]})
        ranked = sorted(items, key=lambda it: it["entry"]["total_ns"], reverse=True)
        curves = [it for it in ranked if any(c for _, c in it["entry"].get("buckets", []))]
        _draw_percentile(axes[0][0], curves[:6])
        if len(curves) > 6:
            axes[0][0].set_title("Latency percentiles · top 6 by total time")
        _draw_summary(axes[0][1], ranked[:12])
        if len(items) > 12:
            axes[0][1].set_title("Latency by function · top 12 by total time")
        _draw_pareto(axes[1][0], items)
        if len(datasets) >= 2 and compute_diff(datasets[0], datasets[-1], metric=diff_metric):
            _draw_diff(axes[1][1], datasets[0], datasets[-1], metric=diff_metric, limit=12)
        else:
            _draw_scatter(axes[1][1], items)
        fig.suptitle(title or "lat Performance Overview", fontsize=13, fontweight="bold")

    _style_figure(fig)
    fig.tight_layout(pad=2)
    fig.savefig(output, dpi=135)
    plt.close(fig)
    print(f"Wrote: {output}")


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
    from matplotlib.colors import LinearSegmentedColormap, LogNorm

    slices = ts_data.get("slices", [])
    non_empty = [s for s in slices if s.get("calls", 0) > 0]
    if not non_empty:
        raise SystemExit("error: no samples in the time series")

    t_edges, y_edges, grid = build_heatmap_grid(slices, n_y_bins=48)
    max_cell = max((max(row) for row in grid), default=1)
    # 0 olan hücreleri şeffaf (NaN) yapıp temiz arka plan bırak.
    heat_data = [[float(v) if v > 0 else float("nan") for v in row] for row in grid]

    def draw_heat(ax):
        ax.set_facecolor("#101824")
        cmap = LinearSegmentedColormap.from_list("steel", ["#233c6b", "#285fce", "#69b7ff", "#f0f6ff"])
        cmap.set_bad("#101824")
        pcm = ax.pcolormesh(t_edges, y_edges, heat_data, cmap=cmap,
                            norm=LogNorm(vmin=1, vmax=max(2, max_cell)), shading="flat")
        ax.set_yscale("log")
        ax.set_xlabel("Time (ms)")
        ax.set_ylabel("Latency (ns, log)")
        ax.set_title("Latency heatmap")
        ax.grid(True, axis="y", which="major", alpha=0.2, color="white")
        return pcm

    if kind == "heatmap":
        fig, ax = plt.subplots(figsize=(12, 5.4))
        pcm = draw_heat(ax)
        fig.colorbar(pcm, ax=ax, label="Sample count (log)")
        if title:
            ax.set_title(title)
    else:
        fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(12, 8.2), sharex=True,
                                       gridspec_kw={"height_ratios": [1.0, 1.15]})
        ts_x = [s["t_ms"] for s in non_empty]
        ax1.plot(ts_x, [max(s["p50_ns"], 0.1) for s in non_empty], label="p50", color="#60bcff", linewidth=1.7)
        ax1.plot(ts_x, [max(s["p90_ns"], 0.1) for s in non_empty], label="p90", color="#488aff", linewidth=1.6, linestyle="--")
        ax1.plot(ts_x, [max(s["p99_ns"], 0.1) for s in non_empty], label="p99", color="#d2dceb", linewidth=1.7)
        ax1.plot(ts_x, [max(s["p999_ns"], 0.1) for s in non_empty], label="p99.9", color="#ff5362", linewidth=1.5, linestyle=":")
        ax1.plot(ts_x, [max(s["max_ns"], 0.1) for s in non_empty], label="max", color="#ffa3a8",
                 linewidth=1.1, alpha=0.7, linestyle="--")
        if len(ts_x) == 1:
            for line in ax1.lines:
                line.set_marker("o")
        ax1.set_yscale("log")
        ax1.set_ylabel("Latency (ns, log)")
        ax1.set_title(f"Latency over time · {ts_data.get('name', '')} (slice={ts_data.get('slice_ms')} ms)")
        ax1.grid(True, which="major", alpha=0.4)
        ax1.legend(fontsize=8.5, ncol=5, loc="lower center", bbox_to_anchor=(.5, 1.09), frameon=False)

        pcm = draw_heat(ax2)
        fig.colorbar(pcm, ax=[ax1, ax2], label="Sample count (log)", pad=0.02, shrink=0.52, anchor=(0.0, 0.0))
        if title:
            fig.suptitle(title, fontsize=13, fontweight="bold")

    _style_figure(fig)
    if kind == "heatmap":
        fig.tight_layout()
    fig.savefig(output, dpi=135, bbox_inches="tight")
    plt.close(fig)
    print(f"Wrote: {output}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", help="lat JSON files or a Mode B .folded file")
    ap.add_argument("-o", "--output", default="latency.png",
                    help="output file (.png, .svg, .pdf or interactive .html)")
    ap.add_argument("--kind",
                    choices=["percentile", "hist", "summary", "breakdown", "diff", "all", "timeseries", "heatmap",
                             "diff-flame", "perfetto", "json", "folded"],
                    default="percentile", help="chart type for PNG, SVG and PDF files")
    ap.add_argument("--html", metavar="PATH",
                    help="also write an interactive HTML report")
    ap.add_argument("--diff-metric", choices=["50", "90", "99", "99.9", "mean"], default="99",
                    help="metric to compare (default: 99)")
    ap.add_argument("--only", nargs="*", help="include names containing any of these strings")
    ap.add_argument("--title", default="", help="custom title")
    ap.add_argument("--thread", help="thread name or id for folded trace export")
    ap.add_argument("--reverse", action="store_true", help="export leaf-first folded stacks")
    source_correlation.add_options(ap)
    ap.add_argument("-e", "--binary", type=Path, help="debug binary matching the selected profile")
    ap.add_argument("--load-base", type=resolve_symbols.address)
    ap.add_argument("--image-base", type=resolve_symbols.address)
    ap.add_argument("--tool", help="path to addr2line, llvm-addr2line or atos")
    args = ap.parse_args()
    if args.source_root:
        if len(args.files) != 1 or args.files[0].lower().endswith(".folded"):
            ap.error("Correlate each binary with its own JSON or .lat capture")
        if args.output == "latency.png" and args.kind == "percentile":
            args.output = "source.html"
    elif any(x is not None for x in (args.binary, args.pc_samples, args.baseline, args.nm, args.github,
                                     args.build_root, args.tool, args.load_base, args.image_base)):
        ap.error("Source lookup requires --source-root")
    if args.kind == "diff-flame":
        doc = trace_report.differential(args.files)
        output = "comparison.html" if args.output == "latency.png" else args.output
        trace_report.export(doc, output, args.kind, args.title)
        return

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
    first_doc = trace_report.read(args.files[0])
    if first_doc.get("mode") == "timeline":
        if len(args.files) != 1:
            ap.error("Supply one timeline at a time")
        out = (args.html or "timeline.html") if args.output == "latency.png" else args.output
        if args.kind != "percentile" or not out.lower().endswith((".html", ".htm")):
            ap.error("Timelines require HTML output")
        if args.html and args.html != out:
            ap.error("Supply a single HTML path for a timeline")
        try:
            html_report.write_timeline_html(first_doc, out, args.title or "TimePoint Correlation")
        except ValueError as exc:
            ap.error(str(exc))
        print(f"Wrote (Timeline HTML): {out}")
        return
    if first_doc.get("mode") == "trace":
        if len(args.files) != 1:
            ap.error("Supply one session at a time")
        if args.source_root:
            source_correlation.enrich(first_doc, args)
        defaults = {"perfetto": "perfetto.json", "json": "trace.json", "folded": "trace.folded"}
        out = defaults.get(args.kind, "session.html") if args.output == "latency.png" else args.output
        trace_report.export(first_doc, out, args.kind, args.title, args.thread, args.reverse)
        if args.html:
            trace_report.export(first_doc, args.html, "html", args.title)
        return
    if args.kind in ("perfetto", "json", "folded"):
        ap.error("This export requires a trace session")
    if first_doc.get("mode") == "timeseries":
        out_is_html = args.output.lower().endswith((".html", ".htm"))
        ts_title = args.title or f"lat Time Series — {first_doc.get('name', Path(args.files[0]).name)}"
        if out_is_html:
            html_report.write_timeseries_html(first_doc, args.output, title=ts_title)
            print(f"Wrote (TimeSeries HTML): {args.output}")
        else:
            ts_kind = "heatmap" if args.kind == "heatmap" else "timeseries"
            render_timeseries_matplotlib(first_doc, kind=ts_kind, output=args.output, title=args.title)
        if args.html:
            html_report.write_timeseries_html(first_doc, args.html, title=ts_title)
            print(f"Wrote (TimeSeries HTML): {args.html}")
        return

    # 3) Standart profil / benchmark / rate JSON dosyaları
    datasets = load_datasets(args.files, only=args.only, source_options=args if args.source_root else None)
    if not flatten_entries(datasets):
        raise SystemExit("error: no matching data")

    out_is_html = args.output.lower().endswith((".html", ".htm"))
    report_title = args.title or "lat Performance Report"

    if out_is_html:
        html_report.write_html_report(datasets, args.output, title=report_title)
        print(f"Wrote (HTML): {args.output}")
    else:
        render_matplotlib(datasets, kind=args.kind, output=args.output,
                          diff_metric=args.diff_metric, title=args.title)

    if args.html:
        html_report.write_html_report(datasets, args.html, title=report_title)
        print(f"Wrote (HTML): {args.html}")


if __name__ == "__main__":
    main()
