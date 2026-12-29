"""Tests for BH-KDS-006 profile-aware IPC and multikernel channel capacities."""

from __future__ import annotations

import re
import subprocess
import sys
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
        "-DBHARAT_ARCH_FAMILY=X86_64",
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


def test_ipc_mk_auto_rtos_mpu_single_core(tmp_path):
    proc = _run_cmake_configure(tmp_path, {"ARCH": "riscv32", "BHARAT_ARCH_FAMILY": "RISCV32"})
    assert proc.returncode == 0, proc.stderr
    cfg = (tmp_path / "build" / "generated" / "include" / "bharat_config.h").read_text(encoding="utf-8")
    assert re.search(r"#define\s+BHARAT_CONFIG_IPC_ENDPOINTS_PER_CORE\s+8\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_MK_AUX_CHANNELS\s+2\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_MK_RING_CAPACITY\s+8\b", cfg)


def test_ipc_mk_desktop_defaults_preserved(tmp_path):
    proc = _run_cmake_configure(
        tmp_path,
        {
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
    assert re.search(r"#define\s+BHARAT_CONFIG_IPC_ENDPOINTS_PER_CORE\s+64\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_MK_AUX_CHANNELS\s+8\b", cfg)
    assert re.search(r"#define\s+BHARAT_CONFIG_MK_RING_CAPACITY\s+32\b", cfg)


@pytest.mark.parametrize(
    "var,bad_val",
    [
        ("BHARAT_IPC_ENDPOINTS_PER_CORE", "0"),
        ("BHARAT_IPC_ENDPOINTS_PER_CORE", "08"),
        ("BHARAT_IPC_ENDPOINTS_PER_CORE", "999"),
        ("BHARAT_MK_AUX_CHANNELS", "0"),
        ("BHARAT_MK_AUX_CHANNELS", "02"),
        ("BHARAT_MK_RING_CAPACITY", "1"),
        ("BHARAT_MK_RING_CAPACITY", "08"),
    ],
)
def test_ipc_mk_invalid_capacities_rejected(tmp_path, var, bad_val):
    proc = _run_cmake_configure(tmp_path, {var: bad_val})
    assert proc.returncode != 0
    assert var in proc.stderr
