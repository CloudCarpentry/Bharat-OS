#!/usr/bin/env python3
"""
ELF ISA Validation Tool for Bharat-OS (BH-VEGA-P0-003).

Disassembles all executable sections of an ELF binary and rejects unsupported
instructions for the target ISA profile (e.g. RV32IM without A, C, F, D, or
S-mode/MMU privileged instructions).
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional

FORBIDDEN_BY_PROFILE = {
    "rv32im": {
        "atomic": re.compile(r"^(amo[a-z0-9_.]+|lr\.[wd](\.[a-z]+)?|sc\.[wd](\.[a-z]+)?)$"),
        "compressed": re.compile(r"^c\.[a-z0-9_.]+$"),
        "floating_point": re.compile(
            r"^(flw|fsw|fld|fsd|fmadd\.[sd]|fmsub\.[sd]|fnmsub\.[sd]|fnmadd\.[sd]|"
            r"fadd\.[sd]|fsub\.[sd]|fmul\.[sd]|fdiv\.[sd]|fsqrt\.[sd]|fsgnj[nx]?\.[sd]|"
            r"fmin\.[sd]|fmax\.[sd]|fcvt\.[a-z0-9_.]+|fmv\.[a-z0-9_.]+|"
            r"feq\.[sd]|flt\.[sd]|fle\.[sd]|fclass\.[sd]|frcsr|fscsr|frrm|fsrm|frflags|fsflags)$"
        ),
        "privileged_smode": re.compile(r"^(sfence\.vma|sret|hfence\.[a-z0-9_.]+)$"),
    }
}

OBJDUMP_LINE_RE = re.compile(r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F ]+?)\s{2,}([a-zA-Z0-9_.]+)(?:\s+(.*))?$")


def find_objdump() -> Optional[str]:
    for cand in ("llvm-objdump", "llvm-objdump-18", "llvm-objdump-19", "llvm-objdump-20", "riscv32-unknown-elf-objdump", "riscv64-unknown-elf-objdump"):
        found = shutil.which(cand)
        if found:
            return found
    return None


def find_readelf() -> Optional[str]:
    for cand in ("llvm-readelf", "llvm-readelf-18", "llvm-readelf-19", "llvm-readelf-20", "riscv32-unknown-elf-readelf", "riscv64-unknown-elf-readelf"):
        found = shutil.which(cand)
        if found:
            return found
    return None


def validate_elf_isa(elf_path: Path, profile: str = "rv32im", priv_mode: str = "M") -> Dict[str, object]:
    if profile not in FORBIDDEN_BY_PROFILE:
        raise ValueError(f"Unsupported ISA profile '{profile}'. Supported: {list(FORBIDDEN_BY_PROFILE.keys())}")
    if not elf_path.is_file():
        raise FileNotFoundError(f"ELF binary not found: {elf_path}")

    objdump = find_objdump()
    if not objdump:
        return {
            "status": "BLOCKED",
            "reason": "llvm-objdump not found on PATH",
            "elf": str(elf_path),
            "profile": profile,
            "violations": [],
        }

    cmd = [objdump, "-d", "--no-show-raw-insn" if False else "-M", "no-aliases", str(elf_path)]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        return {
            "status": "FAIL",
            "reason": f"{objdump} failed: {proc.stderr.strip()}",
            "elf": str(elf_path),
            "profile": profile,
            "violations": [],
        }

    rules = FORBIDDEN_BY_PROFILE[profile]
    violations: List[Dict[str, str]] = []
    insn_count = 0
    current_section = ""

    for line in proc.stdout.splitlines():
        if line.startswith("Disassembly of section "):
            current_section = line[len("Disassembly of section "):].rstrip(":")
            continue
        m = OBJDUMP_LINE_RE.match(line)
        if not m:
            continue
        addr, raw_bytes, mnemonic, operands = m.group(1), m.group(2).strip(), m.group(3).lower(), (m.group(4) or "").strip()
        insn_count += 1

        # Reject 16-bit compressed encodings (2 bytes instead of 4 bytes)
        hex_tokens = raw_bytes.split()
        if len(hex_tokens) == 1 and len(hex_tokens[0]) <= 4:
            violations.append({
                "address": f"0x{addr}",
                "section": current_section,
                "category": "compressed_encoding",
                "mnemonic": mnemonic,
                "operands": operands,
            })
            continue

        for category, pattern in rules.items():
            if category == "privileged_smode" and priv_mode != "M":
                continue
            if pattern.match(mnemonic):
                violations.append({
                    "address": f"0x{addr}",
                    "section": current_section,
                    "category": category,
                    "mnemonic": mnemonic,
                    "operands": operands,
                })
                break

        if priv_mode == "M" and mnemonic.startswith("csrr") and "satp" in operands.lower():
            violations.append({
                "address": f"0x{addr}",
                "section": current_section,
                "category": "privileged_smode_csr",
                "mnemonic": mnemonic,
                "operands": operands,
            })

    riscv_attrs = ""
    readelf = find_readelf()
    if readelf:
        attr_proc = subprocess.run([readelf, "-A", str(elf_path)], capture_output=True, text=True, check=False)
        if attr_proc.returncode == 0:
            riscv_attrs = attr_proc.stdout.strip()

    status = "PASS" if not violations and insn_count > 0 else "FAIL"
    return {
        "status": status,
        "elf": str(elf_path),
        "profile": profile,
        "priv_mode": priv_mode,
        "instructions_checked": insn_count,
        "violation_count": len(violations),
        "violations": violations[:50],
        "riscv_attributes_present": bool(riscv_attrs),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate ELF instructions against target ISA profile.")
    parser.add_argument("--elf", required=True, help="Path to ELF binary")
    parser.add_argument("--profile", default="rv32im", help="ISA profile (default: rv32im)")
    parser.add_argument("--priv-mode", default="M", choices=["M", "S"], help="Expected privilege mode")
    parser.add_argument("--output-json", help="Optional path to write isa-validation.json")
    args = parser.parse_args()

    result = validate_elf_isa(Path(args.elf), profile=args.profile, priv_mode=args.priv_mode)
    if args.output_json:
        out_p = Path(args.output_json)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(json.dumps(result, indent=2), encoding="utf-8")

    print(f"[ISA Validator] {result['status']} ({result.get('instructions_checked', 0)} instructions checked, {result.get('violation_count', 0)} violations)")
    if result["status"] != "PASS":
        for v in result.get("violations", [])[:10]:
            print(f"  - {v['address']} [{v['section']}] {v['category']}: {v['mnemonic']} {v['operands']}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
