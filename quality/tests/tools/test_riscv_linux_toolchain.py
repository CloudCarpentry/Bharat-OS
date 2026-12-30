"""Synthetic and host checks for the scalar RISC-V 64 Linux toolchain."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from tools.bench.riscv_linux_toolchain import (
    ToolchainError,
    inspect_scalar_binary,
)


def fake_tools(tmp_path: Path, isa: str, dynamic: bool = False, vector: list[str] | None = None):
    compiler = tmp_path / "riscv64-linux-gnu-gcc"
    compiler.write_text("#!/bin/sh\nexit 0\n")
    compiler.chmod(0o755)
    readelf = tmp_path / "readelf"
    readelf.write_text("#!/bin/sh\ncase \"$1\" in\n-A) echo 'Tag_RISCV_arch: \"'\"$RVC_ISA\"'\"' ;;\n-l) echo '  INTERP  ' ;;\n-d) echo '  (NEEDED) [libc.so]' ;;\nesac\n")
    readelf.chmod(0o755)
    objdump = tmp_path / "objdump"
    objdump.write_text("#!/bin/sh\necho '  0: vsetvli t0,t1,e32,m1,ta,ma' 2>/dev/null || true\n")
    objdump.chmod(0o755)
    return compiler, readelf, objdump


def test_scalar_isa_acceptance(tmp_path: Path, monkeypatch):
    binary = tmp_path / "linux-bench"
    binary.write_bytes(b"ELF")
    compiler = tmp_path / "gcc"
    readelf = tmp_path / "readelf"
    objdump = tmp_path / "objdump"

    for path, text in (
        (compiler, "#!/bin/sh\nif [ \"$1\" = --version ]; then echo 'riscv64 GCC 13.3.0'; elif [ \"$1\" = -dumpmachine ]; then echo riscv64-linux-gnu; elif [ \"$1\" = -print-sysroot ]; then echo /; elif [ \"$1\" = -dM ]; then echo '#define __riscv 1'; fi\n"),
        (readelf, "#!/bin/sh\nif [ \"$1\" = -A ]; then echo 'Tag_RISCV_arch: \"rv64i2p1_m2p0_a2p1_f2p2_d2p2_c2p0\"'; elif [ \"$1\" = -l ]; then echo 'LOAD'; elif [ \"$1\" = -d ]; then echo 'No dynamic section'; fi\n"),
        (objdump, "#!/bin/sh\necho '  1000: addi sp,sp,-16'\n"),
    ):
        path.write_text(text)
        path.chmod(0o755)

    report = inspect_scalar_binary(binary, str(compiler), str(readelf), str(objdump))
    assert report["status"] == "PASS"
    assert "_v1p0" not in report["isa_attribute"]


@pytest.mark.parametrize(
    "isa, vector",
    [
        ("rv64i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_v1p0_zvl128b1p0", ["v"]),
        ("rv64i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zve32x1p0", ["zve"]),
    ],
)
def test_vector_isa_is_rejected(tmp_path: Path, isa: str, vector: list[str]):
    binary = tmp_path / "vector-bench"
    binary.write_bytes(b"ELF")
    compiler = tmp_path / "gcc"
    readelf = tmp_path / "readelf"
    objdump = tmp_path / "objdump"
    (compiler).write_text("#!/bin/sh\nif [ \"$1\" = --version ]; then echo 'GCC 13'; elif [ \"$1\" = -dumpmachine ]; then echo riscv64-linux-gnu; elif [ \"$1\" = -print-sysroot ]; then echo /; elif [ \"$1\" = -dM ]; then echo '#define __riscv 1'; fi\n")
    (readelf).write_text(
        "#!/usr/bin/python3\n"
        "import sys\n"
        f"isa={isa!r}\n"
        "if sys.argv[1] == '-A': print('Tag_RISCV_arch: \"' + isa + '\"')\n"
        "elif sys.argv[1] == '-l': print('LOAD')\n"
        "else: print('No dynamic section')\n"
    )
    (objdump).write_text("#!/bin/sh\necho '  1000: addi sp,sp,-16'\n")
    for path in (compiler, readelf, objdump):
        path.chmod(0o755)

    with pytest.raises(ToolchainError, match="RVV ISA attribute"):
        inspect_scalar_binary(binary, str(compiler), str(readelf), str(objdump))


def test_dynamic_linked_binary_is_rejected(tmp_path: Path):
    binary = tmp_path / "dynamic-bench"
    binary.write_bytes(b"ELF")
    compiler = tmp_path / "gcc"
    readelf = tmp_path / "readelf"
    objdump = tmp_path / "objdump"
    (compiler).write_text("#!/bin/sh\nif [ \"$1\" = --version ]; then echo 'GCC 13'; elif [ \"$1\" = -dumpmachine ]; then echo riscv64-linux-gnu; elif [ \"$1\" = -print-sysroot ]; then echo /; elif [ \"$1\" = -dM ]; then echo '#define __riscv 1'; fi\n")
    (readelf).write_text("#!/bin/sh\nif [ \"$1\" = -A ]; then echo 'Tag_RISCV_arch: \"rv64i2p1_m2p0_a2p1_f2p2_d2p2_c2p0\"'; elif [ \"$1\" = -l ]; then echo '  INTERP'; else echo '  (NEEDED) [libc.so]'; fi\n")
    (objdump).write_text("#!/bin/sh\necho '  1000: addi sp,sp,-16'\n")
    for path in (compiler, readelf, objdump):
        path.chmod(0o755)

    with pytest.raises(ToolchainError, match="dynamically linked"):
        inspect_scalar_binary(binary, str(compiler), str(readelf), str(objdump))
