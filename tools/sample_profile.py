#!/usr/bin/env python3
"""Turn Linux perf or root-first stack CSV samples into estimated CPU-time flame graphs."""
import argparse
from collections import Counter
import csv
from pathlib import Path
import re
import subprocess
import tempfile
import uuid

import flamegraph
import resolve_symbols


def perf_rows(lines):
    # perf script emits leaf-first frames, with samples separated by a blank line.
    stack = []
    for line in lines:
        if not line.strip():
            if stack:
                yield tuple(reversed(stack)), 1
                stack.clear()
            continue
        match = re.match(r"^\s+([0-9a-fA-F]+)\s+(.+?)\s+\(.*\)\s*$", line)
        if match:
            name = re.sub(r"\+0x[0-9a-fA-F]+(?:/0x[0-9a-fA-F]+)?$", "", match[2])
            stack.append(name if name != "[unknown]" else "0x"+match[1])
    if stack:
        yield tuple(reversed(stack)), 1


def csv_rows(lines, separator=";", leaf_first=False):
    for row in csv.DictReader(lines):
        path = [s.strip() for s in row["Stack"].split(separator) if s.strip()]
        if not path:
            continue
        if leaf_first:
            path.reverse()
        if row.get("CPU") not in (None, "", "-1"):
            path.insert(0, "CPU "+row["CPU"])
        n = int(row.get("Count", "1"))
        if n > 0:
            yield tuple(path), n


def convert(rows, hz, binary=None, tool=None, base=None):
    samples = Counter()
    for frames, n in rows:
        samples[frames] += n
    if not samples or hz <= 0 or hz > 10**9:
        raise ValueError("Expected stack samples and a frequency between 1 and 1,000,000,000 Hz")
    entries = {name: dict(name=name) for stack in samples for name in stack}
    if binary:
        resolve_symbols.resolve(dict(mode="instrument", entries=list(entries.values())), binary, tool, base)
    result = Counter()
    for frames, n in samples.items():
        names = [entries[name]["name"].replace(";", ":").replace("\n", " ").replace("\r", " ") for name in frames]
        result[tuple(names)] += n
    return [(list(stack), round(n*1e9/hz)) for stack, n in result.items()]


def record(command, hz):
    if not command:
        raise ValueError("Pass an executable and its arguments after --record")
    with tempfile.TemporaryDirectory() as directory:
        data = str(Path(directory)/"perf.data")
        subprocess.run(["perf", "record", "-e", "cpu-clock:u", "-F", str(hz),
                        "--call-graph", "fp", "-o", data, "--", *command], check=True)
        with subprocess.Popen(["perf", "script", "-i", data], stdout=subprocess.PIPE,
                              encoding="utf-8", errors="replace") as process:
            yield from perf_rows(process.stdout)
            if process.wait():
                raise ValueError("perf script failed")


def record_windows(command, output):
    """Run one command under a named Windows Performance Recorder CPU session."""
    if not command or output.suffix.lower() != ".etl" or output.exists():
        raise ValueError("Supply a workload and a new .etl output path")
    instance = ["-instancename", "Lumina"+uuid.uuid4().hex]
    subprocess.run(["wpr", "-start", "CPU", "-filemode", *instance], check=True)
    try:
        subprocess.run(command, check=True)
    finally:
        subprocess.run(["wpr", "-stop", str(output.resolve()), *instance], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--perf", type=Path, help="text from perf script")
    source.add_argument("--csv", type=Path, help="WPA or SampleBuffer CSV with Stack and optional CPU, Count")
    source.add_argument("--record", nargs=argparse.REMAINDER, help="Linux executable with arguments (last option)")
    source.add_argument("--wpr", nargs=argparse.REMAINDER,
                        help="Windows system-wide CPU recording during a command, saves an ETL (last option)")
    parser.add_argument("--hz", type=int, help="nominal sample frequency per CPU")
    parser.add_argument("--separator", default=";")
    parser.add_argument("--leaf-first", action="store_true")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--tool")
    parser.add_argument("--load-base", type=resolve_symbols.address)
    parser.add_argument("-o", "--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.wpr is not None:
            record_windows(args.wpr, args.output)
            return
        if not args.hz or not 1 <= args.hz <= 10**9:
            parser.error("Set --hz to the sampling frequency")
        if args.record is not None:
            rows = convert(record(args.record, args.hz), args.hz, args.binary, args.tool, args.load_base)
        else:
            with (args.csv or args.perf).open(encoding="utf-8-sig") as f:
                samples = csv_rows(f, args.separator, args.leaf_first) if args.csv else perf_rows(f)
                rows = convert(samples, args.hz, args.binary, args.tool, args.load_base)
        title = f"Sampled CPU time · estimate at {args.hz} Hz"
        if args.output.suffix == ".folded":
            data = "".join(";".join(path)+f" {weight}\n" for path, weight in rows)
        elif args.output.suffix in (".html", ".svg"):
            build = flamegraph.build_html if args.output.suffix == ".html" else flamegraph.build_svg
            data = build(flamegraph.build_tree(rows), title)
        else:
            parser.error("Choose .folded, .html or .svg")
        args.output.write_text(data, encoding="utf-8")
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
