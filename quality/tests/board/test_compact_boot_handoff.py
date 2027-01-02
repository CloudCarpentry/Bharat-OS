import shutil
import subprocess
from pathlib import Path

import pytest

from tools.build.elf_measurement import (
    PF_R,
    PF_W,
    PF_X,
    STATUS_FAIL,
    STATUS_PASS,
    account_physical_memory,
    measure_elf_regions,
)

REPO_ROOT = Path(__file__).resolve().parents[3]
FIXTURES_DIR = REPO_ROOT / "quality" / "tests" / "board" / "fixtures"


def _build_handoff_bin(
    tmp_path: Path,
    *,
    fdt_addr: int = 0x80000000,
    kernel_entry: int = 0x80004000,
    name: str = "handoff.bin",
) -> Path:
    src = FIXTURES_DIR / "rv32_compact_boot_handoff.S"
    out = tmp_path / name
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32imac",
            "-mabi=ilp32",
            "-nostdlib",
            f"-DBH_HANDOFF_FDT_ADDR=0x{fdt_addr:x}",
            f"-DBH_HANDOFF_KERNEL_ENTRY=0x{kernel_entry:x}",
            "-Wl,-Ttext=0x80002000",
            "-Wl,--oformat=binary",
            str(src),
            "-o",
            str(out),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    return out


def _build_target_elf(tmp_path: Path) -> Path:
    src = FIXTURES_DIR / "rv32_handoff_target_fixture.c"
    out = tmp_path / "target_relocated.elf"
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32imac",
            "-mabi=ilp32",
            "-ffreestanding",
            "-nostdlib",
            "-fuse-ld=lld",
            "-O2",
            "-Wl,-Ttext=0x80004000",
            "-Wl,-e,_start",
            str(src),
            "-o",
            str(out),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    return out


@pytest.mark.skipif(
    shutil.which("clang") is None or shutil.which("qemu-system-riscv32") is None,
    reason="clang or qemu-system-riscv32 not installed",
)
def test_rv32_compact_boot_handoff_positive_2m(tmp_path: Path) -> None:
    handoff_bin = _build_handoff_bin(tmp_path)
    target_elf = _build_target_elf(tmp_path)

    assert handoff_bin.stat().st_size <= 128

    proc = subprocess.run(
        [
            "timeout",
            "3",
            "qemu-system-riscv32",
            "-machine",
            "virt",
            "-m",
            "2048K",
            "-nographic",
            "-bios",
            "none",
            "-kernel",
            str(target_elf),
            "-device",
            f"loader,file={handoff_bin},addr=0x80002000",
            "-device",
            "loader,addr=0x80002000,cpu-num=0",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    out = proc.stdout + proc.stderr
    assert "HANDOFF_FIXTURE: ENTRY_RELOCATED_OK" in out
    assert "HANDOFF_FIXTURE: HART_ID_OK" in out
    assert "HANDOFF_FIXTURE: FDT_PTR_OK" in out
    assert "HANDOFF_FIXTURE: FDT_VALID_OK" in out
    assert "HANDOFF_FIXTURE: PASS" in out


@pytest.mark.skipif(
    shutil.which("clang") is None or shutil.which("qemu-system-riscv32") is None,
    reason="clang or qemu-system-riscv32 not installed",
)
def test_rv32_compact_boot_handoff_invalid_fdt_fails_closed(tmp_path: Path) -> None:
    # Point handoff at zeroed RAM (0x80001800) instead of real FDT (0x80000000)
    handoff_bin = _build_handoff_bin(tmp_path, fdt_addr=0x80001800, name="handoff_bad.bin")
    target_elf = _build_target_elf(tmp_path)

    proc = subprocess.run(
        [
            "timeout",
            "2",
            "qemu-system-riscv32",
            "-machine",
            "virt",
            "-m",
            "2048K",
            "-nographic",
            "-bios",
            "none",
            "-kernel",
            str(target_elf),
            "-device",
            f"loader,file={handoff_bin},addr=0x80002000",
            "-device",
            "loader,addr=0x80002000,cpu-num=0",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    out = proc.stdout + proc.stderr
    assert "HANDOFF_FIXTURE: PASS" not in out
    assert "HANDOFF_FIXTURE: ENTRY_RELOCATED_OK" not in out


@pytest.mark.skipif(
    shutil.which("clang") is None,
    reason="clang not installed",
)
def test_compact_boot_handoff_layout_accounting(tmp_path: Path) -> None:
    target_elf = _build_target_elf(tmp_path)
    m = measure_elf_regions(target_elf)

    # Relocated target at 0x80004000 with FDT at 0x80000000 and handoff reserved [0x80002000, 0x80003000)
    ok = account_physical_memory(
        ram_origin=0x80000000,
        ram_size=2048 * 1024,
        elf_report=m,
        dtb_start=0x80000000,
        dtb_size=0x1200,
        reserved_regions=[{"name": "boot_handoff", "origin": 0x80002000, "length": 0x1000}],
        init_module_start=0x80100000,
        init_module_size=0x23000,
        user_base=0x80124000,
        user_size=0xDC000,
        user_granule=0x4000,
    )
    assert ok["status"] == STATUS_PASS

    # Negative: kernel overlapping handoff reserved region
    bad = account_physical_memory(
        ram_origin=0x80000000,
        ram_size=2048 * 1024,
        elf_report=m,
        reserved_regions=[{"name": "boot_handoff", "origin": 0x80004000, "length": 0x1000}],
    )
    assert bad["status"] == STATUS_FAIL
    assert any("overlaps reserved" in v for v in bad["violations"])
