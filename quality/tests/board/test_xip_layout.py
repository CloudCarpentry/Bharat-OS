#!/usr/bin/env python3
"""Flash/XIP startup, ROM/RAM separation, and negative layout tests."""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.linker_generator import generate_linker_script
from tools.board.manifest import load_board_manifest
from tools.board.validate import BoardValidator
from tools.build.elf_measurement import (
    PF_R,
    PF_W,
    PF_X,
    STATUS_FAIL,
    validate_board_memory_regions,
    validate_boot_memory_layout,
)


def _have_rv32_clang() -> bool:
    return shutil.which("clang") is not None and shutil.which("ld.lld") is not None


def _compile_rv32_fixture(
    linker_script: Path,
    extra_c: str,
    out_elf: Path,
) -> subprocess.CompletedProcess[str]:
    extra_src = out_elf.parent / "extra.c"
    extra_src.write_text(extra_c, encoding="utf-8")
    return subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32imac",
            "-mabi=ilp32",
            "-Os",
            "-ffreestanding",
            "-nostdlib",
            "-T",
            str(linker_script),
            str(REPO_ROOT / "quality/tests/board/fixtures/rv32_xip_startup.S"),
            str(REPO_ROOT / "quality/tests/board/fixtures/rv32_xip_startup_fixture.c"),
            str(extra_src),
            "-fuse-ld=lld",
            "-o",
            str(out_elf),
        ],
        capture_output=True,
        text=True,
        check=False,
    )


def test_riscv32_mcu_linker_template_contains_rom_ram_and_overlap_assertions(tmp_path: Path) -> None:
    manifest = load_board_manifest(REPO_ROOT / "platform/boards/hifive1_rev_b/board.yaml")
    ld_path = tmp_path / "hifive1.ld"
    generate_linker_script(manifest, ld_path)
    text = ld_path.read_text(encoding="utf-8")

    assert ".app_images" in text
    assert ".pstore" in text
    assert "__data_load = LOADADDR(.data);" in text
    assert "__flash_end = __data_load + SIZEOF(.data);" in text
    assert "Bharat-OS Flash overflow" in text
    assert "Bharat-OS LMA/VMA overlap" in text


@pytest.mark.skipif(not _have_rv32_clang(), reason="clang/ld.lld unavailable")
def test_rv32_xip_fixture_build_validate_and_qemu_sifive_e(tmp_path: Path) -> None:
    manifest = load_board_manifest(REPO_ROOT / "platform/boards/hifive1_rev_b/board.yaml")
    ld_path = tmp_path / "hifive1.ld"
    generate_linker_script(manifest, ld_path)

    elf_path = tmp_path / "xip_fixture.elf"
    res = _compile_rv32_fixture(ld_path, "/* nominal */\n", elf_path)
    assert res.returncode == 0, res.stderr

    assert BoardValidator(manifest, elf_path=elf_path).validate_all() is True

    if shutil.which("qemu-system-riscv32") is not None:
        qemu = subprocess.run(
            [
                "timeout",
                "3s",
                "qemu-system-riscv32",
                "-machine",
                "sifive_e",
                "-nographic",
                "-bios",
                "none",
                "-kernel",
                str(elf_path),
                "-device",
                "loader,addr=0x20000000,cpu-num=0",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        assert "XIP_FIXTURE: FLASH_TEXT_OK" in qemu.stdout
        assert "XIP_FIXTURE: DATA_COPY_OK" in qemu.stdout
        assert "XIP_FIXTURE: BSS_ZERO_OK" in qemu.stdout
        assert "XIP_FIXTURE: PASS" in qemu.stdout


@pytest.mark.skipif(not _have_rv32_clang(), reason="clang/ld.lld unavailable")
def test_negative_sram_overflow_and_flash_overflow_rejected_by_linker(tmp_path: Path) -> None:
    manifest = load_board_manifest(REPO_ROOT / "platform/boards/hifive1_rev_b/board.yaml")
    ld_path = tmp_path / "hifive1.ld"
    generate_linker_script(manifest, ld_path)

    # 1. SRAM overflow: 16 KiB DTIM - 4 KiB stack = 12 KiB limit; 14 KiB BSS must fail link
    sram_ovf_elf = tmp_path / "sram_ovf.elf"
    res_sram = _compile_rv32_fixture(
        ld_path,
        "volatile unsigned char big_bss[14 * 1024];\n",
        sram_ovf_elf,
    )
    assert res_sram.returncode != 0
    assert "DTIM/SRAM overflow" in res_sram.stderr

    # 2. Flash overflow: > 4 MiB rodata must fail link
    flash_ovf_elf = tmp_path / "flash_ovf.elf"
    res_flash = _compile_rv32_fixture(
        ld_path,
        'const unsigned char big_ro[5 * 1024 * 1024] = {1};\n',
        flash_ovf_elf,
    )
    assert res_flash.returncode != 0
    assert "Flash overflow" in res_flash.stderr


@pytest.mark.skipif(not _have_rv32_clang(), reason="clang/ld.lld unavailable")
def test_negative_invalid_entry_point_rejected(tmp_path: Path) -> None:
    manifest = load_board_manifest(REPO_ROOT / "platform/boards/hifive1_rev_b/board.yaml")
    ld_path = tmp_path / "hifive1.ld"
    generate_linker_script(manifest, ld_path)
    # Force entry outside flash (into SRAM 0x80000000)
    bad_ld = tmp_path / "bad_entry.ld"
    bad_ld.write_text(
        ld_path.read_text(encoding="utf-8").replace("ENTRY(_start)", "ENTRY(0x80000000)"),
        encoding="utf-8",
    )
    elf_path = tmp_path / "bad_entry.elf"
    res = _compile_rv32_fixture(bad_ld, "/* bad entry */\n", elf_path)
    assert res.returncode == 0, res.stderr
    assert BoardValidator(manifest, elf_path=elf_path).validate_all() is False


def test_negative_wx_and_fdt_boot_module_collisions() -> None:
    # Writable+Executable segment in Flash-only / SRAM-only board must be rejected
    board_regions = [
        {"name": "flash", "type": "flash", "origin": 0x20000000, "length": 0x400000, "executable": True, "writable": False},
        {"name": "dtim", "type": "sram", "origin": 0x80000000, "length": 0x4000, "executable": False, "writable": True},
    ]
    wx_measurement = {
        "load_segments": [
            {"index": 0, "paddr": 0x20000000, "vaddr": 0x20000000, "memory_bytes": 0x1000, "file_bytes": 0x1000, "flags": PF_R | PF_W | PF_X}
        ],
        "flash_storage_bytes": 0x1000,
        "physically_occupied_ram_bytes": 0,
    }
    res_wx = validate_board_memory_regions(wx_measurement, board_regions)
    assert res_wx["status"] == STATUS_FAIL

    # Boot module and FDT collision at 2 MiB (0x80000000) must be rejected
    res_overlap = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=0x200000,
        kernel_start=0x80000000,
        kernel_size=0xD8000,
        user_base=0x80120000,
        user_size=0xE0000,
        user_granule=0x4000,
        dtb_start=0x80000000,
        dtb_size=0x1200,
        init_module_start=0x80100000,
        init_module_size=0x1F000,
    )
    assert res_overlap["status"] == STATUS_FAIL
