#!/usr/bin/env python3
"""tools/plot_profile.py ve tools/html_report.py için bağımlılıksız doğrulama testleri."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import flamegraph  # noqa: E402
import html_report  # noqa: E402
import plot_profile  # noqa: E402


def sample_json(scale: float = 1.0, name_suffix: str = "") -> dict:
    return {
        "mode": "bench",
        "clock": "mock",
        "ghz": 1.0,
        "overhead_ns": 5.0,
        "hook_tax_ns": 0.0,
        "entries": [
            {
                "name": f"op_fast{name_suffix}",
                "calls": 1000,
                "total_ns": 100000.0 * scale,
                "mean_ns": 100.0 * scale,
                "min_ns": 80.0 * scale,
                "max_ns": 500.0 * scale,
                "percentiles_ns": {
                    "50": 100.0 * scale,
                    "90": 120.0 * scale,
                    "99": 200.0 * scale,
                    "99.9": 400.0 * scale,
                    "99.99": 500.0 * scale,
                },
                "buckets": [
                    [90.0 * scale, 200],
                    [100.0 * scale, 400],
                    [120.0 * scale, 300],
                    [200.0 * scale, 90],
                    [400.0 * scale, 9],
                    [500.0 * scale, 1],
                ],
            },
            {
                "name": "evil</script><tag>",
                "calls": 10,
                "total_ns": 1000.0,
                "mean_ns": 100.0,
                "min_ns": 90.0,
                "max_ns": 110.0,
                "percentiles_ns": {"50": 100.0, "90": 105.0, "99": 110.0, "99.9": 110.0, "99.99": 110.0},
                "buckets": [[100.0, 9], [110.0, 1]],
            },
        ],
    }


def main():
    # 1) percentile_curve: boş / sıfır koruması ve monoton x
    assert plot_profile.percentile_curve([[100, 1], [110, 0]])[1] == [100]
    assert plot_profile._short("same_prefix_" * 5 + "tail").endswith("tail")
    assert plot_profile.percentile_curve([]) == ([], [])
    assert plot_profile.percentile_curve([[0.0, 0]]) == ([], [])
    xs, ys = plot_profile.percentile_curve([[100.0, 90], [200.0, 9], [500.0, 1]])
    assert len(xs) == 3 and xs[0] < xs[1] < xs[2]
    assert ys == [100.0, 200.0, 500.0]

    # 2) bucket_percentile ve rebin_histogram
    b = [[100.0, 50], [200.0, 40], [300.0, 9], [1000.0, 1]]
    assert plot_profile.bucket_percentile(b, 50.0) == 100.0
    assert plot_profile.bucket_percentile(b, 99.0) == 300.0
    centers, counts, tail = plot_profile.rebin_histogram(b, 0.0, 400.0, n_bins=8)
    assert len(centers) == 8 and sum(counts) == 99 and tail == 1

    # 3) compute_diff: 2x hızlanma
    base_ds = {"label": "v0", "entries": sample_json(2.0)["entries"]}
    cand_ds = {"label": "v1", "entries": sample_json(1.0)["entries"]}
    diff = plot_profile.compute_diff(base_ds, cand_ds, metric="99")
    fast = [r for r in diff if r["name"] == "op_fast"][0]
    assert abs(fast["speedup"] - 2.0) < 1e-6
    assert abs(fast["pct_change"] - (-50.0)) < 1e-6

    # 4) HTML üretimi: </script> kaçışı ve CLI uçtan uca test (matplotlib gerektirmez)
    with tempfile.TemporaryDirectory() as td:
        p0 = Path(td) / "v0.json"
        p1 = Path(td) / "v1.json"
        out_html = Path(td) / "report.html"
        p0.write_text(json.dumps(sample_json(2.0)), encoding="utf-8")
        p1.write_text(json.dumps(sample_json(1.0)), encoding="utf-8")

        res = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "plot_profile.py"), str(p0), str(p1), "-o", str(out_html)],
            capture_output=True,
            text=True,
            check=True,
        )
        assert "Wrote (HTML)" in res.stdout
        html = out_html.read_text(encoding="utf-8")
        assert '<html lang="en">' in html and "Latency by percentile" in html
        assert 'id="search"' in html and "Top 6 by total time" in html
        assert "<!DOCTYPE html>" in html
        assert "evil<\\/script><tag>" in html
        assert "evil</script>" not in html

        # 5) TimeSeries JSON -> Heatmap matrisi + etkileşimli HTML CLI testi
        ts_doc = {
            "mode": "timeseries",
            "name": "feed_test",
            "clock": "mock",
            "ghz": 1.0,
            "overhead_ns": 0.0,
            "slice_ms": 25.0,
            "dropped": 0,
            "slices": [
                {
                    "t_ms": 0.0, "calls": 100, "min_ns": 50.0, "mean_ns": 100.0,
                    "p50_ns": 100.0, "p90_ns": 150.0, "p99_ns": 300.0, "p999_ns": 400.0,
                    "max_ns": 500.0, "buckets": [[100.0, 70], [200.0, 25], [500.0, 5]],
                },
                {
                    "t_ms": 25.0, "calls": 100, "min_ns": 60.0, "mean_ns": 400.0,
                    "p50_ns": 200.0, "p90_ns": 800.0, "p99_ns": 2000.0, "p999_ns": 3000.0,
                    "max_ns": 4000.0, "buckets": [[200.0, 60], [1000.0, 35], [4000.0, 5]],
                },
            ],
        }
        t_edges, y_edges, grid = plot_profile.build_heatmap_grid(ts_doc["slices"], n_y_bins=12)
        assert len(t_edges) == 3 and len(y_edges) == 13 and len(grid) == 12
        assert sum(sum(r) for r in grid) == 200

        p_ts = Path(td) / "ts.json"
        out_ts_html = Path(td) / "ts.html"
        p_ts.write_text(json.dumps(ts_doc), encoding="utf-8")
        res_ts = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "plot_profile.py"), str(p_ts), "-o", str(out_ts_html)],
            capture_output=True, text=True, check=True,
        )
        assert "TimeSeries HTML" in res_ts.stdout
        ts_html = out_ts_html.read_text(encoding="utf-8")
        assert "svgHeat" in ts_html and "Latency over time" in ts_html
        assert '<html lang="en">' in ts_html

        # 6) Flame Graph (.folded) -> ağaç + SVG + etkileşimli HTML CLI testi
        p_fg = Path(td) / "stacks.folded"
        p_fg.write_text(
            "main;on_message;parse 5000\n"
            "main;on_message;risk_check 1000\n"
            "main;on_message 2000\n",
            encoding="utf-8",
        )
        tree = flamegraph.build_tree(flamegraph.parse_folded(str(p_fg)))
        assert tree["total"] == 8000 and tree["self"] == 0
        out_fg_html = Path(td) / "flame.html"
        out_fg_svg = Path(td) / "flame.svg"
        subprocess.run(
            [sys.executable, str(ROOT / "tools" / "plot_profile.py"), str(p_fg), "-o", str(out_fg_html)],
            capture_output=True, text=True, check=True,
        )
        subprocess.run(
            [sys.executable, str(ROOT / "tools" / "plot_profile.py"), str(p_fg), "-o", str(out_fg_svg)],
            capture_output=True, text=True, check=True,
        )
        assert "on_message" in out_fg_html.read_text(encoding="utf-8")
        svg_txt = out_fg_svg.read_text(encoding="utf-8")
        assert "<svg" in svg_txt and "parse" in svg_txt

    print("OK: plot_profile, html_report ve flamegraph testleri gecti")


if __name__ == "__main__":
    main()
