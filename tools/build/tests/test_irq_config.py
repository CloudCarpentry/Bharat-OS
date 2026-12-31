"""Tests for BH-KDS-004A profile-aware IRQ capacities."""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]


def _run_cmake_configure(tmp_path: Path, extra_defs: dict[str, str]) -> subprocess.CompletedProcess:
    build_dir = tmp_path / "build"
    cmd = [
        "cmake",
        "-S",
        str(REPO_ROOT),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_C_COMPILER=clang",
        "-DARCH=riscv32",
        "-DBHARAT_ARCH_FAMILY=RISCV32",
        "-DBHARAT_DEVICE_PROFILE=RTOS",
        "-DBHARAT_PROFILE_MPU_ONLY=ON",
        "-DBHARAT_PROFILE_MMU_FULL=OFF",
        "-DBHARAT_ENABLE_MMU=OFF",
        "-DBHARAT_ENABLE_MPU=ON",
        "-DBHARAT_MAX_CORES=1",
    ]
    for k, v in extra_defs.items():
        cmd.append(f"-D{k}={v}")
    return subprocess.run(cmd, cwd=REPO_ROOT, capture_output=True, text=True)


def test_irq_auto_rtos_mpu_single_core(tmp_path):
    proc = _run_cmake_configure(tmp_path, {})
    assert proc.returncode == 0, proc.stderr
    cfg = (tmp_path / "build" / "generated" / "include" / "bharat_config.h").read_text(encoding="utf-8")
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_DESCRIPTORS\s+128\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_SHARED_ACTIONS\s+2\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_DOMAINS\s+8\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_MAPPINGS\s+160\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_DEFERRED_QUEUE_CAPACITY\s+32\b", cfg)


def test_irq_desktop_defaults_preserved(tmp_path):
    proc = _run_cmake_configure(
        tmp_path,
        {
            "ARCH": "x86_64",
            "BHARAT_ARCH_FAMILY": "X86_64",
            "BHARAT_DEVICE_PROFILE": "DESKTOP",
            "BHARAT_PROFILE_MPU_ONLY": "OFF",
            "BHARAT_PROFILE_MMU_FULL": "ON",
            "BHARAT_ENABLE_MMU": "ON",
            "BHARAT_ENABLE_MPU": "OFF",
            "BHARAT_MAX_CORES": "4",
        },
    )
    assert proc.returncode == 0, proc.stderr
    cfg = (tmp_path / "build" / "generated" / "include" / "bharat_config.h").read_text(encoding="utf-8")
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_DESCRIPTORS\s+256\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_SHARED_ACTIONS\s+4\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_DOMAINS\s+32\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_MAX_MAPPINGS\s+512\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_IRQ_DEFERRED_QUEUE_CAPACITY\s+128\b", cfg)


@pytest.mark.parametrize(
    "var,bad_val",
    [
        ("BHARAT_IRQ_MAX_DESCRIPTORS", "8"),
        ("BHARAT_IRQ_MAX_DESCRIPTORS", "0128"),
        ("BHARAT_IRQ_MAX_SHARED_ACTIONS", "0"),
        ("BHARAT_IRQ_MAX_DOMAINS", "0"),
        ("BHARAT_IRQ_MAX_MAPPINGS", "4"),
        ("BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY", "2"),
    ],
)
def test_irq_invalid_capacities_rejected(tmp_path, var, bad_val):
    proc = _run_cmake_configure(tmp_path, {var: bad_val})
    assert proc.returncode != 0
    assert var in proc.stderr
