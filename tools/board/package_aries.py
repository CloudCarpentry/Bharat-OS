#!/usr/bin/env python3
"""
ARIES v3.0 / THEJAS32 Packaging & Manifest Generator (BH-VEGA-P0-005).

Produces:
  - kernel.bin (raw binary via llvm-objcopy)
  - memory-layout.json
  - flash-manifest.json (enforces 250 KiB BootROM load limit)
  - build-manifest.json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.manifest import load_board_manifest


def find_objcopy() -> str:
    for cand in ("llvm-objcopy", "llvm-objcopy-18", "llvm-objcopy-19", "llvm-objcopy-20", "riscv32-unknown-elf-objcopy"):
        p = shutil.which(cand)
        if p:
            return p
    raise RuntimeError("llvm-objcopy not found on PATH")


def find_size() -> str:
    for cand in ("llvm-size", "llvm-size-18", "llvm-size-19", "llvm-size-20", "riscv32-unknown-elf-size"):
        p = shutil.which(cand)
        if p:
            return p
    raise RuntimeError("llvm-size not found on PATH")


def parse_sections(elf_path: Path) -> List[Dict[str, object]]:
    size_bin = find_size()
    proc = subprocess.run([size_bin, "-A", str(elf_path)], capture_output=True, text=True, check=True)
    sections: List[Dict[str, object]] = []
    for line in proc.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[0].startswith("."):
            try:
                sections.append({"name": parts[0], "size": int(parts[1]), "addr": f"0x{int(parts[2]):08X}"})
            except ValueError:
                pass
    return sections


def package_aries(elf_path: Path, out_dir: Path, board_name: str = "aries_v3", app_name: str = "APP_001") -> int:
    manifest = load_board_manifest(board_name, repo_root=REPO_ROOT)
    sram = manifest.get_ram_region()
    if not sram:
        raise RuntimeError("No SRAM region in board manifest")

    out_dir.mkdir(parents=True, exist_ok=True)
    bin_path = out_dir / "kernel.bin"

    objcopy = find_objcopy()
    subprocess.run([objcopy, "-O", "binary", str(elf_path), str(bin_path)], check=True)

    bin_bytes = bin_path.read_bytes()
    bin_size = len(bin_bytes)
    load_limit = sram.length  # 250 KiB (256000 bytes)
    if bin_size > load_limit:
        raise RuntimeError(f"kernel.bin ({bin_size} B) exceeds BootROM SRAM load limit ({load_limit} B)")

    sha256 = hashlib.sha256(bin_bytes).hexdigest()
    sections = parse_sections(elf_path)
    total_allocated = sum(s["size"] for s in sections if s["name"] not in (".riscv.attributes", ".comment"))

    memory_layout = {
        "board": manifest.board,
        "soc": manifest.soc,
        "cpu": manifest.cpu,
        "sram_origin": f"0x{sram.origin:08X}",
        "sram_usable_bytes": sram.length,
        "bootrom_reserved": [
            {"name": r.name, "origin": f"0x{r.origin:08X}", "length": r.length}
            for r in manifest.get_reserved_regions()
        ],
        "sections": sections,
        "total_allocated_bytes": total_allocated,
        "headroom_bytes": max(0, sram.length - total_allocated),
    }
    (out_dir / "memory-layout.json").write_text(json.dumps(memory_layout, indent=2), encoding="utf-8")

    flash_manifest = {
        "board": manifest.board,
        "boot_protocol": manifest.boot.protocol or "spi_flash_to_sram",
        "artifact": "kernel.bin",
        "size_bytes": bin_size,
        "boot_load_limit_bytes": load_limit,
        "fits_load_limit": bin_size <= load_limit,
        "sha256": sha256,
        "load_address": f"0x{sram.origin:08X}",
        "flashing_modes": {
            "spi_flash": {
                "jumper": "BOOT_SEL=SHORTED",
                "tool": "vega_flasher (C-DAC VEGA SDK)",
                "bus": "spi0",
                "capacity_bytes": 2 * 1024 * 1024,
            },
            "uart_xmodem": {
                "jumper": "BOOT_SEL=OPEN",
                "tool": "vega_xmodem / sx",
                "uart": "uart0",
                "baud": 115200,
            },
        },
    }
    (out_dir / "flash-manifest.json").write_text(json.dumps(flash_manifest, indent=2), encoding="utf-8")

    build_manifest = {
        "board": manifest.board,
        "soc": manifest.soc,
        "isa": manifest.isa or "rv32im_zicsr",
        "app": app_name,
        "profile": "MICRO_NATIVE_RT",
        "protection_model": manifest.protection.model,
        "artifacts": ["kernel.elf", "kernel.bin", "kernel.map", "memory-layout.json", "flash-manifest.json"],
    }
    (out_dir / "build-manifest.json").write_text(json.dumps(build_manifest, indent=2), encoding="utf-8")
    print(f"[ARIES Package] Generated kernel.bin ({bin_size} B / {load_limit} B limit) + manifests in {out_dir}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Package ARIES v3.0 kernel image and manifests.")
    parser.add_argument("--elf", required=True, help="Path to kernel.elf")
    parser.add_argument("--out-dir", required=True, help="Output directory")
    parser.add_argument("--board", default="aries_v3")
    parser.add_argument("--app", default="APP_001")
    args = parser.parse_args()
    return package_aries(Path(args.elf), Path(args.out_dir), board_name=args.board, app_name=args.app)


if __name__ == "__main__":
    sys.exit(main())
