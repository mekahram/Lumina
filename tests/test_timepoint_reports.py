"""Cross-check every exported duration against the original integer timestamps."""
import csv
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import html_report  # noqa: E402


def check_timeline(root, points, rate):
    timeline = json.loads((root / "timeline.json").read_text())
    assert timeline["names"] == ["Received", "Decoded", "Checked", "Published"]
    assert timeline["dropped"] == 0 and timeline["ticks_per_ns"] == rate
    assert timeline["ticks"] == [[str(v) for v in row[1:]] for row in points]
    subprocess.run([sys.executable, str(ROOT / "tools/plot_profile.py"), "timeline.json"],
                   cwd=root, check=True)
    path = root / "timeline.html"
    page = path.read_text(encoding="utf-8")
    assert "Latency matrix" in page and "Raw ticks" in page and "__TIMELINE__" not in page
    if shutil.which("node"):
        subprocess.run(["node", str(ROOT / "tests/test_timeline.js"), str(path)], check=True)

    unsafe = "</script><img src=x>"
    doc = dict(timeline, names=["A", unsafe], ticks=[["0", str(2**64-1)]])
    html_report.write_timeline_html(doc, path, unsafe)
    assert unsafe not in path.read_text(encoding="utf-8")
    for invalid in (dict(ticks=[]), dict(ticks=[["1"]]), dict(ticks=[["1","0"]]),
                    dict(ticks=[["0",str(2**64)]]), dict(ticks=[[1,2]]),
                    dict(ticks_per_ns=0), dict(names=["A","A"])):
        try:
            html_report.write_timeline_html(dict(doc, **invalid), path)
        except ValueError:
            continue
        raise AssertionError(f"Accepted invalid timeline: {invalid}")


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
        check_timeline(root, points, rate)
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
