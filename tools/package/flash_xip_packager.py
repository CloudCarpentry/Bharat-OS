#!/usr/bin/env python3
"""Board-aware Flash/XIP application packager for Bharat-OS (BH-MICRO-005C)."""

from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

from tools.build.elf_measurement import (
    PF_W,
    PF_X,
    STATUS_PASS,
    measure_elf_regions,
    validate_xip_application_image,
)

CONTAINER_MAGIC = 0xB4A2D1A5
CONTAINER_ABI_VERSION = 0x0100
CONTAINER_HEADER_SIZE = 128
CONTAINER_MODULE_KIND_APP = 3
BH_BOOT_MOD_FLAG_FLASH_XIP = 1 << 0
DIGEST_ALGO_SHA256 = 1
FLASH_SLOT_ALIGN = 4096


def _align_up(value: int, align: int) -> int:
    return (value + align - 1) & ~(align - 1)


def _pack_container_header(
    *,
    name: str,
    payload_size: int,
    digest: bytes,
    target_arch: int = 0,
    elf_class: int = 1,
    flags: int = BH_BOOT_MOD_FLAG_FLASH_XIP,
) -> bytes:
    encoded_name = name.encode("utf-8")
    if len(encoded_name) == 0 or len(encoded_name) >= 32:
        raise ValueError(f"XIP module name must be 1..31 UTF-8 bytes: {name!r}")
    if len(digest) != 32:
        raise ValueError("SHA-256 digest must be 32 bytes")
    name_bytes = encoded_name.ljust(32, b"\x00")
    padding = b"\x00" * 20
    return struct.pack(
        "<IIIIIIIIIII32s32s20s",
        CONTAINER_MAGIC,
        CONTAINER_ABI_VERSION,
        CONTAINER_HEADER_SIZE,
        CONTAINER_MODULE_KIND_APP,
        CONTAINER_HEADER_SIZE,
        payload_size,
        target_arch,
        elf_class,
        flags,
        len(encoded_name),
        DIGEST_ALGO_SHA256,
        digest,
        name_bytes,
        padding,
    )


def package_flash_xip_images(
    *,
    flash_origin: int,
    flash_size: int,
    sram_origin: int,
    sram_size: int,
    modules: Sequence[Tuple[str, Path]],
    output_bin: Path,
    output_manifest: Path,
    max_mpu_regions: int = 8,
    stack_bytes: int = 4096,
    min_region_align: int = 4,
    pad_to_flash_size: bool = False,
) -> Dict[str, Any]:
    """Validate and package native XIP ELF applications into a board Flash image."""
    if not modules:
        raise ValueError("At least one XIP module must be provided")
    if flash_size <= FLASH_SLOT_ALIGN:
        raise ValueError(f"Flash size too small: {flash_size}")

    output_bin.parent.mkdir(parents=True, exist_ok=True)
    output_manifest.parent.mkdir(parents=True, exist_ok=True)

    image_buf = bytearray()
    manifest_entries: List[Dict[str, Any]] = []
    # First payload starts at flash_origin + 4096 (header at +4096 - 128 = +3968)
    cursor = FLASH_SLOT_ALIGN

    for name, elf_path in modules:
        elf_bytes = elf_path.read_bytes()
        elf_report = measure_elf_regions(elf_path)
        xip_val = validate_xip_application_image(
            elf_report,
            flash_origin=flash_origin,
            flash_size=flash_size,
            sram_origin=sram_origin,
            sram_size=sram_size,
            max_mpu_regions=max_mpu_regions,
            stack_bytes=stack_bytes,
            min_region_align=min_region_align,
        )
        if xip_val["status"] != STATUS_PASS:
            raise ValueError(
                f"XIP validation failed for {name} ({elf_path}): {xip_val['violations']}"
            )

        payload_addr = flash_origin + cursor
        # Verify each immutable Flash PT_LOAD segment matches its packaged Flash location
        for idx, seg in enumerate(elf_report.get("load_segments", [])):
            if (int(seg["flags"]) & PF_W) == 0:
                expected_vaddr = payload_addr + int(seg["offset"])
                if int(seg["vaddr"]) != expected_vaddr:
                    raise ValueError(
                        f"{name} segment {idx}: vaddr 0x{int(seg['vaddr']):x} != packaged Flash addr 0x{expected_vaddr:x}"
                    )

        header_offset = cursor - CONTAINER_HEADER_SIZE
        slot_end = _align_up(cursor + len(elf_bytes), FLASH_SLOT_ALIGN)
        if slot_end > flash_size:
            raise ValueError(
                f"Flash overflow packaging {name}: needs {slot_end} B > {flash_size} B"
            )

        digest = hashlib.sha256(elf_bytes).digest()
        raw_class = elf_report.get("elf_class", "ELF32")
        elf_class_num = 2 if raw_class == "ELF64" else (1 if raw_class == "ELF32" else int(raw_class))
        header = _pack_container_header(
            name=name,
            payload_size=len(elf_bytes),
            digest=digest,
            elf_class=elf_class_num,
        )

        if len(image_buf) < slot_end:
            image_buf.extend(b"\x00" * (slot_end - len(image_buf)))
        image_buf[header_offset:cursor] = header
        image_buf[cursor : cursor + len(elf_bytes)] = elf_bytes

        manifest_entries.append(
            {
                "name": name,
                "elf_path": str(elf_path),
                "header_offset": header_offset,
                "header_addr": flash_origin + header_offset,
                "payload_offset": cursor,
                "payload_addr": payload_addr,
                "payload_size": len(elf_bytes),
                "slot_end_offset": slot_end,
                "entry_point": xip_val["entry_point"],
                "sha256": digest.hex(),
                "flash_bytes": xip_val["flash_bytes"],
                "sram_data_bytes": xip_val["sram_data_bytes"],
                "sram_bss_bytes": xip_val["sram_bss_bytes"],
                "copy_bytes": xip_val["copy_bytes"],
                "mpu_regions_required": xip_val["mpu_regions_required"],
            }
        )

        # Next module's 128-byte header sits right before the next 4 KiB-aligned payload
        cursor = slot_end + FLASH_SLOT_ALIGN

    with open(output_bin, "wb") as f:
        f.write(image_buf)
        if pad_to_flash_size and len(image_buf) < flash_size:
            f.truncate(flash_size)

    manifest = {
        "schema_version": "1.0.0",
        "flash_origin": flash_origin,
        "flash_size": flash_size,
        "sram_origin": sram_origin,
        "sram_size": sram_size,
        "used_flash_bytes": len(image_buf),
        "modules": manifest_entries,
    }
    output_manifest.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest
