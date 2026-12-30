"""BHARAT_KMEM_RT_OBJECTS: what each CPU reserves for real-time threads, and the tool that suggests it."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "tools" / "bench"))

import rt_pool_sizes  # noqa: E402


def _configure(tmp_path: Path, **defs: str) -> tuple[subprocess.CompletedProcess, str]:
    build = tmp_path / "build"
    proc = subprocess.run(
        ["cmake", "-S", str(REPO_ROOT), "-B", str(build), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DCMAKE_C_COMPILER=clang", "-DARCH=riscv32", "-DBHARAT_ARCH_FAMILY=RISCV32",
         "-DBHARAT_DEVICE_PROFILE=RTOS", "-DBHARAT_PROFILE_MPU_ONLY=ON", "-DBHARAT_PROFILE_MMU_FULL=OFF",
         "-DBHARAT_ENABLE_MMU=OFF", "-DBHARAT_ENABLE_MPU=ON", *(f"-D{k}={v}" for k, v in defs.items())],
        cwd=REPO_ROOT, capture_output=True, text=True)
    header = build / "generated" / "include" / "bharat_config.h"
    return proc, header.read_text(encoding="utf-8") if proc.returncode == 0 else ""


def _value(header: str, name: str) -> str:
    return re.search(rf"#define {name} (.*)", header).group(1).strip()


def test_present_sizes_stay_the_default(tmp_path):
    proc, header = _configure(tmp_path, BHARAT_KMEM_ALLOCATOR="RT_POOL")
    assert proc.returncode == 0, proc.stderr
    assert _value(header, "BHARAT_CONFIG_KMEM_RT_OBJECTS") == "{ {128, 64, 32, 16, 8, 8, 4, 4}, }"
    assert _value(header, "BHARAT_CONFIG_KMEM_RT_GROUPS") == "1"
    assert _value(header, "BHARAT_CONFIG_KMEM_RT_WORDS") == "4"
    assert "BHARAT_KMEM_RT_REPORT 1" not in header


def test_groups_for_cpus_fill_whole_pages(tmp_path):
    proc, header = _configure(tmp_path, BHARAT_KMEM_ALLOCATOR="RT_POOL_STRICT", BHARAT_KMEM_RT_REPORT="ON",
                              BHARAT_KMEM_RT_OBJECTS="0,0,0,1,0,0,0,0/129,65,0,16,9,0,3,5")
    assert proc.returncode == 0, proc.stderr
    assert (_value(header, "BHARAT_CONFIG_KMEM_RT_OBJECTS")
            == "{ {0, 0, 0, 16, 0, 0, 0, 0}, {256, 128, 0, 16, 16, 0, 4, 8}, }")
    assert _value(header, "BHARAT_CONFIG_KMEM_RT_GROUPS") == "2"
    assert _value(header, "BHARAT_CONFIG_KMEM_RT_WORDS") == "8"
    assert "#define BHARAT_KMEM_RT_REPORT 1" in header
    assert re.search(r"KiB for each CPU.*: 4;68", proc.stdout)


@pytest.mark.parametrize("objects", ["1,2,3", "1,2,3,4,5,6,7,8,9", "1,2,3,4,5,6,7,257", "1,2,3,4,5,6,7,08",
                                     "1,2,3,4,5,6,7,x", "1,2,3,4,5,6,7,8/", "1,,3,4,5,6,7,8", ""])
def test_wrong_sizes_fail(tmp_path, objects):
    proc, _ = _configure(tmp_path, BHARAT_KMEM_ALLOCATOR="RT_POOL", BHARAT_KMEM_RT_OBJECTS=objects)
    assert proc.returncode != 0
    assert "BHARAT_KMEM_RT_OBJECTS" in proc.stderr


@pytest.mark.parametrize("defs", [{"BHARAT_KMEM_RT_OBJECTS": "0,0,0,0,0,0,0,1"}, {"BHARAT_KMEM_RT_REPORT": "ON"}])
def test_without_pools_there_is_nothing_to_set(tmp_path, defs):
    proc, _ = _configure(tmp_path, **defs)
    assert proc.returncode != 0
    assert "need BHARAT_KMEM_ALLOCATOR=RT_POOL" in " ".join(proc.stderr.split())


LOG = """noise
KMEM_RT: cpu 0 used 0/128 0/64 0/32 0/16 0/8 0/8 0/4 0/4 refused 0
KMEM_RT: cpu 1 used 0/128 1/64 0/32 0/16 0/8 0/8 0/4 1/4 refused 0
KMEM_RT: cpu 1 used 0/128 50/64 1/32 0/16 0/8 0/8 0/4 4/4+7 refused 7\r
KMEM_RT: cpu 1 program 12 used 0/0 1/8 0/0 0/0 0/0 0/0 0/0 1/2
KMEM_RT: cpu 1 program 12 used 0/0 3/8 0/0 0/0 0/0 0/0 0/0 2/2+5
KMEM_RT: cpu 2 used 0/128 50/64 1/32 0/16 0/8 0/8 0/4 4/4+1 refused 1
"""


def test_suggestion(tmp_path, capsys, monkeypatch):
    log = tmp_path / "boot.log"
    log.write_text(LOG, encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["rt_pool_sizes.py", str(log)])
    assert rt_pool_sizes.main() == 0
    out = capsys.readouterr().out
    assert 'BHARAT_KMEM_RT_OBJECTS: "0,0,0,0,0,0,0,0/0,128,32,0,0,0,0,8"' in out
    assert re.search(r"Program 12 on CPU 1\n +0/0 +3/8 .* 2/2 \(5\) +8\n", out) and "needs at least the sum" in out
    assert "real need is unknown" in out and "8 requests failed" in out


@pytest.mark.parametrize("text", ["", "KMEM_RT: cpu 1 used 0/1 0/1 0/1 0/1 0/1 0/1 0/1 0/1 refused 0\n"])
def test_no_suggestion_from_an_incomplete_log(tmp_path, monkeypatch, text):
    log = tmp_path / "boot.log"
    log.write_text(text, encoding="utf-8")
    monkeypatch.setattr(sys, "argv", ["rt_pool_sizes.py", str(log)])
    assert rt_pool_sizes.main() == 1
