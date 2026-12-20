#!/usr/bin/env python3
"""lat JSON çıktısından yüzdelik eğrisi çizer (HdrHistogram tarzı).

Kullanım:
    LAT_OUTPUT=profil.json ./build/co_demo
    python3 tools/plot_profile.py profil.json [diger.json ...] -o grafik.png

X ekseni: yüzdelik, log ölçekte "kaç dokuz" (90, 99, 99.9, 99.99 ...) eşit aralıklı.
Y ekseni: gecikme (ns, log). Kuyruk (tail) davranışı tek bakışta görünür.
Gereksinim: pip install matplotlib
"""
import argparse
import json
import math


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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="+", help="lat JSON dosyaları")
    ap.add_argument("-o", "--output", default="latency.png", help="çıktı resmi (png/svg/pdf)")
    ap.add_argument("--only", nargs="*", help="sadece bu isimleri çiz (alt dize eşleşmesi)")
    args = ap.parse_args()

    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fig, ax = plt.subplots(figsize=(10, 6))
    max_x = 10
    plotted = 0
    for path in args.files:
        with open(path) as f:
            data = json.load(f)
        prefix = f"{path}: " if len(args.files) > 1 else ""
        for e in data["entries"]:
            if args.only and not any(s in e["name"] for s in args.only):
                continue
            xs, ys = percentile_curve(e.get("buckets", []))
            if not xs:
                continue
            max_x = max(max_x, xs[-1])
            ax.plot(xs, ys, label=f"{prefix}{e['name']}  (n={e['calls']:,})", linewidth=1.6)
            plotted += 1

    if plotted == 0:
        raise SystemExit("hata: cizilecek bos olmayan veri bulunamadi")

    ax.set_xscale("log")
    ax.set_yscale("log")
    ticks = [10 ** k for k in range(0, int(math.log10(max_x)) + 2)]
    def nines(k):  # 10^k -> "0", "90", "99", "99.9", "99.99", ...
        return ["0", "90", "99"][k] if k < 3 else "99." + "9" * (k - 2)
    labels = [nines(k) for k in range(len(ticks))]
    ax.set_xticks(ticks)
    ax.set_xticklabels(labels)
    ax.set_xlabel("yuzdelik (%)")
    ax.set_ylabel("gecikme (ns)")
    ax.set_title("Gecikme dagilimi (yuzdelik egrisi)")
    ax.grid(True, which="both", alpha=0.3)
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(args.output, dpi=130)
    print(f"yazildi: {args.output}")


if __name__ == "__main__":
    main()
