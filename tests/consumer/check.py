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
stacks = Path(sys.argv[2]).with_suffix(".folded").read_text(encoding="utf-8")
assert "process_values(std::" in stacks
assert all(not frame.startswith("std::")
           for line in stacks.splitlines() for frame in line.rsplit(" ", 1)[0].split(";"))
if sys.argv[3] == "g++":
    assert "vendor_call(int)" not in filtered, filtered
