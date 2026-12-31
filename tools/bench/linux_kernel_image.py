#!/usr/bin/env python3
"""Validate and normalize bootable Linux kernel images for QEMU direct boot.

Supported inputs:
  x86_64   Linux x86 bzImage ("HdrS" at 0x202)
  arm64    raw Linux ARM64 Image (magic 0x644d5241 at 0x38), optionally
           wrapped in gzip/xz/zstd compression (Ubuntu /boot/vmlinuz-arm64)
  riscv64  raw Linux RISC-V Image or PE/COFF Linux Image (magic "RSC\\x05"
           at 0x38), optionally wrapped in gzip/xz/zstd compression
  arm32    zImage (magic 0x016f2818 at 0x24), optionally compressed
  riscv32  raw/PE RISC-V Image or ELF32 RISC-V, optionally compressed

The module never invents success: unknown formats return an explicit
BLOCKED_IMAGE reason.  It can also be used as a command line helper by
tools/bench/prepare_linux_kernels.sh.
"""

from __future__ import annotations

import argparse
import gzip
import json
import lzma
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

SCHEMA_VERSION = 1

ARM64_IMAGE_MAGIC = 0x644D5241  # 'ARM\x64' at offset 0x38
RISCV_IMAGE_MAGIC = b"RSC\x05"  # at offset 0x38
ARM32_ZIMAGE_MAGIC = 0x016F2818  # at offset 0x24
X86_BZIMAGE_MAGIC = b"HdrS"  # at offset 0x202
ELF_MAGIC = b"\x7fELF"

VERSION_RE = re.compile(rb"Linux version ([^\s\x00\n\r]{1,80})")
MAX_DECOMPRESSED_BYTES = 512 * 1024 * 1024


def _riscv_elf_machine(data: bytes) -> bool:
    if len(data) < 64 or not data.startswith(ELF_MAGIC):
        return False
    elf_class = data[4]
    # e_machine is at offset 18 in little-endian ELF32/ELF64.
    machine = struct.unpack_from("<H", data, 18)[0]
    return machine == 243 and elf_class in (1, 2)


def _arm_elf_machine(data: bytes) -> int | None:
    if len(data) < 64 or not data.startswith(ELF_MAGIC):
        return None
    return struct.unpack_from("<H", data, 18)[0]


def detect_image_kind(data: bytes, arch: str) -> tuple[str | None, str]:
    """Return (kind, detail) when the bytes are a bootable *uncompressed* image."""
    if arch == "x86_64":
        if len(data) > 0x206 and data[0x202:0x206] == X86_BZIMAGE_MAGIC:
            return "x86_64-bzimage", "x86 bzImage header HdrS at 0x202"
        return None, "missing x86 bzImage header HdrS at 0x202"
    if arch == "arm64":
        if len(data) >= 0x3C and struct.unpack_from("<I", data, 0x38)[0] == ARM64_IMAGE_MAGIC:
            return "arm64-image", "raw ARM64 Linux Image magic ARMd at 0x38"
        return None, "missing raw ARM64 Linux Image magic at 0x38"
    if arch == "riscv64":
        if len(data) >= 0x3C and data[0x38:0x3C] == RISCV_IMAGE_MAGIC:
            if data[:2] == b"MZ":
                return "riscv64-image", "PE/COFF RISC-V Linux Image (RSC05 magic at 0x38)"
            return "riscv64-image", "raw RISC-V Linux Image (RSC05 magic at 0x38)"
        if _riscv_elf_machine(data) and data[4] == 2:
            return "riscv64-elf", "ELF64 RISC-V kernel"
        return None, "missing RISC-V Linux Image magic RSC05 at 0x38"
    if arch == "arm32":
        if len(data) >= 0x28 and struct.unpack_from("<I", data, 0x24)[0] == ARM32_ZIMAGE_MAGIC:
            return "arm32-zimage", "ARM zImage magic 0x016f2818 at 0x24"
        if _arm_elf_machine(data) == 40:
            return None, "ELF32 ARM kernel is not accepted by QEMU -kernel on arm32 virt; provide zImage"
        return None, "missing ARM zImage magic 0x016f2818 at 0x24"
    if arch == "riscv32":
        if len(data) >= 0x3C and data[0x38:0x3C] == RISCV_IMAGE_MAGIC:
            return "riscv32-image", "raw/PE RISC-V 32 Linux Image (RSC05 magic at 0x38)"
        if _riscv_elf_machine(data) and data[4] == 1:
            return "riscv32-elf", "ELF32 RISC-V kernel"
        return None, "missing RISC-V 32 Linux Image magic RSC05 at 0x38 or ELF32 RISC-V"
    return None, f"unsupported architecture {arch!r}"


def _decompress_zstd(data: bytes) -> bytes | None:
    tool = shutil.which("zstd") or shutil.which("unzstd")
    if tool:
        try:
            proc = subprocess.run([tool, "-d", "-c"], input=data, capture_output=True, check=False)
            if proc.returncode == 0 and proc.stdout:
                return proc.stdout
        except OSError:
            pass
    try:
        import zstandard  # type: ignore
    except Exception:
        return None
    try:
        dctx = zstandard.ZstdDecompressor()
        return dctx.decompress(data, max_output_size=MAX_DECOMPRESSED_BYTES)
    except Exception:
        return None


def _decompress(data: bytes, kind: str) -> bytes | None:
    try:
        if kind == "gzip":
            out = gzip.decompress(data)
        elif kind == "xz":
            out = lzma.decompress(data)
        elif kind == "zstd":
            out = _decompress_zstd(data)
            if out is None:
                return None
        else:
            return None
    except Exception:
        return None
    if not out or len(out) > MAX_DECOMPRESSED_BYTES:
        return None
    return out


COMPRESSION_MAGICS = (
    (b"\x1f\x8b\x08", "gzip"),
    (b"\xfd7zXZ\x00", "xz"),
    (b"\x28\xb5\x2f\xfd", "zstd"),
)


def normalize_kernel_image(data: bytes, arch: str) -> dict:
    """Return a dict with status OK/BLOCKED_IMAGE, bytes, format, detail, version."""
    kind, detail = detect_image_kind(data, arch)
    if kind is not None:
        return {
            "status": "OK",
            "format": kind,
            "detail": detail,
            "version": extract_kernel_version(data),
            "data": data,
            "changed": False,
        }
    # Only compressed wrappers are handled here. A wrong raw format is rejected.
    candidates: list[tuple[int, str]] = []
    for magic, comp in COMPRESSION_MAGICS:
        if data.startswith(magic):
            candidates.append((0, comp))
        # EFI zboot and similar wrappers place the compressed payload later.
        pos = data.find(magic, 1)
        attempts = 0
        while pos >= 0 and attempts < 12:
            candidates.append((pos, comp))
            attempts += 1
            pos = data.find(magic, pos + 1)
    seen: set[tuple[int, str]] = set()
    for offset, comp in candidates:
        if (offset, comp) in seen:
            continue
        seen.add((offset, comp))
        raw = _decompress(data[offset:], comp)
        if raw is None:
            continue
        nested_kind, nested_detail = detect_image_kind(raw, arch)
        if nested_kind is not None:
            return {
                "status": "OK",
                "format": nested_kind,
                "detail": f"{nested_detail}; extracted from {comp} stream at offset {offset}",
                "version": extract_kernel_version(raw),
                "data": raw,
                "changed": True,
            }
    if arch in ("arm64", "riscv64", "arm32", "riscv32") and any(
        data.startswith(magic) for magic, _ in COMPRESSION_MAGICS
    ):
        comp = next(c for magic, c in COMPRESSION_MAGICS if data.startswith(magic))
        if comp == "zstd" and not (shutil.which("zstd") or shutil.which("unzstd")):
            return {
                "status": "BLOCKED_IMAGE",
                "format": "unknown",
                "detail": "zstd-compressed kernel image needs the zstd tool or python zstandard module",
                "version": None,
                "data": None,
                "changed": False,
            }
        return {
            "status": "BLOCKED_IMAGE",
            "format": "unknown",
            "detail": f"compressed kernel payload did not contain a valid {arch} image ({detail})",
            "version": None,
            "data": None,
            "changed": False,
        }
    return {
        "status": "BLOCKED_IMAGE",
        "format": "unknown",
        "detail": detail,
        "version": None,
        "data": None,
        "changed": False,
    }


def extract_kernel_version(data: bytes) -> str | None:
    match = VERSION_RE.search(data)
    if not match:
        return None
    return match.group(1).decode("utf-8", errors="replace").strip()


def validate_kernel_file(path: Path, arch: str) -> tuple[str | None, str]:
    if not path.is_file():
        return None, f"missing Linux kernel image: {path}"
    try:
        data = path.read_bytes()
    except OSError as exc:
        return None, f"cannot read Linux kernel image {path}: {exc}"
    return detect_image_kind(data, arch)


def normalize_kernel_file(source: Path, destination: Path, arch: str) -> dict:
    if not source.is_file():
        return {"status": "BLOCKED_IMAGE", "format": "unknown",
                "detail": f"missing kernel source: {source}", "version": None}
    result = normalize_kernel_image(source.read_bytes(), arch)
    if result["status"] == "OK":
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(result["data"])
    return {key: value for key, value in result.items() if key not in ("data", "changed")}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("normalize", "validate"):
        p = sub.add_parser(name)
        p.add_argument("--arch", required=True,
                       choices=("x86_64", "arm64", "riscv64", "arm32", "riscv32"))
        p.add_argument("--input", type=Path, required=True)
        if name == "normalize":
            p.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)

    if args.command == "validate":
        if not args.input.is_file():
            result = {"status": "BLOCKED_IMAGE", "format": "unknown",
                      "detail": f"missing kernel image: {args.input}", "version": None}
        else:
            kind, detail = detect_image_kind(args.input.read_bytes(), args.arch)
            result = {
                "status": "OK" if kind else "BLOCKED_IMAGE",
                "format": kind or "unknown",
                "detail": detail,
                "version": extract_kernel_version(args.input.read_bytes()),
            }
    else:
        result = normalize_kernel_file(args.input, args.output, args.arch)
    print(json.dumps(result, indent=2))
    return 0 if result["status"] == "OK" else 1


if __name__ == "__main__":
    raise SystemExit(main())
