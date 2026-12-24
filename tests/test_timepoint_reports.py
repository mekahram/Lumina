"""Cross-check every exported duration against the original integer timestamps."""
import csv
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def main():
    app = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        subprocess.run([str(app)], cwd=root, check=True)
        with (root / "points.csv").open() as stream:
            rate = float(next(stream).split("ticks_per_ns=")[1])
            rows = list(csv.reader(stream))
        assert rows[0][0] == "iteration"
        points = [list(map(int, row)) for row in rows[1:]]
        assert len(points) == 4096 and rate > 0
        expected = {key: [] for key in ("Decode", "Risk check", "Publish", "Packet", "Start to start")}
        for i, (seq, a, b, c, d) in enumerate(points):
            assert seq == i + 1 and a <= b <= c <= d
            for name, ticks in zip(expected, (b-a, c-b, d-c, d-a)):
                expected[name].append(ticks / rate)
            if i:
                expected["Start to start"].append((a - points[i-1][1]) / rate)

        doc = json.loads((root / "timings.json").read_text())
        assert doc["mode"] == "measurements" and doc["overhead_ns"] == 0
        assert [e["name"] for e in doc["entries"]] == list(expected)
        with (root / "timings.csv").open() as stream:
            next(stream)
            summary = list(csv.DictReader(stream))
        assert len(summary) == len(expected)
        for e, row in zip(doc["entries"], summary):
            samples = expected[e["name"]]
            assert row["name"] == e["name"]
            assert int(row["calls"]) == e["calls"] == len(e["samples_ns"]) == len(samples)
            assert sum(count for _, count in e["buckets"]) == e["calls"]
            assert all(abs(a - b) < 0.006 for a, b in zip(samples, e["samples_ns"]))
            assert abs(sum(samples) - e["total_ns"]) < 0.06

        subprocess.run([sys.executable, str(ROOT / "tools/plot_profile.py"), "timings.json",
                        "-o", "timings.html"], cwd=root, check=True)
        html = (root / "timings.html").read_text()
        assert "Latency by iteration" in html and '"samples_ns"' in html
        if shutil.which("node"):
            subprocess.run(["node", str(ROOT / "tests/test_iterations.js"), "timings.html"],
                           cwd=root, check=True)


if __name__ == "__main__":
    main()
