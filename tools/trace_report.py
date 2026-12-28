"""Read LAT1 or JSON sessions and build offline reports and trace exports."""
import collections
import html
import json
from pathlib import Path
import struct

import flamegraph

EVENT = struct.Struct("<IIQQIiiQ")


def read(path):
    with open(path, "rb") as stream:
        if stream.read(4) != b"LAT1":
            stream.seek(0)
            return json.load(stream)
        size = stream.read(8)
        if len(size) != 8:
            raise ValueError("Missing LAT1 metadata length")
        length, = struct.unpack("<Q", size)
        if length > Path(path).stat().st_size - 12:
            raise ValueError("Incomplete LAT1 metadata")
        doc = json.loads(stream.read(length))
        payload = stream.read()
        if len(payload) % EVENT.size:
            raise ValueError("Incomplete LAT1 event")
        doc["events"] = list(EVENT.iter_unpack(payload))
        return doc


def index(doc, *, corrected=False):
    """Return entries, nearest visible parents and exclusive time, in entry order."""
    if doc.get("mode") != "trace" or doc.get("version") != 1:
        raise ValueError("Expected a version 1 trace")
    slots = {(t["id"], e["id"]): e for t in doc["threads"] for e in t["entries"]}
    stacks = collections.defaultdict(list)
    durations = doc.get("corrected_durations_ns")
    if durations is not None and len(durations) != len(doc["events"]):
        raise ValueError("Mismatched corrected duration count")
    parents, own = [], []
    for i, (tid, slot, start, duration, depth, cpu, end_cpu, value) in enumerate(doc["events"]):
        if (tid, slot) not in slots or min(start, duration, depth) < 0:
            raise ValueError("Invalid trace event")
        if durations is not None:
            if not 0 <= durations[i] <= duration:
                raise ValueError("Invalid corrected duration")
            if corrected:
                duration = durations[i]
        stack = stacks[tid]
        while stack and stack[-1][0] >= depth:
            stack.pop()
        parent = stack[-1][1] if stack else -1
        parents.append(parent)
        own.append(duration)
        if parent >= 0:
            own[parent] = max(0, own[parent] - duration)
        stack.append((depth, i))
    return slots, parents, own


def thread_name(t):
    return t["name"] or f'Thread {t["id"]}'


def folded(doc, thread=None, reverse=False):
    slots, parents, own = index(doc, corrected=True)
    rows = collections.Counter()
    names = {t["id"]: thread_name(t) for t in doc["threads"]}
    for i, (tid, *_) in enumerate(doc["events"]):
        if thread is not None and thread not in (str(tid), names[tid]):
            continue
        weight = own[i]
        if weight:
            path = []
            while i >= 0:
                entry = slots[tuple(doc["events"][i][:2])]
                path.append(entry["name"])
                i = parents[i]
            if not reverse:
                path.reverse()
            frames = [names[tid], *path]
            rows[";".join(s.replace(";", ":").replace("\n", " ").replace("\r", " ") for s in frames)] += weight
    if not rows:
        raise ValueError("No timed events match this thread")
    return "".join(f"{path} {weight}\n" for path, weight in rows.items())


def perfetto(doc):
    slots, _, _ = index(doc)
    events = [dict(ph="M", name="thread_name", pid=1, tid=t["id"],
                   args=dict(name=thread_name(t))) for t in doc["threads"]]
    for tid, slot, start, duration, depth, cpu, end_cpu, value in doc["events"]:
        e = slots[tid, slot]
        events.append(dict(ph="X", name=e["name"], cat=e["kind"], ts=start/1000,
                           dur=duration/1000, pid=1, tid=tid,
                           args=dict(cpu=cpu, end_cpu=end_cpu, depth=depth,
                                     value=value, budget_ns=e["budget_ns"])))
    return {"traceEvents": events, "displayTimeUnit": "ns"}


def differential(paths):
    if len(paths) != 2:
        raise ValueError("Supply two folded stack files")
    root = {"name": "All stacks", "before": 0, "after": 0, "children": {}}
    for key, path in zip(("before", "after"), paths):
        for frames, weight in flamegraph.parse_folded(path):
            node = root
            node[key] += weight
            for name in frames:
                node = node["children"].setdefault(name, dict(name=name, before=0, after=0, children={}))
                node[key] += weight
        if not root[key]:
            raise ValueError(f"No timed stacks in {path}")

    def convert(node):
        node["children"] = [convert(c) for c in node["children"].values()]
        return node

    return {"diff": convert(root), "files": [Path(p).name for p in paths]}


def render(doc, title="", live=False):
    if "diff" in doc:
        title = title or "Differential flame graph"
    else:
        title = title or "Session explorer"
        _, parents, own = index(doc)
        doc = dict(doc, parents=parents, own=own)
        if "corrected_durations_ns" in doc:
            doc["corrected_own"] = index(doc, corrected=True)[2]
    template = Path(__file__).with_name("trace.html").read_text(encoding="utf-8")
    if doc.get("sources"):
        template = template.replace("// SOURCE_VIEW", Path(__file__).with_name("source_view.js").read_text(encoding="utf-8"))
    payload = json.dumps(doc, ensure_ascii=True, separators=(",", ":"), allow_nan=False)
    return (template.replace("LAT_LIVE", "true" if live else "false")
            .replace("LAT_REVISION", str(live))
            .replace("LAT_TITLE", html.escape(title).replace("LAT_DATA", "LAT&#95;DATA"))
            .replace("LAT_DATA", payload.replace("<", r"\u003c")))


def export(doc, output, kind, title="", thread=None, reverse=False):
    if kind == "folded":
        data = folded(doc, thread, reverse)
    elif kind in ("perfetto", "json"):
        index(doc)
        data = json.dumps(perfetto(doc) if kind == "perfetto" else doc, allow_nan=False)
    else:
        if Path(output).suffix.lower() not in (".htm", ".html"):
            raise ValueError("Use an HTML output for this interactive view")
        data = render(doc, title)
    Path(output).write_text(data, encoding="utf-8")
