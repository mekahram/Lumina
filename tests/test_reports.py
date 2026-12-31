import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import trace_report as report
import resolve_symbols
import serve_profile
import sample_profile
import check_regression as checks


def fixture():
    entries = [dict(id=i, name=name, kind="scope", calls=1, budget_ns=1, violations=0,
                    value=0, min_ns=5, max_ns=5, p99_ns=5, p50_ns=5, total_ns=5)
               for i, name in enumerate(["outer", "inner", "</script>"])]
    thread = dict(id=1, name="IO", entries=entries, dropped=0, incomplete=0, overflow=0, migrations=1)
    return dict(mode="trace", version=1, threads=[thread], resolution_ns=1, overhead_ns=2,
                storage_bytes=500, clock="test", rejected=0,
                events=[[1, 0, 100, 50, 0, 2, 3, 0], [1, 1, 105, 20, 2, 2, 2, 0],
                        [1, 2, 130, 5, 1, 3, 3, 0]])


class Reports(unittest.TestCase):
    def test_nested_timing(self):
        doc = fixture()
        self.assertEqual(report.index(doc, corrected=True)[2], [25, 20, 5])
        doc["corrected_durations_ns"] = [34, 13, 4]
        self.assertEqual(report.index(doc)[2], [25, 20, 5])
        self.assertEqual(report.index(doc, corrected=True)[2], [17, 13, 4])
        self.assertEqual(sum(int(row.rsplit(" ", 1)[1]) for row in report.folded(doc).splitlines()), 34)
        for durations in ([1], [51, 13, 4], [34, -1, 4]):
            with self.assertRaises(ValueError):
                report.index(dict(doc, corrected_durations_ns=durations))

    def test_regression(self):
        self.assertAlmostEqual(checks.stats([1, 2, 3])["stddev_ns"], 1)
        self.assertIsNone(checks.stats([1])["ci95_ns"])
        self.assertLess(checks.stats([1, 2, 3])["ci95_ns"][0], 2)
        with tempfile.TemporaryDirectory() as d:
            f = Path(d) / "report.json"
            f.write_text(json.dumps(fixture()))
            base = checks.series([f, f], "p99", True)
            self.assertTrue(checks.compare(base, {}, 0, 0)[0]["failed"])
            self.assertFalse(checks.compare(base, base, 0, 0)[0]["failed"])
            classic = {"mode": "bench", "entries": [dict(name="bench", calls=2, percentiles_ns={"99": 6})]}
            f.write_text(json.dumps(classic))
            other = checks.series([f], "p99", False)
            self.assertTrue(checks.compare({"bench": checks.stats([5])}, other, 10, 0)[0]["failed"])

    def test_quality_limits(self):
        with tempfile.TemporaryDirectory() as d:
            ref, run = Path(d)/"base.json", Path(d)/"run.json"
            quality = dict(attempted=100, retained=99, discarded=1,
                           estimated_clock_fraction=.2, calibration_spread_pct=.5)
            entry = dict(name="fn", calls=99, quality=quality, percentiles_ns={"99": 10})
            doc = dict(mode="bench", entries=[entry])
            ref.write_text(json.dumps(doc))
            run.write_text(json.dumps(doc))

            def compare(*options):
                return subprocess.run([sys.executable, checks.__file__, "--baseline", str(ref),
                                       "--candidate", str(run), *options], capture_output=True, text=True)

            limits = ["--min-samples", "99", "--max-discard-ratio", ".01",
                      "--max-clock-overhead", ".20", "--max-calibration-spread", ".5"]
            self.assertEqual(compare("--strict", *limits).returncode, 0)
            self.assertEqual(compare().returncode, 0)
            for flag, value in zip(limits[::2], ("100", ".009", ".19", ".49")):
                result = compare(flag, value)
                self.assertEqual(result.returncode, 2)
                self.assertIn(flag, result.stderr)
                self.assertIn(str(ref), result.stderr)
            for flag, value in zip(limits[::2], ("0", "1.01", "nan", "-1")):
                self.assertEqual(compare(flag, value).returncode, 2)

            quality.update(attempted=1000, retained=1, discarded=999)
            entry["calls"] = 1
            run.write_text(json.dumps(doc))
            result = compare("--strict")
            self.assertEqual(result.returncode, 2)
            self.assertIn("999/1000", result.stderr)
            self.assertIn(str(run), result.stderr)
            self.assertEqual(compare("--min-samples", "2").returncode, 2)
            quality["retained"] = 2
            run.write_text(json.dumps(doc))
            self.assertIn("inconsistent", compare("--max-discard-ratio", "1").stderr)
            del entry["quality"]
            run.write_text(json.dumps(doc))
            self.assertEqual(compare("--strict").returncode, 0)
            for flag in limits[2::2]:
                self.assertEqual(compare(flag, "1").returncode, 2)

    def test_percentile_decisions(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "trace.json"
            doc = fixture()
            lane = doc["threads"][0]
            entry = lane["entries"][0]
            lane["entries"] = [entry]
            entry.update(kind="period", calls=1000, budget_ns=5000)
            doc["corrected_durations_ns"] = [0] * 1000
            runs = []
            for jitter in (1023, 1024, 1151):
                # Older exports have coarse estimates but retain exact intervals.
                entry["p99_ns"] = 1023 if jitter == 1023 else 1151
                doc["events"] = [[1, 0, i, 0, 0, 0, 0, 5000 - (jitter if i < 990 else 2000)]
                                 for i in range(1000)]
                path.write_text(json.dumps(doc))
                runs.append(checks.series([path], "p99", True))
            self.assertFalse(checks.compare(runs[0], runs[1], 5, 0)[0]["failed"])
            self.assertTrue(checks.compare(runs[1], runs[2], 5, 0)[0]["failed"])
            doc["events"].pop()
            doc["corrected_durations_ns"].pop()
            for version in ("legacy", "current"):
                if version == "current":
                    entry["percentiles_exact"] = False
                path.write_text(json.dumps(doc))
                with self.assertRaisesRegex(ValueError, "Incomplete"):
                    checks.series([path], "p99", False)
                self.assertTrue(checks.series([path], "mean", False))

    def test_counter_regression(self):
        with tempfile.TemporaryDirectory() as d:
            base, candidate, output = [Path(d) / name for name in ("a.json", "b.json", "out.json")]
            doc = fixture()
            entries = doc["threads"][0]["entries"]
            counter = entries[0]
            counter.update(kind="counter", name="cycles", value=20, calls=2, budget_ns=0, p99_ns=0)
            base.write_text(json.dumps(doc))
            counter.update(value=1000, calls=1)
            candidate.write_text(json.dumps(doc))
            cmd = [sys.executable, checks.__file__, "--baseline", str(base),
                   "--candidate", str(candidate), "--strict", "-o", str(output)]
            timed = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(timed.returncode, 0, timed.stderr)
            self.assertNotIn("cycles", timed.stdout)
            result = subprocess.run(cmd + ["--metric", "counter-mean"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 1, result.stderr)
            rows = json.loads(output.read_text())["results"]
            self.assertEqual(len(rows), 1)
            self.assertEqual(rows[0]["baseline"]["mean_count"], 10)
            self.assertEqual(rows[0]["candidate"]["mean_count"], 1000)
            self.assertNotIn("_ns", json.dumps(rows))
            self.assertNotIn(" ns", result.stdout)
            del entries[1:]
            candidate.write_text(json.dumps(doc))
            with self.assertRaisesRegex(ValueError, "counter-mean"):
                checks.series([candidate], "p99", False)

    def test_classic_loss(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "instrument.json"
            doc = dict(mode="instrument", entries=[dict(name="worker", calls=1000, percentiles_ns={"99": 10})])
            baseline = Path(d) / "baseline.json"
            baseline.write_text(json.dumps(doc))
            for field in ("rejected", "dropped", "dropped_stacks"):
                with self.subTest(field=field):
                    path.write_text(json.dumps({**doc, field: 1}))
                    self.assertIn("worker", checks.series([path], "p99", False))
                    with self.assertRaises(ValueError):
                        checks.series([path], "p99", True)
                    result = subprocess.run([sys.executable, checks.__file__, "--strict",
                                             "--baseline", str(baseline), "--candidate", str(path)],
                                            capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2, result.stdout)
                    self.assertIn(str(path), result.stderr)

    def test_live(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/"live.json"
            live = serve_profile.Snapshot(p)
            live.refresh()
            self.assertFalse(live.page)
            p.write_text(json.dumps(fixture()))
            live.refresh()
            previous = live.page
            self.assertIn(live.revision.encode(), previous)
            self.assertNotIn(b"LAT_REVISION", previous)
            p.write_text("{")
            live.refresh()
            self.assertEqual(live.page, previous)
            p.write_text(json.dumps(dict(fixture(), clock="next")))
            live.refresh()
            self.assertNotEqual(live.page, previous)

    def test_windows_recording(self):
        with tempfile.TemporaryDirectory() as d, patch("sample_profile.subprocess.run") as run:
            p = Path(d)/"sample.etl"
            run.side_effect = [None, OSError("workload failed"), None]
            with self.assertRaises(OSError):
                sample_profile.record_windows(["workload.exe"], p)
            start, workload, stop = [call[0][0] for call in run.call_args_list]
            self.assertEqual(start[-2:], stop[-2:])
            self.assertEqual(workload, ["workload.exe"])
            self.assertEqual(stop[:2], ["wpr", "-stop"])
            run.reset_mock()
            run.side_effect = OSError("recording unavailable")
            with self.assertRaises(OSError):
                sample_profile.record_windows(["x"], p)
            self.assertEqual(run.call_count, 1)

    def test_samples(self):
        perf = ["app 1 cycles:", "   12 foo+0x4 (foo.so)", "   13 main (app)", "",
                "app 1 cycles:", "   14 worker (app)"]
        self.assertEqual(sample_profile.convert(sample_profile.perf_rows(perf), 1000),
                         [(["main", "foo"], 1000000), (["worker"], 1000000)])
        rows = sample_profile.csv_rows(["Stack,CPU,Count", "main;run,2,4"])
        self.assertEqual(sample_profile.convert(rows, 100), [(["CPU 2", "main", "run"], 40000000)])
        with self.assertRaises(ValueError):
            sample_profile.convert([], 100)

    def test_trace(self):
        data = fixture()
        self.assertEqual(report.index(data)[1:], ([-1, 0, 0], [25, 20, 5]))
        self.assertIn("IO;inner;outer 20", report.folded(data, "1", True))
        self.assertIn("IO;outer 25", report.folded(data, "IO"))
        chrome = report.perfetto(data)["traceEvents"]
        self.assertEqual(chrome[0]["args"]["name"], "IO")
        self.assertEqual(chrome[1]["dur"], 0.05)
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "run.lat"
            events = data.pop("events")
            meta = json.dumps(data).encode()
            p.write_bytes(b"LAT1"+len(meta).to_bytes(8, "little")+meta+
                          b"".join(report.EVENT.pack(*e) for e in events))
            self.assertEqual(report.index(report.read(p))[2], [25, 20, 5])
            p.write_bytes(p.read_bytes()[:-1])
            with self.assertRaises(ValueError):
                report.read(p)

    def test_symbols(self):
        data = fixture()
        slot = data["threads"][0]["entries"][0]
        slot.update(name="0x42")
        self.assertEqual(resolve_symbols.resolve(data, Path("missing")), (0, 0))
        slot.update(kind="function")
        with self.assertRaises(FileNotFoundError):
            resolve_symbols.resolve(data, Path("missing"))

    def test_diff_and_html(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = Path(d)/"a.folded", Path(d)/"b.folded"
            a.write_text("A;B 10\nA;B 20\n")
            b.write_text("A;C 40\n")
            diff = report.differential([a, b])
            root = diff["diff"]
            self.assertEqual((root["before"], root["after"]), (30, 40))
            self.assertEqual(len(root["children"][0]["children"]), 2)
            timed = fixture()
            timed["corrected_durations_ns"] = [34, 13, 4]
            # First event meets its budget exactly after correction, second is late,
            # third has no budget. Timeline geometry must still use raw durations.
            for entry, budget in zip(timed["threads"][0]["entries"], (34, 12, 0)):
                entry["budget_ns"] = budget
            timed["threads"][0]["entries"][0].update(
                raw=dict(total_ns=50, self_ns=25), total_ns=34, self_ns=17,
                instrumentation_overhead_ns=16, overhead_ratio=0.32, child_calls=2, descendant_calls=2)
            detailed = fixture()
            detailed.update(capacity=dict(max_threads=2, max_functions=3, events_per_thread=3, max_counter_scopes=2,
                                          max_stack_depth=4, memory_limit=600),
                            rejected_threads=0, suggested=dict(max_threads=2, max_functions=4,
                            events_per_thread=5, max_stack_depth=4, max_counter_scopes=2, storage_bytes=800))
            lane = detailed["threads"][0]
            lane.update(dropped=3, counter_scopes_used=1, counter_scope_overflows=0, events_used=3, functions_used=3, peak_depth=2,
                        event_buffer_overflows=2, function_table_overflows=1,
                        stack_overflows=0, incomplete_scopes=0)
            lane["entries"][0].update(kind="counter_scope", ipc=1.5, ipc_windows=1,
                counters=dict(cycles=dict(count=100, windows=1, unavailable=0, enabled_ns=400, running_ns=200),
                              cache_misses=dict(windows=0, unavailable=1)))
            for data in [fixture(), detailed, timed, diff]:
                page = report.render(data, "</script>")
                self.assertEqual(page.count("</script>"), 2)
                if shutil.which("node"):
                    script = page.split("<script>")[1].split("</script>")[0]
                    payload = page.split('id="payload">')[1].split("</script>")[0]
                    mock = """
const bars=[], elements={}, window={devicePixelRatio:1};
function element(){return {children:[], style:{},clientWidth:1100,value:"",
  append(c){this.children.push(c)},replaceChildren(){this.children=[]},
  setAttribute(k,v){if(v==="Timing")elements.timing=this},getContext(){return {scale(){},fillRect(x,y,w){bars.push([this.fillStyle,w])},fillText(){}}}}}
const document={createElement:element,getElementById:k=>elements[k]||(elements[k]=element())};
document.getElementById("payload").textContent=""" + json.dumps(payload) + ";"
                    test = """
search.oninput();
if(doc.capacity){
  const flatten=n=>[n.textContent,...n.children.flatMap(flatten)];
  const rows=flatten(elements.body).join(" ");
  for(const token of ["Recording capacity","max_functions ≥ 4","events_per_thread ≥ 5",
                      "increase memory_limit","Scope counters","1.500","50.0%","cache_misses"])
    if(!rows.includes(token))throw Error("Missing "+token);
}
if(doc.corrected_durations_ns){
  const slot = doc.threads[0].entries[0];
  for (const [mode,total] of [["raw",50],["corrected",34]]) {
    bars.length=0;
    elements.timing.value=mode;
    elements.timing.onchange();
    if(bars.length!==3 || bars[0][1]!==1099 ||
       bars.map(([color])=>color==="#c2324c").join()!=="false,true,false")
      throw Error("Incorrect timeline budgets or geometry in "+mode+JSON.stringify(bars));
    if(slot.total_ns!==total) throw Error("Bad total in "+mode);
  }
}
"""
                    subprocess.run(["node"], input=mock+script+test, text=True, check=True)


if __name__ == "__main__":
    unittest.main()
