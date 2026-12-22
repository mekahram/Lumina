"""Check address parsing, relocation, reporting and real debug binaries."""
import importlib.util
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import resolve_symbols as symbols  # noqa: E402


class SymbolTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name)
        self.binary = self.directory / "example app"
        self.binary.touch()

    def test_parsers(self):
        parsers = ["regex"]
        if importlib.util.find_spec("lark"):
            parsers.append("lark")
        for parser in parsers:
            parse = symbols.address_parser(parser)
            self.assertEqual(parse("?? +0x1a"), (True, 26))
            self.assertEqual(parse("?? 0xFE"), (False, 254))
            self.assertEqual(parse("0XABC"), (False, 2748))
            for name in ("main", "foo<0x10>", "?? 0x1 extra", "?? +0x", "?? +123"):
                self.assertIsNone(parse(name))

    @patch.object(symbols.subprocess, "run")
    def test_batch(self, run):
        run.return_value = subprocess.CompletedProcess([], 0, "user::work()\nwork.cpp:4\n??\n??:0\n")
        names = ["?? +0x20", "?? 0x8020", "0x8020", "?? 0x7000", "?? +0xFF", "foo<0x42>"]
        profile = {"mode": "instrument", "custom": 1,
                   "entries": [{"name": name, "calls": i} for i, name in enumerate(names)]}
        result = symbols.resolve(profile, self.binary, "cross-addr2line", load_base=0x8000, image_base=0x4000)
        self.assertEqual(result, (3, 5))
        run.assert_called_once()
        self.assertEqual(run.call_args[0][0], ["cross-addr2line", "-f", "-C", "-e", str(self.binary)])
        self.assertEqual(run.call_args[1]["input"], "0x4020\n0x40ff\n")
        self.assertEqual(profile["custom"], 1)
        for i, entry in enumerate(profile["entries"]):
            expected = {"calls": i, "name": names[i]}
            if i < 3:
                expected.update(raw_name=names[i], name="user::work()", source="work.cpp:4")
            self.assertEqual(entry, expected)
        run.return_value = subprocess.CompletedProcess([], 0, "only one line\n")
        with self.assertRaisesRegex(ValueError, "Unexpected output"):
            symbols.resolve(profile, self.binary, "addr2line", image_base=0)

    def test_big_endian_elf32(self):
        image = bytearray(84)
        image[:6] = b"\x7fELF\x01\x02"
        struct.pack_into(">I10xHH", image, 28, 52, 32, 1)
        struct.pack_into(">III", image, 52, 1, 0, 0x80000000)
        self.binary.write_bytes(image)
        self.assertEqual(symbols.elf_base(self.binary), 0x80000000)

    def test_invalid_input(self):
        for data in ([], {"mode": "scope", "entries": []}, {"mode": "instrument", "entries": [{}]}):
            with self.assertRaises(ValueError):
                symbols.resolve(data, self.binary)

    @unittest.skipUnless(sys.platform in ("darwin", "linux") and shutil.which("c++"), "host C++ compiler required")
    def test_debug_binary(self):
        # Get both address forms from the same process, including the ASLR slide.
        source = self.directory / "work.cpp"
        source.write_text(r"""
#include <cstdio>
#include <cstdint>
#include <dlfcn.h>
namespace engine {
__attribute__((noinline)) int price(int x) { return x + 1; }
}
int main() {
    Dl_info info{};
    auto fn = reinterpret_cast<void*>(&engine::price);
    if (!dladdr(fn, &info)) return 1;
    std::printf("%p %p", fn, info.dli_fbase);
}
""", encoding="utf-8")
        if sys.platform == "darwin":
            tools, builds = ["atos"], [[]]
        else:
            tools = ["addr2line", "llvm-addr2line"]
            builds = [["-fPIE", "-pie"], ["-fno-pie", "-no-pie"]]
        tools = [tool for tool in tools if shutil.which(tool)]
        if not tools:
            self.skipTest("no symbolizer installed")
        for flags in builds:
            subprocess.run(["c++", "-std=c++17", "-g", *flags, str(source), "-o", str(self.binary),
                            "-ldl"], check=True)
            fn, base = (int(s, 16) for s in subprocess.check_output([str(self.binary)]).split())
            names = [f"?? +{fn - base:#x}", f"?? {fn:#x}"]
            profile = self.directory / "original.json"
            original = json.dumps({"mode": "instrument", "entries": [{"name": n, "calls": 27} for n in names]})
            profile.write_text(original, encoding="utf-8")
            for tool in tools:
                with self.subTest(tool=tool, flags=flags):
                    output = self.directory / (tool + ".json")
                    subprocess.run([sys.executable, str(TOOLS / "resolve_symbols.py"), str(profile),
                                    "-e", str(self.binary), "--tool", tool, "--load-base", hex(base),
                                    "-o", str(output)], check=True)
                    data = json.loads(output.read_text(encoding="utf-8"))
                    self.assertEqual([e["raw_name"] for e in data["entries"]], names)
                    for entry in data["entries"]:
                        self.assertIn("engine::price(int)", entry["name"])
                        self.assertIn("work.cpp:", entry["source"])
                        self.assertEqual(entry["calls"], 27)
                    self.assertEqual(profile.read_text(encoding="utf-8"), original)


if __name__ == "__main__":
    unittest.main()
