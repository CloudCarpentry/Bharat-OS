#!/usr/bin/env python3
"""Render/check the documentation view of the implementation maturity registry."""
import argparse
from collections import Counter
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
START = "<!-- START MATURITY TABLE -->"
END = "<!-- END MATURITY TABLE -->"
REGISTRY = Path("interface/contracts/implementation_maturity.json")
DOC = Path("docs/architecture/implementation-maturity.md")


def cell(value):
    return str(value).replace("\\", "\\\\").replace("|", "\\|").replace("\r", " ").replace("\n", " ")


def render(entries, full=False):
    if full:
        lines = ["| Registered area | Maturity | Source paths | Evidence |",
                 "|---|---|---|---|"]
        for item in sorted(entries, key=lambda x: x["id"]):
            sources = ", ".join("`" + p + "`" for p in item["sources"])
            lines.append("| " + " | ".join(cell(v) for v in
                         (item["id"], item["maturity"], sources, item["evidence"])) + " |")
    else:
        counts = Counter(item["maturity"] for item in entries)
        lines = ["| Registered maturity | Areas |", "|---|---:|"]
        lines.extend(f"| {cell(k)} | {v} |" for k, v in sorted(counts.items()))
        lines.append(f"| **Total** | **{len(entries)}** |")
    return "\n".join(lines)


def replace_table(text, table):
    if text.count(START) != 1 or text.count(END) != 1:
        raise ValueError("expected exactly one pair of maturity markers")
    start, rest = text.split(START, 1)
    if END not in rest:
        raise ValueError("maturity markers out of order")
    _, end = rest.split(END, 1)
    return start + START + "\n\n" + table + "\n\n" + END + end


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--write", action="store_true")
    args = parser.parse_args()
    entries = json.loads((ROOT / REGISTRY).read_text(encoding="utf-8"))["implementations"]
    stale = []
    for rel, full in ((Path("README.md"), False), (DOC, True)):
        path = ROOT / rel
        raw = path.read_bytes().decode("utf-8")
        crlf = "\r\n" in raw
        old = raw.replace("\r\n", "\n")
        new = replace_table(old, render(entries, full))
        if new != old:
            stale.append(str(rel))
            if args.write:
                path.write_bytes((new.replace("\n", "\r\n") if crlf else new).encode("utf-8"))
    if stale and args.check:
        print("Stale maturity table(s): " + ", ".join(stale))
        return 1
    print("Maturity documentation " + ("updated" if args.write else "is current"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
