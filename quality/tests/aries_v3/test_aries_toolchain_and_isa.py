"""Host unit tests for RV32IM ELF ISA validation, packaging, and RT sync."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

from tools.board.isa_validator import validate_elf_isa
from tools.board.package_aries import package_aries

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent


def test_isa_validator_rejects_forbidden_instructions(tmp_path: Path):
    asm = tmp_path / "bad.S"
    asm.write_text(
        ".text\n"
        ".globl _start\n"
        "_start:\n"
        "  amoswap.w t1, t1, (t0)\n"
        "  lr.w t2, (t0)\n"
        "  sc.w t3, t2, (t0)\n"
        "  sfence.vma zero, zero\n"
        "  ret\n",
        encoding="utf-8",
    )
    elf = tmp_path / "bad.elf"
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32ima_zicsr",
            "-mabi=ilp32",
            "-nostdlib",
            "-fuse-ld=lld",
            "-Wl,-e,_start",
            str(asm),
            "-o",
            str(elf),
        ],
        check=True,
    )
    res = validate_elf_isa(elf, profile="rv32im", priv_mode="M")
    assert res["status"] == "FAIL"
    cats = {v["category"] for v in res["violations"]}
    assert "atomic" in cats
    assert "privileged_smode" in cats


def test_isa_validator_accepts_clean_rv32im(tmp_path: Path):
    asm = tmp_path / "good.S"
    asm.write_text(
        ".text\n"
        ".globl _start\n"
        "_start:\n"
        "  addi a0, zero, 42\n"
        "  mul a0, a0, a0\n"
        "  csrr a1, mstatus\n"
        "  wfi\n"
        "  j _start\n",
        encoding="utf-8",
    )
    elf = tmp_path / "good.elf"
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32im_zicsr",
            "-mabi=ilp32",
            "-nostdlib",
            "-fuse-ld=lld",
            "-Wl,-e,_start",
            str(asm),
            "-o",
            str(elf),
        ],
        check=True,
    )
    res = validate_elf_isa(elf, profile="rv32im", priv_mode="M")
    assert res["status"] == "PASS"
    assert res["violation_count"] == 0

    out_dir = tmp_path / "pkg"
    assert package_aries(elf, out_dir, board_name="aries_v3", app_name="TEST") == 0
    assert (out_dir / "kernel.bin").is_file()
    assert (out_dir / "memory-layout.json").is_file()
    assert (out_dir / "flash-manifest.json").is_file()
    assert (out_dir / "build-manifest.json").is_file()


def test_host_rt_sync_c_suite(tmp_path: Path):
    exe = tmp_path / "test_rt_sync"
    subprocess.run(
        [
            "gcc",
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            str(REPO_ROOT / "core/kernel/include"),
            str(REPO_ROOT / "core/kernel/src/rt_sync.c"),
            str(REPO_ROOT / "quality/tests/aries_v3/test_rt_sync.c"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    proc = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
    assert "HOST_RT_SYNC_TEST: PASS" in proc.stdout
