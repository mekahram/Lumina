#!/usr/bin/env python3
"""Resolve raw function addresses in a Lumina Mode B JSON profile.

Use the exact executable or module that produced the profile, with debug info.
Examples:
  python3 tools/resolve_symbols.py profile.json -e ./app -o resolved.json
  python3 tools/resolve_symbols.py profile.json -e task.elf --tool llvm-addr2line
  python3 tools/resolve_symbols.py profile.json -e module.elf --load-base 0x80000000
"""
import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path


def address_parser(parser):
    """Return (is_module_offset, value) only for a complete address label."""
    if parser != "regex":
        try:
            from lark import Lark, UnexpectedInput
        except ImportError:
            if parser == "lark":
                raise ValueError("Lark is unavailable. Install it with 'python3 -m pip install lark'.")
        else:
            grammar = Lark(r"""
                start: "??"? PLUS? ADDRESS
                PLUS: "+"
                ADDRESS: /0[xX][0-9a-fA-F]+/
                %ignore /[ \t]+/
            """, parser="lalr")

            def parse(name):
                try:
                    tokens = grammar.parse(name).children
                except UnexpectedInput:
                    return None
                return len(tokens) == 2, int(tokens[-1], 16)

            return parse

    pattern = re.compile(r"(?:\?\?[ \t]*)?(\+)?[ \t]*(0[xX][0-9a-fA-F]+)")

    def parse(name):
        match = pattern.fullmatch(name)
        if match:
            return bool(match[1]), int(match[2], 16)
        return None

    return parse


def elf_base(binary):
    """Find the linked image address of file offset zero (ELF32/64, either endian)."""
    with binary.open("rb") as stream:
        header = stream.read(64)
        if header[:4] != b"\x7fELF":
            raise ValueError("For offsets in a non-ELF binary, specify --image-base or use atos on macOS.")
        if len(header) < 52 or header[4] not in (1, 2) or header[5] not in (1, 2):
            raise ValueError("Invalid ELF header")
        order = "<" if header[5] == 1 else ">"
        if header[4] == 2:
            offset, size, count = struct.unpack_from(order + "Q14xHH", header, 32)
            segment = struct.Struct(order + "I4xQQ")
        else:
            offset, size, count = struct.unpack_from(order + "I10xHH", header, 28)
            segment = struct.Struct(order + "III")
        if not count:
            return 0  # Relocatable object, no load segments.
        if size < segment.size:
            raise ValueError("Invalid ELF program header size")
        for i in range(count):
            stream.seek(offset + i * size)
            kind, file_offset, vaddr = segment.unpack(stream.read(segment.size))
            if kind == 1:  # PT_LOAD entries are ordered by virtual address.
                return vaddr - file_offset
    raise ValueError("No ELF load segment found. Specify --image-base.")


def lookup(binary, tool, addresses, offsets=False):
    """One process per batch. Do not shift names between entries on malformed output."""
    apple = Path(tool).name == "atos"
    if apple:
        command = [tool, "-o", str(binary), "-fullPath"]
        if offsets:
            command.append("-offset")
    else:
        command = [tool, "-f", "-C", "-e", str(binary)]
    result = subprocess.run(command, input="".join(f"{a:#x}\n" for a in addresses),
                            capture_output=True, encoding="utf-8", errors="replace")
    if result.returncode:
        raise ValueError(f"{tool} failed ({result.returncode}) {result.stderr.strip()}")
    lines = result.stdout.splitlines()
    if len(lines) != len(addresses) * (1 if apple else 2):
        raise ValueError(f"Unexpected output from {tool}. Check the binary and tool options.")
    if apple:
        for line in lines:
            match = re.fullmatch(r"(.+?) \(in .*?\)(?: \((.*)\)| \+ \d+)?", line)
            yield match.groups() if match else (None, None)
    else:
        yield from zip(lines[::2], lines[1::2])


def symbolizer(binary, tool=None):
    if tool:
        return tool
    with binary.open("rb") as stream:
        elf = stream.read(4) == b"\x7fELF"
    if not elf and sys.platform == "darwin" and shutil.which("atos"):
        return "atos"
    tool = shutil.which("llvm-addr2line") or shutil.which("addr2line")
    if not tool:
        raise ValueError("Install llvm-addr2line or addr2line, or provide --tool PATH")
    return tool


def resolve(data, binary, tool=None, load_base=None, image_base=None, parser="auto"):
    if isinstance(data, dict) and data.get("mode") == "trace":
        entries = [e for t in data["threads"] for e in t["entries"] if e["kind"] in ("function", "sample")]
    elif isinstance(data, dict) and data.get("mode") == "instrument" and isinstance(data.get("entries"), list):
        entries = data["entries"]
    else:
        raise ValueError("Expected a Mode B JSON profile with mode 'instrument' and an entries array")
    parse = address_parser(parser)
    groups = {}
    for entry in entries:
        if not isinstance(entry, dict) or not isinstance(entry.get("name"), str):
            raise ValueError("Each entry must have a string name")
        raw = entry["name"].strip()
        if not raw.startswith(("??", "+", "0x", "0X")):
            continue
        address = parse(raw)
        if address is None:
            continue
        relative, value = address
        if not relative and load_base is not None:
            relative, value = True, value - load_base
        groups.setdefault((relative, value), []).append(entry)
    if not groups:
        return 0, 0

    tool = symbolizer(binary, tool)
    batches = {}
    for (relative, value), entries in groups.items():
        if value < 0:
            continue  # Absolute address below the supplied runtime base.
        offsets = relative and image_base is None and Path(tool).name == "atos"
        if relative and not offsets:
            if image_base is None:
                image_base = elf_base(binary)
            value += image_base
        batches.setdefault(offsets, {}).setdefault(value, []).extend(entries)

    resolved = 0
    for offsets, batch in batches.items():
        for entries, (name, source) in zip(batch.values(), lookup(binary, tool, batch, offsets)):
            if not name or name in ("??", "?"):
                continue
            for entry in entries:
                entry.setdefault("raw_name", entry["name"])
                entry["name"] = name
                if source and not source.startswith("??"):
                    entry.setdefault("source", source)
                resolved += 1
    return resolved, sum(map(len, groups.values()))


def address(text):
    value = int(text, 0)
    if value < 0:
        raise argparse.ArgumentTypeError("Expected a nonnegative address")
    return value


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("profile", type=Path, help="Mode B JSON or .lat session")
    ap.add_argument("-e", "--binary", required=True, type=Path, help="matching binary with debug information")
    ap.add_argument("-o", "--output", type=Path, help="default: <profile>.resolved.json")
    ap.add_argument("--tool", help="llvm-addr2line, addr2line, atos or a cross-toolchain executable path")
    ap.add_argument("--load-base", type=address, help="runtime module base for absolute addresses only")
    ap.add_argument("--image-base", type=address, help="override the link-time base for module offsets")
    ap.add_argument("--parser", choices=("auto", "lark", "regex"), default="auto",
                    help="use Lark if installed, otherwise the built-in parser")
    import source_correlation
    source_correlation.add_options(ap)
    args = ap.parse_args()
    output = args.output or args.profile.with_suffix(".resolved.json")
    try:
        if not args.binary.is_file():
            raise ValueError(f"Binary not found: {args.binary}")
        if output.exists() and (output.samefile(args.profile) or output.samefile(args.binary)):
            raise ValueError("Choose an output separate from the input profile and binary")
        import trace_report
        data = trace_report.read(args.profile)
        done, total = resolve(data, args.binary.resolve(), args.tool, args.load_base, args.image_base, args.parser)
        if args.source_root:
            source_correlation.enrich(data, args, resolve_raw=False)
        elif args.baseline or args.pc_samples or args.github or args.build_root or args.nm:
            ap.error("Source options require --source-root")
        output.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    except (ValueError, OSError, OverflowError, struct.error) as error:
        ap.error(str(error))
    print(f"Resolved {done}/{total} address entries. Wrote {output}")
    if done < total:
        print("Unresolved addresses kept unchanged. Check the binary, debug info and load base.", file=sys.stderr)


if __name__ == "__main__":
    main()
