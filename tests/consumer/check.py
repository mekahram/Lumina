"""Verify the consumer actually called the installed profiling hooks."""
import json
import sys
from pathlib import Path

data = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
assert data["mode"] == "instrument"
assert any("work(int)" in e["name"] and e["calls"] == 100 for e in data["entries"])
