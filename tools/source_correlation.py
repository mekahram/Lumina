"""Offline Mode B source lookup. Only explicit source roots grant access to snippets."""
from collections import Counter, defaultdict
import csv
from pathlib import Path
import re
import shutil
import subprocess
import sys
from urllib.parse import quote

import resolve_symbols

EXTENSIONS = {".c", ".cc", ".cxx", ".cpp", ".h", ".hh", ".hxx", ".hpp", ".ipp", ".inl", ".tpp", ".cu"}
LOCATION = re.compile(r"(.+?):(\d+)(?::\d+)?(?: \(discriminator \d+\))?$")


def functions(doc):
    """Yield (thread name, entry) without treating scope or mutex labels as symbols."""
    if doc.get("mode") == "instrument":
        for entry in doc["entries"]:
            yield "", entry
    elif doc.get("mode") == "trace":
        for thread in doc["threads"]:
            for entry in thread["entries"]:
                if entry["kind"] == "function":
                    yield thread["name"] or f'Thread {thread["id"]}', entry
    else:
        raise ValueError("Source correlation requires Mode B JSON or a trace session")


def named_locations(binary, names, tool=None, nm=None):
    """Match complete demangled signatures, including overloads, to unique text addresses."""
    nm = nm or shutil.which("nm") or shutil.which("llvm-nm")
    if not nm:
        raise ValueError("Install nm or llvm-nm, or supply --nm")
    result = subprocess.run([nm, "-n", "-C", str(binary)], capture_output=True,
                            encoding="utf-8", errors="replace")
    if result.returncode:
        raise ValueError(f"Cannot read symbols with {nm}: {result.stderr.strip()}")
    addresses = defaultdict(set)
    for line in result.stdout.splitlines():
        match = re.fullmatch(r"\s*([0-9a-fA-F]+)\s+[TtWw]\s+(.+)", line)
        if match and match[2] in names:
            addresses[match[2]].add(int(match[1], 16))
    unique = {name: next(iter(values)) for name, values in addresses.items() if len(values) == 1}
    if not unique:
        return {}
    # nm returns linked addresses. Applying an ASLR slide or image base again would be wrong.
    tool = resolve_symbols.symbolizer(binary, tool)
    locations = {}
    for name, (_, source) in zip(unique, resolve_symbols.lookup(binary, tool, unique.values())):
        if source and not source.startswith("??"):
            locations[name] = (source, hex(unique[name]))
    return locations


class SourceTree:
    """Restrict debug paths, including symlinks, to an explicitly selected checkout."""
    def __init__(self, root, context=10, build_root=None, github=None):
        self.root = Path(root).resolve()
        if not self.root.is_dir():
            raise ValueError(f"Invalid source root: {root}")
        if not 0 <= context <= 100:
            raise ValueError("Source context must be between 0 and 100 lines")
        self.context = context
        self.prefix = str(build_root).replace("\\", "/").rstrip("/") + "/" if build_root else None
        self.github = github
        self.files = {}
        if github:
            if not re.fullmatch(r"[\w.-]+/[\w.-]+", github) or any(x in (".", "..") for x in github.split("/")):
                raise ValueError("--github expects OWNER/REPO")
            self.commit = self.git("rev-parse", "HEAD").decode().strip()
            if not re.fullmatch("[0-9a-f]{40,64}", self.commit):
                raise ValueError("GitHub links require a Git checkout at the source root")
            self.git_prefix = self.git("rev-parse", "--show-prefix").decode().strip()

    def git(self, *args):
        return subprocess.run(["git", "-C", str(self.root), *args],
                              capture_output=True).stdout

    def read(self, path):
        if path not in self.files:
            if not path.is_file() or path.stat().st_size > 4 * 1024 * 1024:
                return [], None
            raw = path.read_bytes()
            lines = raw.decode("utf-8").splitlines()
            url = None
            if self.github:
                relative = self.git_prefix + path.relative_to(self.root).as_posix()
                # Link only when the committed blob is identical to the displayed file.
                if raw and self.git("cat-file", "blob", f"{self.commit}:{relative}") == raw:
                    url = f"https://github.com/{self.github}/blob/{self.commit}/{quote(relative)}"
            self.files[path] = (lines, url)
        return self.files[path]

    def snippet(self, source):
        match = LOCATION.fullmatch(source or "")
        if not match:
            return None
        name = match[1].replace("\\", "/")
        if self.prefix and name.startswith(self.prefix):
            name = name[len(self.prefix):]
        try:
            line = int(match[2])
            path = (self.root / name).resolve(strict=True)
            local = path.relative_to(self.root)
            if path.suffix.lower() not in EXTENSIONS or any(p.startswith(".") for p in local.parts):
                return None
            lines, url = self.read(path)
        except (OSError, RuntimeError, ValueError):
            return None
        if not 1 <= line <= len(lines):
            return None
        start = max(1, line - self.context)
        return dict(path=local.as_posix(), line=line, start=start,
                    lines=lines[start-1:line+self.context], url=url)


def sample_lines(path, tree, binary, tool, load_base, image_base):
    """Only sampled leaf PCs contribute to a line. Never spread function time over lines."""
    counts = Counter()
    parse = resolve_symbols.address_parser("regex")
    with Path(path).open(encoding="utf-8-sig", newline="") as stream:
        for row in csv.DictReader(stream):
            pc = (row.get("Stack") or "").split(";")[-1].strip()
            n = int(row.get("Count", "1"))
            if not parse(pc) or n <= 0:
                raise ValueError("Expected root-first Stack CSV with a leaf PC and positive Count")
            counts[pc] += n
    if not counts:
        raise ValueError("No sampled addresses in CSV")
    entries = [dict(name=pc) for pc in counts]
    resolve_symbols.resolve(dict(mode="instrument", entries=entries), binary, tool,
                            load_base, image_base, parser="regex")
    hits = defaultdict(Counter)
    for entry, n in zip(entries, counts.values()):
        code = tree.snippet(entry.get("source"))
        if code:
            hits[code["path"]][code["line"]] += n
    return {"samples": sum(counts.values()), "mapped": sum(sum(c.values()) for c in hits.values()),
            "files": {name: {str(line): n for line, n in lines.items()} for name, lines in hits.items()}}


def correlate(doc, root, binary=None, *, context=10, build_root=None, github=None, tool=None,
              nm=None, load_base=None, image_base=None, pc_samples=None, resolve_raw=True):
    """Enrich a profile in place and return coverage. Snippets are shared by thread and location."""
    tree = SourceTree(root, context, build_root, github)
    entries = [entry for _, entry in functions(doc)]
    if binary:
        binary = Path(binary).resolve()
        if not binary.is_file():
            raise ValueError(f"Binary not found: {binary}")
        if resolve_raw:
            resolve_symbols.resolve(doc, binary, tool, load_base, image_base)
    parse = resolve_symbols.address_parser("regex")
    names = {e["name"] for e in entries if not e.get("source") and not parse(e["name"])}
    found = named_locations(binary, names, tool, nm) if names and binary else {}
    snippets = {}
    matched = 0
    for entry in entries:
        entry.pop("source_ref", None)
        if not entry.get("source") and entry["name"] in found:
            entry["source"], entry["link_address"] = found[entry["name"]]
        code = tree.snippet(entry.get("source"))
        if not code:
            continue
        key = f'{code["path"]}:{code["line"]}'
        snippets[key] = code
        entry["source_ref"] = key
        matched += 1
    doc["sources"] = snippets
    doc.pop("line_samples", None)
    if pc_samples:
        if not binary:
            raise ValueError("--pc-samples requires a matching binary")
        doc["line_samples"] = sample_lines(pc_samples, tree, binary, tool, load_base, image_base)
    return matched, len(entries)


def get_function_source(doc, entry):
    return doc.get("sources", {}).get(entry.get("source_ref"))


def get_hot_functions_with_source(doc, limit=10):
    rows = [{"thread": thread, "entry": entry, "code": get_function_source(doc, entry)}
            for thread, entry in functions(doc)]
    return sorted(rows, key=lambda row: row["entry"]["total_ns"], reverse=True)[:limit]


def get_call_chain_source(doc, event_index):
    """Return the actual ancestry of one captured call, including uninstrumented scope labels."""
    import trace_report
    slots, parents, _ = trace_report.index(doc)
    if not 0 <= event_index < len(parents):
        raise ValueError("Unknown trace event")
    chain = []
    while event_index >= 0:
        tid, slot, _, duration, *_ = doc["events"][event_index]
        entry = slots[tid, slot]
        chain.append(dict(name=entry["name"], duration_ns=duration, code=get_function_source(doc, entry)))
        event_index = parents[event_index]
    return chain[::-1]


def get_source_heatmap(doc):
    return doc.get("line_samples", {"samples": 0, "mapped": 0, "files": {}})


def compare_source_performance(before, after):
    """Compare unambiguous function signatures per thread, even when lines have moved."""
    def group(doc):
        rows = defaultdict(list)
        for thread, e in functions(doc):
            rows[thread, e["name"]].append(e)
        return rows

    left, right = group(before), group(after)
    for key in sorted(left.keys() & right.keys()):
        if len(left[key]) != 1 or len(right[key]) != 1:
            continue
        a, b = left[key][0], right[key][0]
        old = a["p99_ns"] if "p99_ns" in a else a["percentiles_ns"]["99"]
        new = b["p99_ns"] if "p99_ns" in b else b["percentiles_ns"]["99"]
        yield dict(thread=key[0], name=key[1], before=a.get("source_ref"), after=b.get("source_ref"),
                   baseline_p99_ns=old, candidate_p99_ns=new, delta_ns=new-old)


def add_baseline(before, after):
    if before.get("mode") != after.get("mode"):
        raise ValueError("Compare two captures of the same mode")
    by_function = {(r["thread"], r["name"]): r for r in compare_source_performance(before, after)}
    for thread, entry in functions(after):
        entry.pop("baseline_p99_ns", None)
        row = by_function.get((thread, entry["name"]))
        if row:
            entry["baseline_p99_ns"] = row["baseline_p99_ns"]


def add_options(parser):
    parser.add_argument("--source-root", type=Path, help="embed excerpts from C/C++ files below this directory")
    parser.add_argument("--build-root", help="replace this debug path prefix with --source-root")
    parser.add_argument("--context", type=int, default=10, help="source lines on each side (0–100)")
    parser.add_argument("--nm", help="nm or llvm-nm for named functions")
    parser.add_argument("--github", help="OWNER/REPO for links to files matching the checkout's HEAD")
    parser.add_argument("--baseline", type=Path, help="compare p99 with an earlier JSON or .lat capture")
    parser.add_argument("--pc-samples", type=Path, help="Stack,Count CSV with sampled leaf addresses")


def enrich(doc, args, resolve_raw=True):
    matched, total = correlate(doc, args.source_root, args.binary, context=args.context,
                               build_root=args.build_root, github=args.github, tool=args.tool,
                               nm=args.nm, load_base=args.load_base, image_base=args.image_base,
                               pc_samples=args.pc_samples, resolve_raw=resolve_raw)
    if args.baseline:
        import trace_report
        add_baseline(trace_report.read(args.baseline), doc)
    print(f"Source matches: {matched}/{total} function entries.")
    if not matched:
        print("Check debug symbols, the exact binary and --build-root. No source was embedded.",
              file=sys.stderr)
