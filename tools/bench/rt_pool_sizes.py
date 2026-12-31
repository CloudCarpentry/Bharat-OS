#!/usr/bin/env python3
"""Suggest BHARAT_KMEM_RT_OBJECTS from the log of a kernel built with BHARAT_KMEM_RT_REPORT=ON.

    python3 tools/bench/rt_pool_sizes.py boot.log [--margin 50]

The numbers are the most that the logged run used at once, plus a margin. They are no proof that
no other run needs more, so the log must come from the real workload under its highest load.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SIZES = [32 << i for i in range(8)]
PAGE = 4096
MOST = 256
LINE = re.compile(r"KMEM_RT: cpu (\d+) used ((?:\d+/\d+(?:\+\d+)? ){8})refused (\d+)")
PROGRAM = re.compile(r"KMEM_RT: cpu (\d+) program (\d+) used ((?:\d+/\d+(?:\+\d+)? ?){8})")


def read_sizes(pairs: str) -> list[tuple[int, int, int]]:
    return [tuple(int(n or 0) for n in re.fullmatch(r"(\d+)/(\d+)(?:\+(\d+))?", p).groups()) for p in pairs.split()]


def read_programs(text: str) -> dict[tuple[int, int], list[tuple[int, int, int]]]:
    """The last line of each admitted program on each CPU."""
    return {(int(cpu), int(program)): read_sizes(pairs) for cpu, program, pairs in PROGRAM.findall(text)}


def read_log(text: str) -> dict[int, dict]:
    """The last line of each CPU: the counts only ever grow."""
    cpus = {}
    for cpu, pairs, refused in LINE.findall(text):
        cpus[int(cpu)] = {"sizes": read_sizes(pairs), "refused": int(refused)}
    return cpus


def suggest(sizes: list[tuple[int, int, int]], margin: int) -> list[int]:
    """Whole pages: 1, 2, 4 ... of them. A pool that was empty has hidden the real need: double it."""
    result = []
    for size, (used, objects, empty) in zip(SIZES, sizes):
        wanted = max(1, 2 * objects) if empty else -(-used * (100 + margin) // 100)
        count = 0
        if wanted:
            count = PAGE // size
            while count < min(wanted, MOST):
                count *= 2
        result.append(count)
    return result


def kib(counts: list[int]) -> int:
    return sum(n * size for n, size in zip(counts, SIZES)) // 1024


def print_sizes(name: str, sizes: list[tuple[int, int, int]]) -> None:
    cells = [f"{used}/{objects}" + (f" ({empty})" if empty else "") for used, objects, empty in sizes]
    print(f"{name:<4}" + "".join(f"{cell:>12}" for cell in cells) + f"{kib([s[1] for s in sizes]):>5}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log", type=Path)
    parser.add_argument("--margin", type=int, default=50, help="percent on top of the most that was used")
    args = parser.parse_args()
    if args.margin < 0:
        parser.error("the margin cannot be negative")
    text = args.log.read_text(encoding="utf-8", errors="replace")
    cpus = read_log(text)
    if not cpus:
        print("No KMEM_RT lines. Build with BHARAT_KMEM_RT_REPORT: ON.", file=sys.stderr)
        return 1
    if sorted(cpus) != list(range(len(cpus))):
        print(f"The log has no line for some CPU, only for {sorted(cpus)}.", file=sys.stderr)
        return 1

    print("Most used at once / reserved, and how often there was none left")
    print("CPU " + "".join(f"{size:>12}" for size in SIZES) + "  KiB")
    groups = []
    for cpu in sorted(cpus):
        sizes = cpus[cpu]["sizes"]
        print_sizes(f"{cpu}", sizes)
        groups.append(suggest(sizes, args.margin))
    programs = read_programs(text)
    if programs:
        print("\nPrograms with a part of their own, and what was reserved for them (BH_PROCESS_OP_RESERVE_OBJECTS)")
        for (cpu, program), sizes in sorted(programs.items()):
            print(f"Program {program} on CPU {cpu}")
            print_sizes("", sizes)
        print("The suggestion does not count these parts: each CPU needs at least the sum of the programs that "
              "run at the same time.")
    print("\nSuggested KiB for each CPU: " + ", ".join(str(kib(group)) for group in groups))
    while len(groups) > 1 and groups[-1] == groups[-2]:
        groups.pop()  # the last group is also for all further CPUs
    print('    BHARAT_KMEM_RT_OBJECTS: "' + "/".join(",".join(map(str, g)) for g in groups) + '"')
    print("A size with 0 serves nobody: SLAB takes over, and with RT_POOL_STRICT every such request fails.")
    if any(empty for cpu in cpus.values() for _, _, empty in cpu["sizes"]):
        print("A pool was empty, so its real need is unknown. Use the suggestion, and measure again.")
    refused = sum(cpu["refused"] for cpu in cpus.values())
    if refused:
        print(f"{refused} requests failed (strict mode): a pool was empty, or more than {PAGE} bytes were wanted.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
