#!/usr/bin/env python3
"""Run the Mode B example and build a portable report directory."""
import argparse
import html
import json
from pathlib import Path
import shutil
import subprocess
import sys

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
import check_regression
import flamegraph
import resolve_symbols
import trace_report
import source_correlation


def capture(app, out, runs, source_root=None, github=None):
    paths = {"baseline": [], "candidate": []}
    for i in range(1, runs + 1):
        baseline = None
        folder = out / f"run-{i}"
        folder.mkdir(exist_ok=True)
        subprocess.run([str(app)], cwd=folder, check=True)
        for name, files in paths.items():
            source = folder / (name + ".lat")
            doc = trace_report.read(source)
            done, total = resolve_symbols.resolve(doc, app)
            if total:
                print(f"{name}: resolved {done}/{total} addresses")
            if source_root:
                matched, count = source_correlation.correlate(
                    doc, source_root, app, github=github, resolve_raw=False)
                print(f"{name}: {matched}/{count} functions mapped to source")
                if not matched:
                    print("Rebuild with RelWithDebInfo and check --source-root.", file=sys.stderr)
                if name == "baseline":
                    baseline = doc
                else:
                    source_correlation.add_baseline(baseline, doc)
            resolved = folder / (name + ".resolved.json")
            trace_report.export(doc, resolved, "json")
            files.append(resolved)
            if i == runs:
                # The interactive views describe the final pair. Statistics use every pair.
                trace_report.export(doc, out / (name + ".html"), "html", name.title())
                trace_report.export(doc, out / (name + ".folded"), "folded")
                trace_report.export(doc, out / (name + ".perfetto.json"), "perfetto")
                if name == "candidate":
                    trace_report.export(doc, out / "reverse.folded", "folded", reverse=True)
        # Publish only a complete snapshot for serve_profile.py.
        pending = out / "live.next.lat"
        shutil.copyfile(folder / "candidate.lat", pending)
        pending.replace(out / "live.lat")
        if source_root:
            pending = out / "live.source.next.json"
            shutil.copyfile(paths["candidate"][-1], pending)
            pending.replace(out / "live.source.json")
    return paths, bool(doc.get("sources"))


def analyze(paths, out):
    stacks = [out / (name + ".folded") for name in paths]
    trace_report.export(trace_report.differential(stacks), out / "comparison.html", "diff-flame")
    for source, target in (("candidate", "flame.html"), ("candidate", "flame.svg"),
                           ("reverse", "reverse.html")):
        flamegraph.render_flamegraph(str(out / (source + ".folded")), str(out / target))
    # Counter values are counts, and the replay allocates only once per worker.
    # Compare just the repeated latency measurements.
    kinds = {"function", "lock", "period", "scope"}
    baseline = check_regression.series(paths["baseline"], "p99", False, kinds)
    candidate = check_regression.series(paths["candidate"], "p99", False, kinds)
    results = check_regression.compare(baseline, candidate, limit=5, tolerance=1000)
    (out / "regression.json").write_text(
        json.dumps({"metric": "p99", "results": results}, indent=2), encoding="utf-8")
    return results


def index(out, results, runs, has_sources, sampled):
    def time(series):
        return f'{series["mean_ns"]/1000:,.2f}' if series else "Missing"

    rows = []
    for row in results:
        status = "Review" if row["failed"] else "Pass"
        rows.append(f'<tr><td>{html.escape(row["name"])}</td><td>{time(row["baseline"])}</td>'
                    f'<td>{time(row["candidate"])}</td><td class="{status}">{status}</td></tr>')
    links = [("candidate.html", "Inspect candidate"), ("baseline.html", "Baseline"),
             ("comparison.html", "Differential flame graph"), ("flame.html", "Flame explorer"),
             ("flame.svg", "SVG"), ("reverse.html", "Reverse call tree"),
             ("candidate.perfetto.json", "Perfetto JSON"), ("regression.json", "Statistics")]
    if has_sources:
        links.insert(1, ("candidate.html#source", "Source correlation"))
    if sampled:
        links.append(("samples.html", "Sampled CPU time"))
    nav = "".join(f'<a href="{path}">{label}</a>' for path, label in links)
    page = f"""<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Mode B · Packet replay</title>
<style>
body{{background:#0b101a;color:#e4ebf6;font:15px/1.5 system-ui;margin:4% auto;padding:0 4%;max-width:1150px}}
small{{color:#91baff;text-transform:uppercase;letter-spacing:.12em}}h1{{margin:.2em 0}}
p{{color:#b8c7dd;max-width:76ch}}nav{{display:flex;gap:8px;flex-wrap:wrap;margin:24px 0 36px}}
a{{color:white;background:#1d365e;padding:8px 12px;border-radius:5px;text-decoration:none}}
a:first-child,a:hover{{background:#225cc3}}div{{overflow:auto}}table{{border-collapse:collapse;width:100%}}
td,th{{padding:10px;border-bottom:1px solid #253249;text-align:right;font-variant-numeric:tabular-nums}}
th{{background:#172339}}td:first-child,th:first-child{{text-align:left;overflow-wrap:anywhere;min-width:220px}}
.Review{{color:#ff8c9d}}.Pass{{color:#97c2ff}}
</style>
<small>Lumina &nbsp; / &nbsp; Mode B</small><h1>Packet replay</h1>
<p>Both workers update one order book. The candidate delays every 16th journal flush on
the primary thread by 2 ms while holding the lock. Inspect the longest calls and the
secondary thread’s wait time. The charts show the final pair of runs.</p>
<nav>{nav}</nav>
<h2>Mean p99 across {runs} paired runs</h2>
<p>Values in microseconds. Review flags an increase above 5% plus 1 µs.
The added delay is intentional. Period rows measure absolute jitter.</p>
<div><table><tr><th>Thread / metric / name</th><th>Baseline</th><th>Candidate</th><th>Check</th></tr>
{''.join(rows)}</table></div></html>"""
    (out / "index.html").write_text(page, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, default=Path("build/mode_b_demo"))
    parser.add_argument("--out", type=Path, default=Path("build/mode-b"))
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--source-root", type=Path, help="embed C++ excerpts below this source root")
    parser.add_argument("--github", help="optional OWNER/REPO for links to unchanged committed source")
    parser.add_argument("--gate", action="store_true", help="return 1 on a regression (expected here)")
    samples = parser.add_mutually_exclusive_group()
    samples.add_argument("--perf", action="store_true", help="sample a separate run with Linux perf")
    samples.add_argument("--samples", type=Path, help="import a board or WPA stack CSV")
    parser.add_argument("--sample-binary", type=Path, help="matching debug binary for CSV addresses")
    parser.add_argument("--hz", type=int, help="sampling frequency, required for CSV")
    args = parser.parse_args()
    if args.runs < 1 or not args.app.is_file():
        parser.error("Supply an existing --app and a positive --runs count")
    if args.github and not args.source_root:
        parser.error("--github requires --source-root")
    if args.sample_binary and not args.samples:
        parser.error("--sample-binary requires --samples")
    if (args.samples and not args.hz) or (args.hz is not None and args.hz <= 0):
        parser.error("Provide the positive sample frequency with --hz")
    out, app = args.out.resolve(), args.app.resolve()
    out.mkdir(parents=True, exist_ok=True)
    paths, has_sources = capture(app, out, args.runs, args.source_root, args.github)
    results = analyze(paths, out)
    index(out, results, args.runs, has_sources, sampled=False)
    if args.perf or args.samples:
        folder = out / "sampling"
        folder.mkdir(exist_ok=True)
        source = (["--record", str(app)] if args.perf else
                  ["--csv", str(args.samples.resolve())])
        if args.sample_binary:
            source.extend(["--binary", str(args.sample_binary.resolve())])
        subprocess.run([sys.executable, str(TOOLS / "sample_profile.py"), "--hz",
                        str(args.hz or 997), "-o", str(out / "samples.html"), *source],
                       cwd=folder, check=True)
        index(out, results, args.runs, has_sources, sampled=True)
    failures = sum(row["failed"] for row in results)
    print(f"{failures} series over the regression threshold. The candidate includes an intentional delay.")
    print(f"Open {out / 'index.html'}")
    return int(args.gate and failures > 0)


if __name__ == "__main__":
    sys.exit(main())
