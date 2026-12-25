#!/usr/bin/env python3
"""Compare repeated independent lat runs. Exit 1 for a regression, 2 for bad input."""
import argparse
import json
import math
from pathlib import Path
import statistics
import sys

from trace_report import read


def stats(values):
    n = len(values)
    mean = statistics.mean(values)
    sd = statistics.stdev(values) if n > 1 else None
    interval = None
    if sd is not None:
        # Two-sided Student t critical values. Round df down between rows.
        critical = [(1, 12.707), (2, 4.303), (3, 3.183), (4, 2.777), (5, 2.571),
                    (6, 2.447), (7, 2.365), (8, 2.307), (9, 2.263), (10, 2.229),
                    (15, 2.132), (20, 2.086), (30, 2.043), (60, 2.001), (120, 1.981)]
        t = min(t for df, t in critical if df <= n-1)
        margin = t * sd / math.sqrt(n)
        interval = [mean-margin, mean+margin]
    return dict(runs=n, mean_ns=mean, stddev_ns=sd, ci95_ns=interval)


def series(paths, metric, enforce, kinds=None):
    values = {}
    for path in paths:
        doc = read(path)
        threads = doc.get("threads", [doc])
        run = {}
        if enforce and doc.get("rejected"):
            raise ValueError(f"{path} rejected thread registration")
        for thread in threads:
            if enforce and any(thread.get(k) for k in ("overflow", "incomplete", "dropped", "dropped_stacks")):
                raise ValueError(f"{path} contains incomplete data")
            for e in thread["entries"]:
                if kinds is not None and e.get("kind") not in kinds:
                    continue
                name = e["name"]
                if "threads" in doc:
                    lane = thread["name"] or str(thread["id"])
                    name = f'{lane} / {e["kind"]} / {name}'
                    if e.get("budget_ns"):
                        name += f' [{e["budget_ns"]} ns]'
                if name in run:
                    raise ValueError(f"Ambiguous series {name} in {path}")
                if enforce and e.get("violations"):
                    raise ValueError(f"Budget exceeded for {name} in {path}")
                if metric == "mean":
                    value = e["total_ns"] / e["calls"]
                elif metric+"_ns" in e:
                    value = e[metric+"_ns"]
                else:
                    value = e["percentiles_ns"][metric[1:]]
                if not math.isfinite(value) or value < 0 or e["calls"] <= 0:
                    raise ValueError(f"Invalid measurements for {name}")
                run[name] = value
        if not run or (values and run.keys() != values.keys()):
            raise ValueError(f"Empty or inconsistent replicates at {path}")
        for k, v in run.items():
            values.setdefault(k, []).append(v)
    return {k: stats(v) for k, v in values.items()}


def compare(base, candidate, limit, tolerance):
    rows = []
    for name in sorted(base):
        before, after = base[name], candidate.get(name)
        threshold = before["mean_ns"] * (1 + limit/100) + tolerance
        failed = after is None or after["mean_ns"] > threshold
        rows.append(dict(name=name, baseline=before, candidate=after, threshold_ns=threshold, failed=failed))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", nargs="+", required=True)
    parser.add_argument("--candidate", nargs="+", required=True)
    parser.add_argument("--metric", choices=["p50", "p99", "max", "mean"], default="p99")
    parser.add_argument("--max-regression", type=float, default=5, help="allowed percent increase")
    parser.add_argument("--tolerance-ns", type=float, default=0)
    parser.add_argument("--strict", action="store_true", help="reject drops and candidate budget violations")
    parser.add_argument("-o", "--output", type=Path, help="write machine-readable JSON")
    args = parser.parse_args()
    if any(not math.isfinite(v) or v < 0 for v in (args.max_regression, args.tolerance_ns)):
        parser.error("Thresholds must be finite and nonnegative")
    try:
        baseline = series(args.baseline, args.metric, False)
        current = series(args.candidate, args.metric, args.strict)
        rows = compare(baseline, current, args.max_regression, args.tolerance_ns)
        if args.output:
            args.output.write_text(json.dumps(dict(metric=args.metric, results=rows), indent=2,
                                              allow_nan=False), encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError, ZeroDivisionError) as err:
        parser.error(str(err))
    for row in rows:
        a, b = row["baseline"], row["candidate"]
        value = f'{b["mean_ns"]:.2f} ns' if b else "missing"
        print("FAIL" if row["failed"] else "PASS", row["name"], args.metric,
              f'{a["mean_ns"]:.2f} ns → {value} (limit {row["threshold_ns"]:.2f} ns)')
    return int(any(row["failed"] for row in rows))


if __name__ == "__main__":
    sys.exit(main())
