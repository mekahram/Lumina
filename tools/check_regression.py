#!/usr/bin/env python3
"""Compare repeated independent lat runs. Exit 1 for a regression, 2 for bad input."""
import argparse
import json
import math
from pathlib import Path
import statistics
import sys

from trace_report import read


def stats(values, unit="ns"):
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
    return {"runs": n, f"mean_{unit}": mean, f"stddev_{unit}": sd, f"ci95_{unit}": interval}


def legacy_samples(doc):
    """Recover nearest ranks for LAT1 captures predating percentiles_exact."""
    events = doc["events"]
    corrected = doc.get("corrected_durations_ns")
    if corrected is not None and len(corrected) != len(events):
        raise ValueError("Mismatched corrected duration count")
    samples = {}
    for i, (tid, slot, _, raw, _, _, _, value) in enumerate(events):
        duration = raw if corrected is None else corrected[i]
        if not 0 <= duration <= raw:
            raise ValueError("Invalid corrected duration")
        samples.setdefault((tid, slot), []).append((duration, value))
    return samples


def check_quality(entry, label, enforce, limits):
    """Evaluate each run independently, before averaging across replicas."""
    calls = entry["calls"]
    if type(calls) is not int or calls <= 0:
        raise ValueError(f"{label}: invalid sample count")
    minimum = limits.get("min_samples")
    if minimum is not None and calls < minimum:
        raise ValueError(f"{label}: {calls} samples below --min-samples {minimum}")

    quality = entry.get("quality")
    ratio_limit = limits.get("max_discard_ratio")
    if enforce and quality is not None and ratio_limit is None:
        ratio_limit = 0
    if ratio_limit is not None:
        keys = ("attempted", "retained", "discarded")
        if not isinstance(quality, dict) or not all(type(quality.get(k)) is int for k in keys):
            raise ValueError(f"{label}: missing or invalid discard counts")
        tried, kept, discarded = (quality[k] for k in keys)
        if kept != calls or discarded < 0 or tried != kept + discarded:
            raise ValueError(f"{label}: inconsistent discard counts")
        if discarded / tried > ratio_limit:
            raise ValueError(f"{label}: {discarded}/{tried} discarded exceeds "
                             f"--max-discard-ratio {ratio_limit}")
    for field, option in (("estimated_clock_fraction", "max_clock_overhead"),
                          ("calibration_spread_pct", "max_calibration_spread")):
        limit = limits.get(option)
        if limit is None:
            continue
        value = quality.get(field) if isinstance(quality, dict) else None
        if (type(value) not in (int, float) or not math.isfinite(value) or value < 0
                or (field == "estimated_clock_fraction" and value > 1)):
            raise ValueError(f"{label}: missing or invalid {field}")
        if value > limit:
            flag = option.replace("_", "-")
            raise ValueError(f"{label}: {field} {value} exceeds --{flag} {limit}")


def series(paths, metric, enforce, kinds=None, *, limits=None):
    counters = metric == "counter-mean"
    values = {}
    for path in paths:
        doc = read(path)
        threads = doc.get("threads", [doc])
        run = {}
        samples = None
        if enforce and doc.get("rejected"):
            raise ValueError(f"{path} rejected thread registration")
        for thread in threads:
            if enforce and any(thread.get(k) for k in ("overflow", "incomplete", "dropped", "dropped_stacks",
                                                         "counter_scope_overflows")):
                raise ValueError(f"{path} contains incomplete data")
            for e in thread["entries"]:
                if kinds is not None and e.get("kind") not in kinds:
                    continue
                if (e.get("kind") == "counter") != counters:
                    continue
                name = e["name"]
                if "threads" in doc:
                    lane = thread["name"] or str(thread["id"])
                    name = f'{lane} / {e["kind"]} / {name}'
                    if e.get("budget_ns"):
                        name += f' [{e["budget_ns"]} ns]'
                if name in run:
                    raise ValueError(f"Ambiguous series {name} in {path}")
                check_quality(e, f"{path} / {name}", enforce, limits or {})
                if enforce and e.get("violations"):
                    raise ValueError(f"Budget exceeded for {name} in {path}")
                if counters:
                    value = e["value"] / e["calls"]
                elif metric in ("p50", "p99") and "threads" in doc and not e.get("percentiles_exact"):
                    if "percentiles_exact" in e:
                        raise ValueError(f"Incomplete percentile samples for {name} in {path}")
                    if samples is None:
                        samples = legacy_samples(doc)
                    rows = samples.get((thread["id"], e["id"]), [])
                    if len(rows) != e["calls"] or not rows:
                        raise ValueError(f"Incomplete percentile samples for {name} in {path}")
                    if e["kind"] == "period":
                        ordered = sorted(abs(v - e["budget_ns"]) for _, v in rows)
                    else:
                        ordered = sorted(duration for duration, _ in rows)
                    rank = (len(rows) * int(metric[1:]) + 99) // 100
                    value = ordered[rank - 1]
                elif metric == "mean":
                    value = e["total_ns"] / e["calls"]
                elif metric+"_ns" in e:
                    value = e[metric+"_ns"]
                else:
                    value = e["percentiles_ns"][metric[1:]]
                if not math.isfinite(value) or value < 0:
                    raise ValueError(f"Invalid measurements for {name}")
                run[name] = value
        if not run and not counters and "threads" in doc:
            raise ValueError(f"No timing series in {path}. Use --metric counter-mean for counters")
        if not run or (values and run.keys() != values.keys()):
            raise ValueError(f"Empty or inconsistent replicates at {path}")
        for k, v in run.items():
            values.setdefault(k, []).append(v)
    return {k: stats(v, "count" if counters else "ns") for k, v in values.items()}


def compare(base, candidate, limit, tolerance, unit="ns"):
    rows = []
    mean_key = f"mean_{unit}"
    for name in sorted(base):
        before, after = base[name], candidate.get(name)
        threshold = before[mean_key] * (1 + limit/100) + tolerance
        failed = after is None or after[mean_key] > threshold
        rows.append({"name": name, "baseline": before, "candidate": after,
                     f"threshold_{unit}": threshold, "failed": failed})
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", nargs="+", required=True)
    parser.add_argument("--candidate", nargs="+", required=True)
    parser.add_argument("--metric", choices=["p50", "p99", "max", "mean", "counter-mean"],
                        default="p99", help="counter-mean compares raw counts per window, others compare durations")
    parser.add_argument("--max-regression", type=float, default=5, help="allowed percent increase")
    parser.add_argument("--tolerance-ns", type=float, default=0)
    parser.add_argument("--strict", action="store_true", help="reject drops and candidate budget violations")
    parser.add_argument("--min-samples", type=int, help="minimum retained samples per run and series")
    parser.add_argument("--max-discard-ratio", type=float, help="discarded/attempted in [0, 1]")
    parser.add_argument("--max-clock-overhead", type=float, help="estimated clock fraction in [0, 1]")
    parser.add_argument("--max-calibration-spread", type=float, help="maximum calibration spread in percent")
    parser.add_argument("-o", "--output", type=Path, help="write machine-readable JSON")
    args = parser.parse_args()
    if any(not math.isfinite(v) or v < 0 for v in (args.max_regression, args.tolerance_ns)):
        parser.error("Thresholds must be finite and nonnegative")
    if args.min_samples is not None and args.min_samples < 1:
        parser.error("--min-samples must be positive")
    for value in (args.max_discard_ratio, args.max_clock_overhead):
        if value is not None and not 0 <= value <= 1:
            parser.error("Fraction limits must be within [0, 1]")
    spread = args.max_calibration_spread
    if spread is not None and (not math.isfinite(spread) or spread < 0):
        parser.error("--max-calibration-spread must be finite and nonnegative")
    unit = "count" if args.metric == "counter-mean" else "ns"
    if unit == "count" and args.tolerance_ns:
        parser.error("--tolerance-ns cannot be used with counter-mean")
    try:
        baseline = series(args.baseline, args.metric, False, limits=vars(args))
        current = series(args.candidate, args.metric, args.strict, limits=vars(args))
        rows = compare(baseline, current, args.max_regression, args.tolerance_ns, unit)
        if args.output:
            args.output.write_text(json.dumps(dict(metric=args.metric, results=rows), indent=2,
                                              allow_nan=False), encoding="utf-8")
    except (OSError, ValueError, KeyError, TypeError, ZeroDivisionError, OverflowError) as err:
        parser.error(str(err))
    mean_key, threshold_key = f"mean_{unit}", f"threshold_{unit}"
    for row in rows:
        a, b = row["baseline"], row["candidate"]
        value = f'{b[mean_key]:.2f} {unit}' if b else "missing"
        print("FAIL" if row["failed"] else "PASS", row["name"], args.metric,
              f'{a[mean_key]:.2f} {unit} → {value} (limit {row[threshold_key]:.2f} {unit})')
    return int(any(row["failed"] for row in rows))


if __name__ == "__main__":
    sys.exit(main())
