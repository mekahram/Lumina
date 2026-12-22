"""Regression tests for offline source correlation, without a running profiler."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import source_correlation as sc
import trace_report
import html_report


def trace():
    a = dict(id=1, name="engine::price(int)", kind="function", total_ns=90, p99_ns=45)
    b = dict(id=2, name="check", kind="scope", total_ns=40, p99_ns=20)
    c = dict(id=3, name="engine::price(double)", kind="function", total_ns=18, p99_ns=9)
    return dict(mode="trace", version=1, threads=[dict(id=0, name="Feed", entries=[a, b, c])],
                events=[[0, 1, 100, 45, 0, 1, 1, 0], [0, 2, 101, 20, 1, 1, 1, 0],
                        [0, 3, 102, 9, 2, 1, 1, 0]])


class SourceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.cpp = self.root / "work.cpp"
        self.cpp.write_text("namespace engine {\nint price(int x) { return x; }\n"
                            "double price(double x) { return x; }\n}\nint main() { return 0; }\n")
        self.binary = self.root / "test app"
        self.binary.touch()

    def test_offline_view(self):
        self.cpp.write_text("int f() {}\n// </script><script>throw 1</script>\nint g() {}\n")
        doc = trace()
        doc.update(clock="test", overhead_ns=0, resolution_ns=1, storage_bytes=4000, rejected=0)
        thread = doc["threads"][0]
        thread.update(dropped=0, incomplete=0, overflow=0, migrations=0)
        for entry in thread["entries"]:
            entry.update(calls=2, p50_ns=5, max_ns=entry["p99_ns"], budget_ns=0, violations=0, value=0)
        for (_, entry), n in zip(sc.functions(doc), [1, 3]):
            entry["source"] = f"work.cpp:{n}"
        self.assertEqual(sc.correlate(doc, self.root), (2, 2))
        sc.add_baseline(trace(), doc)
        doc["sources"]["work.cpp:1"]["url"] = "javascript:alert(1)"
        doc["line_samples"] = dict(samples=2, mapped=2, files={"work.cpp": {"3": 2}})
        page = trace_report.render(doc)
        self.assertEqual(page.count("</script>"), 2)
        self.assertIn("function sourceView", page)
        classic = dict(label="example", entries=thread["entries"], sources=doc["sources"])
        report = html_report.build_html_report([classic])
        self.assertIn("function sourceView", report)
        self.assertNotIn("</script><script>throw", report)
        if shutil.which("node"):
            path = self.root / "report.html"
            path.write_text(page)
            subprocess.run(["node", str(Path(__file__).with_name("test_source_view.js")), str(path)], check=True)
            subprocess.run(["node", "--check"], input=report.split("<script>", 1)[1].split("</script>")[0],
                           text=True, check=True)

    def test_paths(self):
        tree = sc.SourceTree(self.root, context=1, build_root=r"C:\agent\src")
        snippet = tree.snippet(r"C:\agent\src\work.cpp:2:7")
        self.assertEqual(snippet["start"], 1)
        self.assertEqual(len(snippet["lines"]), 3)
        self.assertEqual(tree.snippet("work.cpp:3 (discriminator 2)")["line"], 3)
        for loc in ["work.cpp:0", "work.cpp:99", "??:0", "../work.cpp:1", "work.cpp:-2",
                    str(self.binary)+":1", "missing.cpp:1", r"C:\agent\src2\work.cpp:1"]:
            self.assertIsNone(tree.snippet(loc))
        nested = self.root / "public"
        nested.mkdir()
        (nested / "secrets.txt").write_text("private")
        limited = sc.SourceTree(nested)
        self.assertIsNone(limited.snippet("secrets.txt:1"))
        self.assertIsNone(limited.snippet("../work.cpp:1"))
        if sys.platform != "win32":
            (nested / "link.cpp").symlink_to(self.cpp)
            self.assertIsNone(limited.snippet("link.cpp:1"))

    @patch("source_correlation.resolve_symbols.lookup")
    @patch("source_correlation.subprocess.run")
    def test_ambiguous_names(self, run, lookup):
        run.return_value = subprocess.CompletedProcess([], 0,
            "10 T engine::price(int)\n20 t engine::price(int)\n30 W engine::price(double)\n")
        lookup.return_value = [("engine::price(double)", "work.cpp:3")]
        doc = trace()
        self.assertEqual(sc.correlate(doc, self.root, self.binary, tool="addr2line", nm="nm"), (1, 2))
        self.assertEqual(list(lookup.call_args[0][2]), [0x30])
        chain = sc.get_call_chain_source(doc, 2)
        self.assertEqual([e["code"] and e["code"]["line"] for e in chain], [None, None, 3])
        self.assertEqual(sc.get_hot_functions_with_source(doc, 1)[0]["entry"]["total_ns"], 90)
        other = trace()
        other["threads"][0]["entries"][0]["p99_ns"] = 60
        self.assertEqual(sorted(r["delta_ns"] for r in sc.compare_source_performance(doc, other)), [0, 15])

    @patch("source_correlation.resolve_symbols.lookup")
    def test_pc_samples(self, lookup):
        csv = self.root / "samples.csv"
        csv.write_text("CPU,Stack,Count\n1,0x100;0x200,5\n2,0x300,2\n1,0x400,1\n")
        lookup.return_value = [("f", "work.cpp:2"), ("f", "work.cpp:2"), ("??", "??:0")]
        result = sc.sample_lines(csv, sc.SourceTree(self.root), self.binary, "addr2line", None, None)
        self.assertEqual(result, dict(samples=8, mapped=7, files={"work.cpp": {"2": 7}}))
        self.assertEqual(list(lookup.call_args[0][2]), [0x200, 0x300, 0x400])
        self.assertEqual(sc.get_source_heatmap(trace())["samples"], 0)

    @unittest.skipUnless(sys.platform in ("linux", "darwin") and shutil.which("c++")
                         and shutil.which("nm"), "Requires native debug tools")
    def test_cli_overloads(self):
        subprocess.run(["c++", "-g", "-O0", str(self.cpp), "-o", str(self.binary)], check=True)
        doc = trace()
        profile = self.root / "input.json"
        original = json.dumps(doc)
        profile.write_text(original)
        out = self.root / "output.json"
        subprocess.run([sys.executable, str(TOOLS / "resolve_symbols.py"), str(profile),
                        "-e", str(self.binary), "--source-root", str(self.root),
                        "--context", "0", "-o", str(out)], check=True)
        data = json.loads(out.read_text())
        self.assertEqual(profile.read_text(), original)
        self.assertEqual([e["name"] for _, e in sc.functions(data)], [e["name"] for _, e in sc.functions(doc)])
        for (_, entry), n in zip(sc.functions(data), [2, 3]):
            self.assertEqual(sc.get_function_source(data, entry)["lines"], [self.cpp.read_text().splitlines()[n-1]])
        self.assertEqual(data["events"], doc["events"])
        classic = dict(mode="instrument", entries=[dict(name="engine::price(int)", calls=1)])
        profile.write_text(json.dumps(classic))
        page = self.root / "classic.html"
        subprocess.run([sys.executable, str(TOOLS / "plot_profile.py"), str(profile),
                        "-e", str(self.binary), "--source-root", str(self.root), "-o", str(page)], check=True)
        self.assertIn("work.cpp:2", page.read_text())
        self.assertIn("function sourceView", page.read_text())


if __name__ == "__main__":
    unittest.main()
