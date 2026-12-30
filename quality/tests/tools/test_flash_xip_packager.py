import subprocess
from pathlib import Path

import pytest

from tools.package.flash_xip_packager import (
    CONTAINER_MAGIC,
    package_flash_xip_images,
)

REPO_ROOT = Path(__file__).resolve().parents[3]


def test_flash_xip_packager_valid_and_negative(tmp_path: Path) -> None:
    src_s = tmp_path / "app.S"
    src_s.write_text(
        '.section .text.init, "ax"\n'
        '.globl _start\n'
        '_start:\n'
        '    li a0, 42\n'
        '    j _start\n'
        '.section .sdata, "aw"\n'
        '    .word 0x12345678\n',
        encoding="utf-8",
    )
    ld_s = tmp_path / "app.ld"
    ld_s.write_text(
        'OUTPUT_ARCH(riscv)\n'
        'ENTRY(_start)\n'
        'SECTIONS {\n'
        '  . = 0x22002000;\n'
        '  .text : ALIGN(4096) { KEEP(*(.text.init)) *(.text*) }\n'
        '  .sdata 0x00000000 : AT(ADDR(.text) + SIZEOF(.text)) { *(.sdata*) }\n'
        '}\n',
        encoding="utf-8",
    )
    elf_path = tmp_path / "xip_app.elf"
    subprocess.run(
        [
            "clang",
            "--target=riscv32-unknown-none-elf",
            "-march=rv32imac",
            "-mabi=ilp32",
            "-nostdlib",
            "-fuse-ld=lld",
            "-Wl,--build-id=none",
            "-Wl,-z,max-page-size=4096",
            "-T",
            str(ld_s),
            str(src_s),
            "-o",
            str(elf_path),
        ],
        check=True,
        capture_output=True,
        text=True,
    )

    out_bin = tmp_path / "flash_xip.bin"
    out_manifest = tmp_path / "flash-xip-manifest.json"
    manifest = package_flash_xip_images(
        flash_origin=0x22000000,
        flash_size=0x02000000,
        sram_origin=0x00000000,
        sram_size=0x2000,
        modules=[("apps/xip_demo", elf_path)],
        output_bin=out_bin,
        output_manifest=out_manifest,
    )
    assert len(manifest["modules"]) == 1
    mod = manifest["modules"][0]
    assert mod["payload_addr"] == 0x22001000
    assert mod["header_addr"] == 0x22001000 - 128
    assert mod["entry_point"] == 0x22002000
    raw = out_bin.read_bytes()
    assert int.from_bytes(raw[mod["header_offset"] : mod["header_offset"] + 4], "little") == CONTAINER_MAGIC

    # Negative: Flash overflow rejected
    with pytest.raises(ValueError, match="Flash overflow|outside Flash"):
        package_flash_xip_images(
            flash_origin=0x22000000,
            flash_size=0x2000,
            sram_origin=0x00000000,
            sram_size=0x2000,
            modules=[("apps/xip_demo", elf_path)],
            output_bin=tmp_path / "bad.bin",
            output_manifest=tmp_path / "bad.json",
        )
