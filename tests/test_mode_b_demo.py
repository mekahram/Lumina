"""Check the real demo output, including automatic hooks inside a manual budget."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import trace_report


class ModeB(unittest.TestCase):
    def check_capture(self, name):
        doc = trace_report.read(directory / (name + ".json"))
        binary = trace_report.read(directory / (name + ".lat"))
        self.assertEqual(doc, json.loads(json.dumps(binary)))
        self.assertEqual(doc["rejected"], 0)
        self.assertEqual(len(doc["events"]), len(doc["corrected_durations_ns"]))
        slots, parents, _ = trace_report.index(doc, corrected=True)
        self.assertEqual(doc["histogram_max_relative_error"], 0.125)
        samples = {key: ([], []) for key in slots}
        for event, duration in zip(doc["events"], doc["corrected_durations_ns"]):
            raw, corrected = samples[tuple(event[:2])]
            raw.append(event[3])
            corrected.append(duration)
        for key, entry in slots.items():
            if entry["kind"] in ("period", "counter"):
                self.assertNotIn("raw", entry)
                continue
            self.assertTrue(entry["percentiles_exact"])
            for series, values in zip((entry["raw"], entry), samples[key]):
                self.assertEqual(len(values), entry["calls"])
                self.assertEqual(sum(values), series["total_ns"])
                values.sort()
                for field, per_mille in (("p50_ns", 500), ("p99_ns", 990), ("p999_ns", 999)):
                    rank = (len(values) * per_mille + 999) // 1000
                    self.assertEqual(series[field], values[rank - 1])
            raw, corrected = entry["raw"]["total_ns"], entry["total_ns"]
            self.assertLessEqual(entry["self_ns"], corrected)
            self.assertLessEqual(entry["child_calls"], entry["descendant_calls"])
            self.assertEqual(entry["instrumentation_overhead_ns"], raw - corrected)
            self.assertAlmostEqual(entry["overhead_ratio"], (raw - corrected) / raw if raw else 0, places=5)
            for metric in ("min_ns", "p50_ns", "p99_ns", "p999_ns", "max_ns"):
                self.assertLessEqual(entry[metric], entry["raw"][metric])
        self.assertEqual([t["name"] for t in doc["threads"]], ["Primary", "Secondary"])
        for thread in doc["threads"]:
            for key in ("dropped", "overflow", "incomplete"):
                self.assertEqual(thread[key], 0, (name, thread["name"], key))
            entries = thread["entries"]
            self.assertFalse(any(e["name"] == "Warmup" or "feed::detail::" in e["name"] for e in entries))
            for kind, calls in (("allocation", 1), ("release", 1), ("lock", 128), ("period", 127)):
                self.assertEqual([e["calls"] for e in entries if e["kind"] == kind], [calls])
            scopes = [e for e in entries if e["kind"] == "scope"]
            self.assertEqual(len(scopes), 1)
            self.assertEqual(scopes[0]["calls"], 128)
            self.assertEqual(scopes[0]["budget_ns"], 500000)
            if name == "candidate" and thread["name"] == "Primary":
                self.assertGreaterEqual(scopes[0]["violations"], 8)
        # Check real stack nesting independently of elapsed time and compiler-specific signatures.
        paths = []
        for i, event in enumerate(doc["events"]):
            if slots[tuple(event[:2])]["name"].startswith("feed::flush_journal("):
                path = []
                while i >= 0:
                    slot = slots[tuple(doc["events"][i][:2])]
                    path.append(slot["name"].split("(")[0])
                    i = parents[i]
                paths.append(path[::-1])
        expected = ["feed::process_packet", "Update deadline", "feed::publish", "feed::flush_journal"]
        self.assertEqual(len(paths), 256)
        self.assertEqual(paths[0], expected)
        self.assertTrue(all(path == expected for path in paths))

    def test_sessions(self):
        for name in ("baseline", "candidate"):
            with self.subTest(name=name):
                self.check_capture(name)


if __name__ == "__main__":
    directory = Path(sys.argv.pop(1))
    unittest.main()
