"""Host tests for isolated RISC-V RVV context arithmetic and validation."""

from __future__ import annotations

import shutil
import subprocess
import textwrap
from pathlib import Path

import pytest


REPO = Path(__file__).resolve().parents[3]
HEADER = REPO / "core/arch/riscv/riscv64/rvv_context.h"
SOURCE = REPO / "core/arch/riscv/riscv64/rvv_context.c"


@pytest.fixture
def native_gcc():
    return shutil.which("gcc") or shutil.which("clang")


def compile_harness(tmp_path: Path, gcc: str, body: str) -> bytes:
    source = tmp_path / "rvv-context-test.c"
    output = tmp_path / "rvv-context-test"
    source.write_text(
        textwrap.dedent(
            f"""
            #include "{HEADER}"
            #include <stdint.h>
            #include <stdio.h>

            int main(void) {{
            {body}
            }}
            """
        ),
        encoding="utf-8",
    )
    subprocess.run(
        [gcc, "-std=c11", "-D_GNU_SOURCE", "-I" + str(HEADER.parent),
         str(source), str(SOURCE), "-o", str(output)],
        check=True,
        capture_output=True,
        text=True,
    )
    return subprocess.run(
        [str(output)],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip().encode()


def test_context_sizes_and_alignment(tmp_path: Path, native_gcc):
    if not native_gcc:
        pytest.skip("No native C compiler")
    output = compile_harness(
        tmp_path,
        native_gcc,
        """
        size_t size;
        if (riscv_rvv_calculate_context_size(16, 16, &size) != RISCV_RVV_OK ||
            size != 48 + 32 * 16) return 1;
        if (riscv_rvv_calculate_context_size(32, 8, &size) != RISCV_RVV_INVALID_ALIGNMENT)
            return 2;
        if (riscv_rvv_calculate_context_size(0, 16, &size) != RISCV_RVV_INVALID_SIZE)
            return 3;
        if (riscv_rvv_calculate_context_size((uint64_t)SIZE_MAX, 16, &size) !=
            RISCV_RVV_INVALID_SIZE) return 4;
        puts("PASS");
        return 0;
        """,
    )
    assert output == b"PASS"
def test_context_initialization_and_secure_clear(tmp_path: Path, native_gcc):
    if not native_gcc:
        pytest.skip("No native C compiler")
    output = compile_harness(
        tmp_path,
        native_gcc,
        """
        _Alignas(16) unsigned char bytes[4096];
        size_t size;
        if (riscv_rvv_calculate_context_size(16, 16, &size) != RISCV_RVV_OK)
            return 1;
        if (riscv_rvv_context_init(bytes, size, 16) != RISCV_RVV_OK)
            return 2;
        riscv_rvv_context_t *ctx = (riscv_rvv_context_t *)bytes;
        if (ctx->vlenb != 16 || ctx->initialized != 1)
            return 3;
        for (size_t i = 0; i < size; ++i) bytes[i] = 0xA5;
        riscv_rvv_context_clear(bytes, size);
        for (size_t i = 0; i < size; ++i)
            if (bytes[i] != 0) return 4;
        puts("PASS");
        return 0;
        """,
    )
    assert output == b"PASS"
