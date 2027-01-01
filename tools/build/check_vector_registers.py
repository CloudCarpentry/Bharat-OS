#!/usr/bin/env python3
"""Fail if the linked kernel uses floating point or vector registers.

A system call or an interrupt does not save these registers, so one such instruction in the
kernel would silently change a program's data. Only the thread switch may touch them.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys

# The functions that save and restore the registers of a thread.
ALLOWED = {
    "x86_64": {"arch_context_switch"},
    "arm64": {"arm64_fp_state_save", "arm64_fp_state_restore"},
    "arm32": {"arm32_fp_state_enable", "arm32_fp_state_save", "arm32_fp_state_restore"},
    "riscv64": {
        "riscv_fp_state_save",
        "riscv_fp_state_restore",
        "riscv_rvv_context_save",
        "riscv_rvv_context_restore",
    },
    "riscv32": set(),
}
# 16-bit and 32-bit code from the start of a CPU. llvm-objdump reads it as 64-bit code, so the
# bytes of an address in it can look like any instruction.
NOT_64_BIT = {
    "x86_64": {"_start", ".fill_pdt", "_secondary_trampoline"},
    "arm64": set(),
    "arm32": set(),
    "riscv64": set(),
    "riscv32": set(),
}
REGISTERS = {
    "x86_64": re.compile(r"%(?:[xyz]?mm\d+|st\b|k[0-7]\b)"),
    "arm64": re.compile(r"(?<![\w.#])(?:[bhsdqvz](?:3[01]|[12]?\d))(?!\w)"),
    "arm32": re.compile(r"(?<![\w.#])(?:[sd](?:3[01]|[12]?\d)|q(?:1[0-5]|\d)|fpscr)(?!\w)"),
    "riscv64": re.compile(
        r"(?:^|\s)(?:v[a-z][a-z0-9]*|(?:f(?:add|sub|mul|div|ld|sd|mv|madd|msub|n[m]?add|n[m]?sub)[a-z0-9.]*))"
    ),
    "riscv32": re.compile(
        r"(?:^|\s)(?:v[a-z][a-z0-9]*|(?:f(?:add|sub|mul|div|ld|sd|mv|madd|msub|n[m]?add|n[m]?sub)[a-z0-9.]*))"
    ),
}
FUNCTION = re.compile(r"^[0-9a-f]+ <(.+)>:$")
# Constants between the functions. Their bytes can look like register names, for example "b9".
DATA = re.compile(r"^\s*[0-9a-f]+:\s+(?:[0-9a-f]{2}\s+)*\.(?:byte|short|word|xword)\s")
INSTRUCTION = re.compile(r"^\s*[0-9a-f]+:\s+(\S+)(?:\s+(.*))?$")


def find_uses(listing: str, arch: str) -> tuple[int, dict[str, str]]:
    """Return the number of instructions, and the first offending one of each function."""
    registers, allowed = REGISTERS[arch], ALLOWED[arch] | NOT_64_BIT[arch]
    count, function, uses = 0, "?", {}
    for line in listing.splitlines():
        if match := FUNCTION.match(line):
            function = match.group(1)
        elif DATA.match(line):
            continue
        elif match := INSTRUCTION.match(line):
            count += 1
            instruction = match.group(1)
            operands = re.sub(r"<.*?>|(?://|@).*$", "", match.group(2) or "")
            inspection = f"{instruction} {operands}"
            if function not in allowed and registers.search(inspection):
                uses.setdefault(function, line.strip())
    return count, uses


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--objdump", required=True)
    parser.add_argument("--arch", required=True, choices=sorted(REGISTERS))
    parser.add_argument("kernel")
    args = parser.parse_args()

    listing = subprocess.run(
        [args.objdump, "-d", "--no-show-raw-insn", args.kernel],
        check=True, capture_output=True, text=True, errors="replace",
    ).stdout
    count, uses = find_uses(listing, args.arch)
    if count == 0:
        print(f"FAIL: no instructions found in {args.kernel}", file=sys.stderr)
        return 1
    for function, line in sorted(uses.items()):
        print(f"FAIL: {function} uses a floating point or vector register: {line}", file=sys.stderr)
    if uses:
        print("Link the library of this function with bharat_kernel_registers.", file=sys.stderr)
        return 1
    print(f"PASS: no floating point or vector registers in {count} kernel instructions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
