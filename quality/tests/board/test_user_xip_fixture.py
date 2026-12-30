import shutil
import subprocess
from pathlib import Path

import pytest

from tools.board.linker_generator import generate_linker_script
from tools.board.manifest import load_board_manifest
from tools.build.elf_measurement import (
    STATUS_PASS,
    measure_elf_regions,
    validate_xip_application_image,
)

REPO_ROOT = Path(__file__).resolve().parents[3]
FIXTURES_DIR = REPO_ROOT / "quality" / "tests" / "board" / "fixtures"
BOARD_YAML = REPO_ROOT / "platform" / "boards" / "hifive1_rev_b" / "board.yaml"


@pytest.mark.skipif(
    shutil.which("clang") is None or shutil.which("qemu-system-riscv32") is None,
    reason="clang or qemu-system-riscv32 not installed",
)
def test_rv32_protected_user_xip_fixture_on_sifive_e(tmp_path: Path) -> None:
    manifest = load_board_manifest(BOARD_YAML)
    ld_path = tmp_path / "hifive1_user_xip.ld"
    generate_linker_script(manifest, ld_path)

    elf_path = tmp_path / "rv32_user_xip_fixture.elf"
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32imac",
            "-mabi=ilp32",
            "-ffreestanding",
            "-nostdlib",
            "-O2",
            "-fuse-ld=lld",
            "-Wl,--build-id=none",
            "-T",
            str(ld_path),
            str(FIXTURES_DIR / "rv32_user_xip_fixture.S"),
            str(FIXTURES_DIR / "rv32_user_xip_fixture.c"),
            "-o",
            str(elf_path),
        ],
        check=True,
        capture_output=True,
        text=True,
    )

    elf_report = measure_elf_regions(elf_path)
    xip_val = validate_xip_application_image(
        elf_report,
        flash_origin=0x20000000,
        flash_size=0x400000,
        sram_origin=0x80000000,
        sram_size=0x4000,
        max_mpu_regions=8,
        stack_bytes=4096,
        min_region_align=4,
    )
    assert xip_val["status"] == STATUS_PASS

    proc = subprocess.run(
        [
            "timeout",
            "3",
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
    out = proc.stdout + proc.stderr
    for marker in [
        "USER_XIP_FIXTURE: FLASH_EXEC_OK",
        "USER_XIP_FIXTURE: RODATA_FLASH_OK",
        "USER_XIP_FIXTURE: DATA_COPY_OK",
        "USER_XIP_FIXTURE: BSS_ZERO_OK",
        "USER_XIP_FIXTURE: STACK_SRAM_OK",
        "USER_XIP_FIXTURE: UMODE_EXEC_OK",
        "USER_XIP_FIXTURE: DUAL_INSTANCE_OK",
        "USER_XIP_FIXTURE: PMP_FAULTS_ENFORCED_OK",
        "USER_XIP_FIXTURE: PASS",
    ]:
        assert marker in out, f"Missing marker {marker} in output:\n{out}"
