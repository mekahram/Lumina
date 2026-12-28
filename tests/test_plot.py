#!/usr/bin/env python3
"""tools/plot_profile.py ve tools/html_report.py için bağımlılıksız doğrulama testleri."""
import json
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from unittest.mock import Mock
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


def test_flame_filters():
    """Exercise the embedded JS when Node is available, without browser packages."""
    node = shutil.which("node")
    if not node:
        return
    tree = flamegraph.build_tree([
        (["main", "std::wrapper", "parse", "parse"], 4000),
        (["main", "std::wrapper", "parse"], 1000),
        (["main", "std::wrapper"], 500),
        (["main", "render"], 3000),
        (["other", "parse"], 1500),
    ])
    script = "const ROOT = " + json.dumps(tree) + ";\n" + flamegraph._VIEW_JS + r"""
const assert = require("assert").strict;
const match = name => name === "parse";
const view = buildView(ROOT, match, false, makeHidden({standard:true}));
assert.equal(view.root.total, 10000);
assert.equal(view.matched, 6500);
const rows = rankFrames(view.root, 0);
const parse = rows.find(r => r.name === "parse");
assert.equal(parse.total, 6500);
assert.equal(parse.self, 6500);
assert.equal(parse.largest.total, 5000);
assert.equal(parse.largest.start, 3000);
assert(!rows.some(r => r.name === "std::wrapper"));
const filtered = buildView(ROOT, match, true, makeHidden({}));
assert.equal(filtered.root.total, 6500);
assert.equal(rankFrames(filtered.root, 2000).find(r => r.name === "parse").total, 5000);
assert.equal(buildView(ROOT, () => false, true, makeHidden({})).root.total, 0);
assert.equal(ROOT.total, 10000);

// Namespace checks must not match return types, template arguments or parameters.
const app = makeHidden({application:true, vendors:"boost, Eigen, fmt"});
assert(app("void std::__1::sort<int>(int*)"));
assert(app("fmt::v11::format()"));
assert(app("?? +0x1111"));
assert(!app("std::string engine::format<fmt::tag>(std::vector<int> const&)"));
assert(!app("main"));
const owned = makeHidden({application:true, apps:"engine, trading::book"});
assert(!owned("engine::run()"));
assert(!owned("void trading::book::open<int>()"));
assert(owned("engine_extra::run(engine::Order)"));
assert(owned("main"));
const vendor = makeHidden({third:true, vendors:"boost, Eigen, custom::lib"});
assert(vendor("Eigen::Matrix<double, 3, 3>::sum()"));
assert(vendor("custom::lib::send()"));
assert(!vendor("custom::library::send()"));
assert(!vendor("engine::run(boost::thread)"));
assert(makeHidden({hidden:["legacy"]})("legacy::run()"));
const special = makeHidden({ctors:true, lambdas:true});
assert(special("engine::Book<int>::Book()"));
assert(special("engine::Book<int>::~Book()"));
assert(special("engine::run()::$_0::operator()() const"));
assert(special("engine::run()::{lambda(int)#1}::operator()(int) const"));
assert(!special("engine::Book<int>::read(std::function<void (int)>)"));
assert(!special("engine::submit<engine::run()::$_0>()"));
assert.equal(shortenTemplates("Book<std::vector<std::pair<int, double>>>::get<3>()"),
             "Book<…>::get<…>()");
assert.equal(shortenTemplates("Book<int>::operator<(Book<int> const&)"),
             "Book<…>::operator<(Book<…> const&)");
assert.equal(shortenTemplates("operator<<(int)"), "operator<<(int)");
assert.equal(shortenTemplates("func<partial"), "func<partial");

// Short labels must not merge specializations or change the saved profile.
const sample = {name:"all",total:9,self:0,children:[
  {name:"engine::read<int>()",total:4,self:4,children:[]},
  {name:"engine::read<long>()",total:5,self:5,children:[]}
]};
const visible = buildView(sample, name => name.includes("long"), false, owned);
assert.deepEqual(rankFrames(visible.root, 0).filter(r => r.name.startsWith("engine::"))
                 .map(r => r.self), [4, 5]);
assert.equal(visible.matched, 5);
assert.equal(symbolInfo(sample.children[0].name).short, symbolInfo(sample.children[1].name).short);
keepHotPath(visible.root);
assert.equal(visible.root.children.length, 1);
assert.equal(visible.root.children[0].source.name, "engine::read<long>()");
assert.equal(visible.root.children[0].start, 0);
assert.equal(visible.root.children[0].total, 5);
assert.equal(sample.children.length, 2);
keepHotPath(view.root);
assert.deepEqual(rankFrames(view.root, 0).map(r => r.name), ["main", "parse"]);
assert.equal(view.root.total, ROOT.total);
assert.equal(view.root.children[0].children[0].total, 5000);
"""
    subprocess.run([node, "-"], input=script, text=True, check=True)


def test_percentile_curves():
    # On the log-tail axis p0 is x=1 and p50 is x=2.
    assert plot_profile.percentile_curve([]) == ([], [])
    assert plot_profile.percentile_curve([[0.0, 0]]) == ([], [])
    assert plot_profile.percentile_curve([[10, 0], [100, 1], [110, 0]]) == (
        [1, 2, 10], [100, 100, 100])
    xs, ys = plot_profile.percentile_curve([[100, 90], [200, 9], [500, 1]], min_ns=80)
    assert xs == [1, 2, 10, 100, 1000]
    assert ys == [80, 100, 100, 200, 500]
    xs, ys = plot_profile.percentile_curve([[100, 50], [200, 50]])
    assert xs == [1, 2, 1000] and ys == [100, 100, 200]
    xs, ys = plot_profile.percentile_curve([[0, 2], [20, 6], [50, 2]], min_ns=0)
    assert xs == [1, 1.25, 2, 5, 100] and ys == [0.1, 0.1, 20, 20, 50]
    assert plot_profile.percentile_curve([[127, 1]], min_ns=120, max_ns=120)[1] == [120] * 3


def test_percentile_svg(html):
    """Check the actual SVG paths emitted by the standalone HTML report."""
    node = shutil.which("node")
    if not node:
        return
    render = html[html.index("function renderPercentile()"):html.index("// --- 2) Histogram")]
    script = html_report._AXIS_JS + render + r"""
const assert = require("assert").strict;
const ranked = [
  {entry: {min_ns: 80, buckets: [[100, 50], [120, 50]]}},
  {entry: {min_ns: 90, buckets: [[0, 0], [100, 90], [120, 10]]}},
  {entry: {min_ns: 120, max_ns: 120, buckets: [[127, 1]]}},
  {entry: {min_ns: 0, buckets: [[0, 0]]}}
];
const el = (tag, attrs, text) => ({tag, ...attrs, text, addEventListener() {}});
for (const checked of [false, true]) {
  const paths = [];
  const ticks = {};
  global.document = {getElementById: () => ({
    checked, appendChild(n) {
      if (n.tag === "path") paths.push(n.d);
      if (n.tag === "text") ticks[n.text] = n.x;
    }
  })};
  renderPercentile();
  assert.equal(paths.length, 3);
  for (const d of paths) {
    const [start, median] = d.split(" ");
    assert(start.startsWith("M" + ticks["0%"].toFixed(1) + ","));
    assert(median.startsWith("L" + ticks["50%"].toFixed(1) + ","));
    assert(!/NaN|Infinity/.test(d));
  }
  const heights = paths[2].split(" ").map(point => point.split(",")[1]);
  assert.equal(new Set(heights).size, 1);
}
"""
    subprocess.run([node, "-"], input=script, text=True, check=True)


def test_timing_mode(html):
    if not shutil.which("node"):
        return
    code = html[html.index("function setupTiming()"):html.index("setupTiming();")]
    script = """
const nodes={timingTools:{hidden:true}, timingMode:{}};
const document={getElementById:id=>nodes[id]};
const SERIES=[{entry:{total_ns:6,raw:{total_ns:10},self_ns:2,child_calls:1}}, {entry:{total_ns:9}}];
const openSource=null;
let renders=0;
function renderHeader(){}
function renderAllCharts(){renders++}
function renderTable(){}
""" + code + """
setupTiming();
if(nodes.timingTools.hidden) throw Error("Timing control hidden");
for(const [mode,total] of [["raw",10],["corrected",6]]){
    nodes.timingMode.value=mode;
    nodes.timingMode.onchange();
    if(SERIES[0].entry.total_ns!==total || SERIES[1].entry.total_ns!==9) throw Error(mode);
}
if(renders!==2) throw Error("Missing redraw");
"""
    subprocess.run(["node", "-"], input=script, text=True, check=True)


def test_zero_diff_html(html):
    if not shutil.which("node"):
        return
    script = html[html.index("// --- 5) Diff"):html.index("// SOURCE_VIEW", html.index("// --- 5) Diff"))]
    script += r"""
const assert = require("assert").strict;
const entry = (name, n) => ({name, mean_ns:n, percentiles_ns:{"50":n,"99":n,"99.9":n}});
const DATA = {datasets: [[0,100,0,100],[100,0,0,50]].map(a=>({entries:a.map((n,i)=>entry(String(i), n))}))};
const el = (tag, attrs, text) => ({tag,...attrs,text,children:[],addEventListener(){},setAttribute(){},
    appendChild(c){this.children.push(c)}, replaceChildren(){this.children=[]}});
const nodes = {diffBase:{value:0},diffCand:{value:1},diffMetric:{value:"99"},svgDiff:el("svg"),diffTable:el("table")};
const document = {getElementById:id=>nodes[id],createElement:el};
const shortName=String,fmtNs=String,hideTooltip=()=>{};
renderDiff();
const svg=nodes.svgDiff.children;
for(const n of svg) for(const k of ["x","width","x1","x2"]) if(k in n) assert(Number.isFinite(n[k]));
assert.equal(svg.filter(n=>n.tag==="rect").length, 1);
const rows=nodes.diffTable.children[1].children;
["0× (N/A)", "N/A (-100%)", "Both 0 ns", "2× (-50%)"].forEach((label,i)=>{
    assert(svg.some(n=>n.text===label));
    for(const j of [2,4,6]) assert(rows[i].children[j].innerHTML.includes(label));
});
"""
    subprocess.run(["node", "-"], input=script, text=True, check=True)


def main():
    test_flame_filters()
    test_percentile_curves()
    assert plot_profile._short("same_prefix_" * 5 + "tail").endswith("tail")

    boundary = [[10, 999], [100, 1]]
    assert plot_profile.bucket_percentile(boundary, 99.9) == 10
    assert plot_profile.bucket_percentile(boundary, 99.9001) == 100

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

    for before, after, ratio, change in [(0, 1, 0, None), (1, 0, None, -100), (0, 0, None, None)]:
        row = plot_profile.compute_diff(sample_json(before), sample_json(after))[0]
        assert (row["speedup"], row["pct_change"]) == (ratio, change)
        ax = Mock()
        plot_profile._draw_diff(ax, dict(sample_json(before), label="old"),
                                dict(sample_json(after), label="new"), "99", limit=1)
        assert ax.barh.call_args.args[1] == [0]
        assert ax.text.call_args.args[2] in ("0× (N/A)", "N/A (-100%)", "Both 0 ns")

    # 4) HTML üretimi: </script> kaçışı ve CLI uçtan uca test (matplotlib gerektirmez)
    with tempfile.TemporaryDirectory() as td:
        p0 = Path(td) / "v0.json"
        p1 = Path(td) / "v1.json"
        out_html = Path(td) / "report.html"
        p0.write_text(json.dumps(sample_json(2.0)), encoding="utf-8")
        p1.write_text(json.dumps(dict(sample_json(1.0), rejected=1, dropped=2, dropped_stacks=3)), encoding="utf-8")
        meta = plot_profile.load_datasets([str(p1)])[0]["meta"]
        assert (meta["rejected"], meta["dropped"], meta["dropped_stacks"]) == (1, 2, 3)

        res = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "plot_profile.py"), str(p0), str(p1), "-o", str(out_html)],
            capture_output=True,
            text=True,
            check=True,
        )
        assert "Wrote (HTML)" in res.stdout
        html = out_html.read_text(encoding="utf-8")
        test_percentile_svg(html)
        test_zero_diff_html(html)
        test_timing_mode(html)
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
        fg_html = out_fg_html.read_text(encoding="utf-8")
        assert "on_message" in fg_html and "Reset zoom" in fg_html
        for control in ("Application Only", "Hide Standard Library", "Hide Third Party",
                        "Hide Constructors &amp; Destructors", "Collapse Templates",
                        "Hide Lambda Functions", "Show Hot Path Only", "Customize namespaces"):
            assert control in fg_html
        if shutil.which("node"):
            script = fg_html.split("<script>", 1)[1].split("</script>", 1)[0]
            subprocess.run(["node", "--check"], input=script, text=True, check=True)
        svg_txt = out_fg_svg.read_text(encoding="utf-8")
        assert "<svg" in svg_txt and "parse" in svg_txt
        assert "62.50%" in svg_txt and "total:" in svg_txt
        assert flamegraph._flame_color("parse") in svg_txt

        # Tiny branches should not reserve blank rows above visible frames.
        sparse = flamegraph.build_tree([(["work"], 100000), (["a", "b", "c", "d"], 1)])
        single = flamegraph.build_tree([(["work"], 100000)])
        sparse_svg = ET.fromstring(flamegraph.build_svg(sparse))
        assert sparse_svg.get("height") == ET.fromstring(flamegraph.build_svg(single)).get("height")
        assert sparse_svg.find(".//{*}title") is not None
        assert sparse["total"] == 100001

    print("OK: plot_profile, html_report ve flamegraph testleri gecti")


if __name__ == "__main__":
    main()
