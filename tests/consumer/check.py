"""Verify the consumer actually called the installed profiling hooks."""
import json
import sys
from pathlib import Path


def read(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    assert data["mode"] == "instrument"
    return {entry["name"]: entry["calls"] for entry in data["entries"]}


full, filtered = read(sys.argv[1]), read(sys.argv[2])
for calls in (full, filtered):
    assert calls.get("work(int)") == 100, calls
    assert any(name.startswith("process_values(std::") for name in calls), calls

assert any(name.startswith("std::") for name in full), full
assert not any(name.startswith("std::") for name in filtered), filtered
assert "vendor_call(int)" in full
assert "fmt::format(int)" in full and "fmt::format(int)" not in filtered
assert "engine_extra::call(int)" in filtered
included = read(sys.argv[4])
assert len(included) == 2 and included["engine::run(int)"] == 100, included
assert any("trading::price<int>" in key and count == 100 for key, count in included.items()), included
paths = Path(sys.argv[4]).with_suffix(".folded").read_text(encoding="utf-8").splitlines()
assert any("engine::run(int);" in line and "trading::price<int>" in line for line in paths), paths
assert all("detail::" not in line and "engine_extra::" not in line and "fmt::" not in line
           for line in paths), paths
stacks = Path(sys.argv[2]).with_suffix(".folded").read_text(encoding="utf-8")
assert "process_values(std::" in stacks
assert all(not frame.startswith("std::")
           for line in stacks.splitlines() for frame in line.rsplit(" ", 1)[0].split(";"))
if sys.argv[3] == "g++":
    assert "vendor_call(int)" not in filtered, filtered
