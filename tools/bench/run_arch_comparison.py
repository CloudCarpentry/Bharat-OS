#!/usr/bin/env python3
"""Compare thread, IPC, and syscall performance across architectures and memory models:
1. Bharat-OS Native
2. Bharat-OS Linux Personality
3. Actual Linux on QEMU (or an RTOS peer on lower-hardware MPU targets)

Matrix:
  MMU-Full:  x86_64, arm64, riscv64
  MMU-Lite:  arm32, riscv32
  MPU:       arm32 (Cortex-R52, 2 CPUs), riscv32 (4 CPUs)

Runs natively on both Windows and Linux. Outputs JSON and Markdown comparison tables
under build/bench-results/.  Reports and logs are always retained.  --report-only
returns zero after writing reports; --strict returns non-zero when a required
comparison fails, times out, or lacks required evidence.
"""

import argparse
import datetime
import hashlib
import json
import math
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

import yaml

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))

from tools.bench.linux_kernel_image import detect_image_kind, normalize_kernel_image
from tools.bench.run_linux_compare import cpio
from tools.bench.run_smp_bench import run_target as run_smp_target
from tools.build.paths import get_manifest_dir
from tools.build.target_resolver import resolve_yaml_target
from tools.run.emulator import find_emulator
from tools.run.runner_qemu import (
    build_qemu_command,
    load_run_manifest,
    online_cpus_from_log,
)
from tools.bench.riscv_linux_toolchain import (
    ToolchainError,
    compiler_provenance,
    resolve_compiler,
)

SCHEMA_VERSION = 2

# Honest status classification vocabulary.
PASS = "PASS"
FAIL_BUILD = "FAIL_BUILD"
FAIL_BOOT = "FAIL_BOOT"
FAIL_BENCHMARK = "FAIL_BENCHMARK"
TIMEOUT = "TIMEOUT"
BLOCKED_TOOLCHAIN = "BLOCKED_TOOLCHAIN"
BLOCKED_IMAGE = "BLOCKED_IMAGE"
UNSUPPORTED = "UNSUPPORTED"
NOT_RUN = "NOT_RUN"
PARTIAL = "PARTIAL"
STATUS_CODES = (
    PASS, FAIL_BUILD, FAIL_BOOT, FAIL_BENCHMARK, TIMEOUT,
    BLOCKED_TOOLCHAIN, BLOCKED_IMAGE, UNSUPPORTED, NOT_RUN, PARTIAL,
)

# Short codes used in the Markdown execution matrix.
SHORT_STATUS = {
    PASS: "PASS",
    FAIL_BUILD: "FAIL_BUILD",
    FAIL_BOOT: "FAIL_BOOT",
    FAIL_BENCHMARK: "FAIL_BENCH",
    TIMEOUT: "TIMEOUT",
    BLOCKED_TOOLCHAIN: "BLOCK_TC",
    BLOCKED_IMAGE: "BLOCK_IMG",
    UNSUPPORTED: "UNSUPPORTED",
    NOT_RUN: "NOT_RUN",
    PARTIAL: "PARTIAL",
}

# Expected benchmark operations from quality/benchmarks/linux/linux_personality_bench.c.
EXPECTED_LINUX_METRICS = (
    "syscall.getpid",
    "syscall.clock_gettime",
    "yield",
    "pipe_create_close",
    "poll_ready_fd",
    "mmap_touch_munmap",
    "mmap_touch_munmap_64k",
    "thread_start_and_join",
    "pipe_round_trip",
    "pipe_transfer_4k",
    "mmap_beside_3_reading_threads",
    "mmap_beside_3_polling_threads",
    "futex_round_trip",
    "condvar_round_trip",
    "parallel_ipc.threads_4",
    "compute_and_call.threads_4",
    "signal_to_itself",
    "fork_exit_wait.own_0",
    "fork_exit_wait.own_1mib",
    "fork_exit_wait.own_1mib_written",
    "fork_exit_wait.own_16mib",
    "fork_exit_wait.own_16mib_quarter_written",
    "fork_exit_wait.own_16mib_written",
    "fork_exit_wait.own_16mib_left_out",
    "fork_exec_exit_wait",
    "pipe_round_trip.programs",
    "signal_round_trip.programs",
)
BHARAT_ONLY_LINUX_METRICS = (
    "fork_exit_wait.own_16mib_at_once",
    "fork_exit_wait.own_16mib_written_at_once",
)
EXPECTED_RTOS_METRICS = (
    "yield",
    "thread_run.same_cpu",
    "thread_run.other_cpu",
    "thread_move.there_and_back",
    "thread_start_and_join",
    "sem_round_trip",
    "ipc_round_trip",
)
REQUIRED_NATIVE_METRICS = ("kernel.yield", "kernel.thread_run.same_cpu")
REQUIRED_NATIVE_PROGRAM_METRICS = ("program_on_cpu0.syscall.at_home",)
LINUX_BENCH_WORKLOAD = {
    "name": "linux_personality_bench",
    "batches": 21,
    "singles": 1000,
    "slow_batch_ops": 100,
}

LINUX_BOOT_MARKER = "LINUX_BENCH_BOOT: start"
LINUX_SYS_RE = re.compile(
    r"LINUX_BENCH_SYS:\s+kernel=(\S+)\s+machine=(\S+)\s+cpus_online=(\d+)"
    r"(?:\s+batches=(\d+)\s+singles=(\d+)\s+slow_batch_ops=(\d+))?"
)
LINUX_BENCH_RE = re.compile(r"LINUX_BENCH:\s+([\w.]+)\s+([0-9]+(?:\.[0-9]+)?)\s*$")
RTOS_BENCH_RE = re.compile(r"RTOS_BENCH:\s+([\w.]+)\s+([0-9]+(?:\.[0-9]+)?)\s*$")
COSTS = ("faults", "waits", "preempts", "moves", "flushes")
COST_RE = re.compile(r"LINUX_BENCH_COST: ([\w.]+) (\d+)((?: -?\d+){%d})\s*$" % len(COSTS))
MEMORY_RE = re.compile(r"LINUX_BENCH_MEMORY: (\d+)\s*$")
TAIL_RE = re.compile(r"LINUX_BENCH_TAIL: ([\w.]+) (\d+) ([\d.]+) ([\d.]+) ([\d.]+)\s*$")
RTOS_KINDS = ("zephyr", "freertos", "rtems")


@dataclass(frozen=True)
class BenchConfig:
    config_id: str
    arch: str
    memory_model: str  # Bharat-OS model: "mmu-full", "mmu-lite", "mpu"
    cpus: int
    native_target: str
    native_has_user: bool
    linux_personality_target: Optional[str]
    linux_personality_cc: tuple[str, ...]
    linux_personality_unsupported_reason: Optional[str]
    actual_linux_kernel: str
    actual_linux_cc: Optional[tuple[str, ...]]
    actual_linux_qemu_bin: str
    actual_linux_machine: str
    actual_linux_cpu: Optional[str]
    actual_linux_memory: str
    actual_linux_append: str
    actual_linux_extra_args: tuple[str, ...] = ()
    native_qemu_bin: str = ""
    native_machine: str = ""
    comparison_os: str = "linux"  # "linux" or "rtos"
    comparison_os_label: str = "Linux"
    execution_profile: str = "gp"
    board: str = ""
    peer_memory_model: str = "linux-mmu"
    actual_linux_irq: str = ""
    actual_linux_firmware: str = ""
    actual_linux_cc_candidates: tuple[str, ...] = ()


CONFIGS: tuple[BenchConfig, ...] = (
    BenchConfig(
        config_id="x86_64-mmu-full",
        arch="x86_64",
        memory_model="mmu-full",
        cpus=4,
        native_target="x86_64_desktop_smp_bench",
        native_has_user=True,
        linux_personality_target="x86_64_desktop_headless_linux",
        linux_personality_cc=("x86_64-linux-gnu-gcc", "gcc"),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-x86_64",
        actual_linux_cc=("gcc", "-O2", "-static-pie", "-pthread"),
        actual_linux_cc_candidates=("x86_64-linux-gnu-gcc", "gcc"),
        actual_linux_qemu_bin="qemu-system-x86_64",
        actual_linux_machine="q35",
        actual_linux_cpu="max",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 quiet mitigations=off rdinit=/init",
        native_qemu_bin="qemu-system-x86_64",
        native_machine="q35",
        execution_profile="gp",
        board="qemu-virt-x86_64",
        peer_memory_model="linux-mmu",
        actual_linux_irq="IOAPIC (QEMU q35)",
        actual_linux_firmware="SeaBIOS (QEMU q35 default)",
    ),
    BenchConfig(
        config_id="arm64-mmu-full",
        arch="arm64",
        memory_model="mmu-full",
        cpus=4,
        native_target="arm64_desktop_smp_bench",
        native_has_user=True,
        linux_personality_target="arm64_desktop_headless_linux",
        linux_personality_cc=(
            "aarch64-linux-gnu-gcc", "aarch64-linux-gnu-gcc-14",
            "aarch64-linux-gnu-gcc-13", "aarch64-linux-gnu-gcc-12",
        ),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-arm64",
        actual_linux_cc=("aarch64-linux-gnu-gcc", "-O2", "-static-pie", "-pthread"),
        actual_linux_cc_candidates=(
            "aarch64-linux-gnu-gcc", "aarch64-linux-gnu-gcc-14",
            "aarch64-linux-gnu-gcc-13", "aarch64-linux-gnu-gcc-12",
        ),
        actual_linux_qemu_bin="qemu-system-aarch64",
        actual_linux_machine="virt,gic-version=2",
        actual_linux_cpu="cortex-a72",
        actual_linux_memory="1024M",
        actual_linux_append="console=ttyAMA0 earlycon=pl011,0x9000000 quiet mitigations=off rdinit=/init",
        native_qemu_bin="qemu-system-aarch64",
        native_machine="virt,gic-version=2",
        execution_profile="gp",
        board="qemu-virt-arm64",
        peer_memory_model="linux-mmu",
        actual_linux_irq="GICv2 (virt,gic-version=2)",
        actual_linux_firmware="none (QEMU direct -kernel loader)",
    ),
    BenchConfig(
        config_id="riscv64-mmu-full",
        arch="riscv64",
        memory_model="mmu-full",
        cpus=4,
        native_target="riscv64_desktop_smp_bench",
        native_has_user=True,
        linux_personality_target="riscv64_desktop_headless_linux",
        linux_personality_cc=(
            "riscv64-linux-gnu-gcc", "riscv64-linux-gnu-gcc-14",
            "riscv64-linux-gnu-gcc-13", "riscv64-linux-gnu-gcc-12",
            "riscv64-linux-gnu-gcc-11",
        ),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-riscv64",
        actual_linux_cc=(
            "riscv64-linux-gnu-gcc",
            "-O2",
            "-static",
            "-pthread",
            "-march=rv64gc",
            "-mabi=lp64d",
        ),
        actual_linux_cc_candidates=(
            "riscv64-linux-gnu-gcc", "riscv64-linux-gnu-gcc-14",
            "riscv64-linux-gnu-gcc-13", "riscv64-linux-gnu-gcc-12",
            "riscv64-linux-gnu-gcc-11",
        ),
        actual_linux_qemu_bin="qemu-system-riscv64",
        actual_linux_machine="virt",
        actual_linux_cpu="rv64",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 earlycon=sbi quiet rdinit=/init",
        native_qemu_bin="qemu-system-riscv64",
        native_machine="virt",
        execution_profile="gp",
        board="virt",
        peer_memory_model="linux-mmu",
        actual_linux_irq="PLIC + CLINT (QEMU virt)",
        actual_linux_firmware="OpenSBI (QEMU virt default dynamic firmware)",
    ),
    BenchConfig(
        config_id="arm32-mmu-lite",
        arch="arm32",
        memory_model="mmu-lite",
        cpus=4,
        native_target="arm32_mmu_lite_smp_bench",
        native_has_user=False,
        linux_personality_target="arm32_edge_headless_linux",
        linux_personality_cc=(
            "arm-linux-gnueabihf-gcc", "arm-linux-gnueabihf-gcc-13",
            "arm-linux-gnueabihf-gcc-12",
        ),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-arm32",
        actual_linux_cc=("arm-linux-gnueabihf-gcc", "-O2", "-static", "-pthread"),
        actual_linux_cc_candidates=(
            "arm-linux-gnueabihf-gcc", "arm-linux-gnueabihf-gcc-13",
            "arm-linux-gnueabihf-gcc-12",
        ),
        actual_linux_qemu_bin="qemu-system-arm",
        actual_linux_machine="virt",
        actual_linux_cpu="cortex-a15",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyAMA0 earlycon=pl011,0x9000000 quiet rdinit=/init",
        native_qemu_bin="qemu-system-arm",
        native_machine="virt",
        comparison_os="linux",
        comparison_os_label="Linux (peer uses its own MMU, not Bharat's)",
        execution_profile="mix",
        board="qemu-virt-arm32",
        peer_memory_model="linux-mmu",
        actual_linux_irq="GICv2 (QEMU virt)",
        actual_linux_firmware="none (QEMU direct -kernel loader)",
    ),
    BenchConfig(
        config_id="arm32-mpu",
        arch="arm32",
        memory_model="mpu",
        cpus=2,
        native_target="arm32_rtos_mpu_smp_bench",
        native_has_user=False,
        linux_personality_target=None,
        linux_personality_cc=(),
        linux_personality_unsupported_reason="UNSUPPORTED (no arm32 MPU Linux personality)",
        actual_linux_kernel="vmlinuz-arm32-mpu",
        actual_linux_cc=("arm-linux-gnueabihf-gcc", "-O2", "-static", "-pthread"),
        actual_linux_qemu_bin="qemu-system-arm",
        actual_linux_machine="mps3-an536",
        actual_linux_cpu="cortex-r52",
        actual_linux_memory="256M",
        actual_linux_append="console=ttyAMA0 quiet",
        native_qemu_bin="qemu-system-arm",
        native_machine="mps3-an536",
        comparison_os="rtos",
        comparison_os_label="RTOS (Zephyr / FreeRTOS / RTEMS)",
        execution_profile="rt",
        board="mps3-an536",
        peer_memory_model="rtos-native",
        actual_linux_irq="GICv2 (mps3-an536)",
        actual_linux_firmware="none (QEMU direct -kernel loader)",
    ),
    BenchConfig(
        config_id="riscv32-mmu-lite",
        arch="riscv32",
        memory_model="mmu-lite",
        cpus=4,
        native_target="riscv32_mmu_lite_smp_bench",
        native_has_user=False,
        linux_personality_target=None,
        linux_personality_cc=(),
        linux_personality_unsupported_reason="UNSUPPORTED (no riscv32 Linux personality)",
        actual_linux_kernel="vmlinuz-riscv32",
        actual_linux_cc=("riscv32-linux-gnu-gcc", "-O2", "-static", "-pthread"),
        actual_linux_cc_candidates=(
            "riscv32-linux-gnu-gcc", "riscv32-linux-gnu-gcc-13",
            "riscv32-linux-gnu-gcc-12",
        ),
        actual_linux_qemu_bin="qemu-system-riscv32",
        actual_linux_machine="virt",
        actual_linux_cpu="rv32",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 earlycon=sbi quiet rdinit=/init",
        native_qemu_bin="qemu-system-riscv32",
        native_machine="virt",
        comparison_os="linux",
        comparison_os_label="Linux RV32 (peer uses its own MMU, not Bharat's)",
        execution_profile="mix",
        board="qemu-virt-riscv32",
        peer_memory_model="linux-mmu",
        actual_linux_irq="PLIC + CLINT (QEMU virt)",
        actual_linux_firmware="OpenSBI (QEMU virt default dynamic firmware)",
    ),
    BenchConfig(
        config_id="riscv32-mpu",
        arch="riscv32",
        memory_model="mpu",
        cpus=4,
        native_target="riscv32_rtos_mpu_smp_bench",
        native_has_user=False,
        linux_personality_target=None,
        linux_personality_cc=(),
        linux_personality_unsupported_reason="UNSUPPORTED (no riscv32 MPU Linux personality)",
        actual_linux_kernel="vmlinuz-riscv32-mpu",
        actual_linux_cc=("riscv32-linux-gnu-gcc", "-O2", "-static", "-pthread"),
        actual_linux_qemu_bin="qemu-system-riscv32",
        actual_linux_machine="virt",
        actual_linux_cpu="rv32",
        actual_linux_memory="256M",
        actual_linux_append="console=ttyS0 quiet",
        native_qemu_bin="qemu-system-riscv32",
        native_machine="virt",
        comparison_os="rtos",
        comparison_os_label="RTOS (Zephyr / FreeRTOS / RTEMS)",
        execution_profile="rt",
        board="virt",
        peer_memory_model="rtos-native",
        actual_linux_irq="PLIC + CLINT (QEMU virt)",
        actual_linux_firmware="OpenSBI (QEMU virt default dynamic firmware)",
    ),
)

CONFIG_BY_ID = {cfg.config_id: cfg for cfg in CONFIGS}
CONFIG_IDS = [cfg.config_id for cfg in CONFIGS]
MEMORY_MODELS = ("mmu-full", "mmu-lite", "mpu")

# Preserved for backward compatibility with tools/bench/run_bench_diff.py and tests.
ARCHS = ["x86_64", "arm64", "arm32", "riscv64", "riscv32"]

NATIVE_TARGETS = {
    "x86_64": ("x86_64_desktop_smp_bench", True),
    "arm64": ("arm64_desktop_smp_bench", True),
    "arm32": ("arm32_mmu_lite_smp_bench", False),
    "riscv64": ("riscv64_desktop_smp_bench", True),
    "riscv32": ("riscv32_rtos_mpu_smp_bench", False),
}

LINUX_PERSONALITY_TARGETS = {
    "x86_64": "x86_64_desktop_headless_linux",
    "arm64": "arm64_desktop_headless_linux",
    "arm32": "arm32_edge_headless_linux",
    "riscv64": "riscv64_desktop_headless_linux",
    "riscv32": None,
}

ACTUAL_LINUX_SPECS = {
    cfg.arch: {
        "cc": list(cfg.actual_linux_cc),
        "qemu": [
            cfg.actual_linux_qemu_bin,
            "-machine", cfg.actual_linux_machine,
            *(["-cpu", cfg.actual_linux_cpu] if cfg.actual_linux_cpu else []),
            "-m", cfg.actual_linux_memory,
            "-smp", str(cfg.cpus),
            "-nographic",
            "-no-reboot",
        ],
        "append": cfg.actual_linux_append,
    }
    for cfg in CONFIGS
    if cfg.config_id in ("x86_64-mmu-full", "arm64-mmu-full", "riscv64-mmu-full", "arm32-mmu-lite")
}
ACTUAL_LINUX_SPECS["riscv32"] = None

# Native counterparts are analogous operations, not identical ABI/semantics.
NATIVE_COUNTERPARTS = {
    "syscall.getpid": "program_on_cpu0.syscall.at_home",
    "syscall.clock_gettime": "program_on_cpu0.clock.at_home",
    "thread_start_and_join": "program_on_cpu0.thread_start_and_join.same_cpu",
    "futex_round_trip": "program_on_cpu0.thread_round_trip.same_cpu",
    "fork_exec_exit_wait": "program_on_cpu0.program_start.until_reaped",
    "pipe_round_trip.programs": "program_on_cpu0.ipc_round_trip.at_home",
}

# Why there is no native number. Nothing that differs is measured in its place.
NATIVE_CANNOT = {
    "signal_to_itself": "unsupported: the native interface has no notification for a program",
    "signal_round_trip.programs": "unsupported: the native interface has no notification for a "
                                  "program",
    **dict.fromkeys(("fork_exit_wait.own_0", "fork_exit_wait.own_1mib",
                     "fork_exit_wait.own_1mib_written", "fork_exit_wait.own_16mib",
                     "fork_exit_wait.own_16mib_quarter_written",
                     "fork_exit_wait.own_16mib_written",
                     "fork_exit_wait.own_16mib_left_out",
                     "fork_exit_wait.own_16mib_at_once",
                     "fork_exit_wait.own_16mib_written_at_once"),
                    "unsupported: a native program does not copy itself"),
}

RTOS_NATIVE_COUNTERPARTS = {
    "yield": "kernel.yield",
    "thread_run.same_cpu": "kernel.thread_run.same_cpu",
    "thread_run.other_cpu": "kernel.thread_run.other_cpu",
    "thread_move.there_and_back": "kernel.thread_move.there_and_back",
    "thread_start_and_join": "program_on_cpu0.thread_start_and_join.same_cpu",
    "sem_round_trip": "program_on_cpu0.thread_round_trip.same_cpu",
    "ipc_round_trip": "program_on_cpu0.ipc_round_trip.at_home",
}


class BlockedError(RuntimeError):
    """Raised when a benchmark phase is blocked by a missing host tool, emulator, or kernel."""


class BlockedToolchainError(BlockedError):
    """Missing or incompatible compiler/emulator toolchain."""


class BlockedImageError(BlockedError):
    """Missing or invalid kernel/RTOS image."""


class BuildError(RuntimeError):
    """Compilation or image packaging failed."""


class BootError(RuntimeError):
    """Guest failed to reach or prove boot."""


class BootTimeoutError(TimeoutError):
    """Boot marker was not observed before the boot timeout."""


class BenchmarkTimeoutError(TimeoutError):
    """Benchmark completion marker was not observed before the benchmark timeout."""


class BenchmarkError(RuntimeError):
    """Benchmark completed without valid, complete metrics."""


def _percentile(sorted_values: list[float], pct: float) -> float:
    if not sorted_values:
        return 0.0
    if len(sorted_values) == 1:
        return sorted_values[0]
    rank = (pct / 100.0) * (len(sorted_values) - 1)
    lo = int(math.floor(rank))
    hi = min(lo + 1, len(sorted_values) - 1)
    frac = rank - lo
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * frac


def summarize_boot_metrics(boot_metrics: list[dict[str, float]]) -> tuple[dict[str, float], dict[str, dict]]:
    """Aggregate repeated boot metrics into median metrics and per-op distribution stats."""
    if not boot_metrics:
        return {}, {}
    ops = list(dict.fromkeys(op for boot in boot_metrics for op in boot))
    medians: dict[str, float] = {}
    stats: dict[str, dict] = {}
    for op in ops:
        vals = [boot[op] for boot in boot_metrics if op in boot]
        if not vals:
            continue
        ordered = sorted(vals)
        med = float(statistics.median(ordered))
        medians[op] = round(med, 4)
        stats[op] = {
            "boots": len(vals),
            "min": round(ordered[0], 4),
            "median": round(med, 4),
            "p95": round(_percentile(ordered, 95.0), 4),
            "p99": round(_percentile(ordered, 99.0), 4),
            "max": round(ordered[-1], 4),
            "per_boot": [round(v, 4) for v in vals],
        }
    return medians, stats


def parse_rtos_bench(text: str) -> dict[str, float]:
    """Parse standardized RTOS_BENCH: <op> <us> markers emitted by RTOS benchmark images."""
    results: dict[str, float] = {}
    for line in text.splitlines():
        if "RTOS_BENCH: FAILED" in line:
            raise ValueError(f"RTOS benchmark failed: {line.strip()}")
        m = RTOS_BENCH_RE.search(line)
        if m:
            results[m.group(1)] = float(m.group(2))
    if not results:
        raise ValueError("no RTOS_BENCH metrics found")
    return results


def parse_linux_bench(text: str) -> dict:
    results = {}
    for line in text.splitlines():
        if "LINUX_BENCH: FAILED" in line:
            raise ValueError(f"benchmark failed: {line.strip()}")
        m = LINUX_BENCH_RE.search(line)
        if m:
            results[m.group(1)] = float(m.group(2))
    if not results:
        raise ValueError("no LINUX_BENCH metrics found")
    return results


def parse_costs(text: str) -> dict:
    """Returns {operation: {cost: how often for each operation, or None if unknown}}."""
    costs = {}
    for match in filter(None, map(COST_RE.search, text.splitlines())):
        operations = int(match.group(2))
        counts = map(int, match.group(3).split())
        costs[match.group(1)] = {cost: None if count < 0 else count / operations
                                 for cost, count in zip(COSTS, counts)}
    return costs


def parse_tails(text: str) -> dict:
    """Returns {operation: how long single operations took, in µs}."""
    return {match.group(1): {"samples": int(match.group(2)), "p50": float(match.group(3)),
                             "p95": float(match.group(4)), "p99": float(match.group(5))}
            for match in filter(None, map(TAIL_RE.search, text.splitlines()))}


def parse_memory_kib(text: str) -> Optional[int]:
    """The most memory that the benchmark had: on Bharat-OS together with its copies, and on
    Linux the largest one of them."""
    found = [match.group(1) for match in map(MEMORY_RE.search, text.splitlines()) if match]
    return int(found[-1]) if found else None


def parse_linux_runtime(text: str) -> Optional[dict]:
    """Return runtime kernel/machine/online-CPU evidence printed by the benchmark binary."""
    match = None
    for line in text.splitlines():
        found = LINUX_SYS_RE.search(line)
        if found:
            match = found
    if not match:
        return None
    data = {
        "kernel": match.group(1),
        "machine": match.group(2),
        "cpus_online": int(match.group(3)),
        "batches": int(match.group(4)) if match.group(4) else None,
        "singles": int(match.group(5)) if match.group(5) else None,
        "slow_batch_ops": int(match.group(6)) if match.group(6) else None,
    }
    return data


def _expected_kernel_release(version: Optional[str]) -> Optional[str]:
    if not version:
        return None
    match = re.match(r"(\d+\.\d+\.\d+(?:-\d+)?)", str(version))
    return match.group(1) if match else None


def validate_linux_runtime(
    text: str,
    *,
    expected_cpus: Optional[int],
    expected_kernel_version: Optional[str] = None,
    enforce_cpus: bool = True,
    enforce_kernel: bool = True,
) -> dict:
    runtime = parse_linux_runtime(text)
    if runtime is None:
        raise BootError("missing LINUX_BENCH_SYS runtime evidence marker")
    if enforce_cpus and expected_cpus is not None and runtime["cpus_online"] != expected_cpus:
        raise BootError(
            f"runtime reports {runtime['cpus_online']} online CPUs, expected {expected_cpus}"
        )
    if enforce_kernel and expected_kernel_version:
        expected = _expected_kernel_release(expected_kernel_version)
        if not expected:
            raise BootError(f"cannot derive expected kernel release from {expected_kernel_version!r}")
        if not str(runtime["kernel"]).startswith(expected):
            raise BootError(
                f"runtime kernel {runtime['kernel']!r} does not match expected reference {expected!r}"
            )
    elif enforce_kernel and not expected_kernel_version:
        raise BootError("no reference kernel version to verify runtime kernel evidence")
    return runtime


def expected_linux_metrics(phase: str) -> tuple[str, ...]:
    if phase == "bharat-linux":
        return EXPECTED_LINUX_METRICS + BHARAT_ONLY_LINUX_METRICS
    return EXPECTED_LINUX_METRICS


def validate_linux_output(text: str, phase: str) -> dict:
    """Validate completion marker, failure markers and expected metric keys."""
    if "LINUX_BENCH: DONE" not in text:
        raise BenchmarkError("missing completion marker LINUX_BENCH: DONE")
    if "LINUX_BENCH: FAILED" in text:
        raise BenchmarkError("benchmark reported LINUX_BENCH: FAILED")
    try:
        metrics = parse_linux_bench(text)
    except ValueError as exc:
        raise BenchmarkError(str(exc)) from exc
    expected = set(expected_linux_metrics(phase))
    missing = sorted(expected - set(metrics))
    if missing:
        raise BenchmarkError(f"incomplete benchmark metrics; missing: {', '.join(missing)}")
    return metrics


def validate_rtos_output(text: str, kind: str) -> dict:
    if "RTOS_BENCH: DONE" not in text:
        raise BenchmarkError("missing completion marker RTOS_BENCH: DONE")
    try:
        metrics = parse_rtos_bench(text)
    except ValueError as exc:
        raise BenchmarkError(str(exc)) from exc
    missing = sorted(set(EXPECTED_RTOS_METRICS) - set(metrics))
    if missing:
        raise BenchmarkError(
            f"incomplete RTOS ({kind}) benchmark metrics; missing: {', '.join(missing)}"
        )
    return metrics


def markdown_escape(value) -> str:
    """Escape a value for a Markdown table cell, including pipes in diagnostics."""
    text = str(value).replace("\r\n", "\n").replace("\r", "\n")
    text = text.replace("\n", "<br>")
    text = text.replace("\\", "\\\\").replace("|", "\\|")
    return text


# Backward-compatible alias.
md_escape = markdown_escape


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> Optional[str]:
    try:
        digest = hashlib.sha256()
        with path.open("rb") as handle:
            for chunk in iter(lambda: handle.read(1024 * 1024), b""):
                digest.update(chunk)
        return digest.hexdigest()
    except OSError:
        return None


def _first_line(proc: subprocess.CompletedProcess) -> str:
    lines = (proc.stdout or proc.stderr or "").splitlines()
    return lines[0].strip() if lines else ""


_COMPILER_CACHE: dict[tuple, dict] = {}


def probe_compiler(
    candidates: tuple[str, ...] | list[str],
    *,
    arch: Optional[str] = None,
    require_no_vector: bool = False,
    cache: bool = True,
) -> dict:
    """Select the first compiler that has a static libc and is vector-compatible."""
    key = (tuple(candidates), arch, require_no_vector)
    if cache and key in _COMPILER_CACHE:
        return dict(_COMPILER_CACHE[key])
    errors: list[str] = []
    for name in candidates:
        path = shutil.which(name)
        if not path:
            errors.append(f"missing compiler '{name}'")
            continue
        macros = subprocess.run(
            [path, "-dM", "-E", "-x", "c", "/dev/null"],
            capture_output=True, text=True, check=False,
        )
        if macros.returncode != 0:
            errors.append(f"{name} cannot preprocess: {macros.stderr.strip()[:120]}")
            continue
        has_vector = "__riscv_vector" in macros.stdout
        if require_no_vector and has_vector:
            errors.append(
                f"{name} defines __riscv_vector: its compiler/static libc requires vector "
                "instructions not enabled by Bharat-OS; Ubuntu 24.04 provides a compatible "
                "non-vector riscv64-linux-gnu-gcc"
            )
            continue
        libc = subprocess.run(
            [path, "-print-file-name=libc.a"],
            capture_output=True, text=True, check=False,
        )
        libc_path = libc.stdout.strip()
        if libc.returncode != 0 or not libc_path or not os.path.isfile(libc_path):
            errors.append(f"{name} has no usable static C library (libc.a)")
            continue
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "probe.c"
            binary = Path(tmp) / "probe"
            source.write_text("int main(void){return 0;}\n", encoding="utf-8")
            link = subprocess.run(
                [path, "-static", "-pthread", str(source), "-o", str(binary)],
                capture_output=True, text=True, check=False,
            )
            if link.returncode != 0:
                errors.append(
                    f"{name} cannot link a static libc program: {link.stderr.strip()[:160]}"
                )
                continue
        version = _first_line(subprocess.run(
            [path, "--version"], capture_output=True, text=True, check=False
        ))
        target = _first_line(subprocess.run(
            [path, "-dumpmachine"], capture_output=True, text=True, check=False
        ))
        glibc_proc = subprocess.run(
            [path, "-E", "-dM", "-x", "c", "-"],
            input="#include <features.h>\n", capture_output=True, text=True, check=False,
        )
        glibc_major = re.search(r"#define __GLIBC__ (\d+)", glibc_proc.stdout)
        glibc_minor = re.search(r"#define __GLIBC_MINOR__ (\d+)", glibc_proc.stdout)
        libc_version = (
            f"glibc {glibc_major.group(1)}.{glibc_minor.group(1)}"
            if glibc_major and glibc_minor else "unknown"
        )
        result = {
            "name": name,
            "path": path,
            "version": version,
            "target": target,
            "libc_version": libc_version,
            "libc_static_path": libc_path,
            "static_link_verified": True,
            "defines_riscv_vector": has_vector,
        }
        if cache:
            _COMPILER_CACHE[key] = dict(result)
        return result
    raise BlockedToolchainError("; ".join(errors) or "no compiler candidates configured")


def check_linux_compiler_available(candidates: tuple[str, ...]) -> Optional[str]:
    try:
        return probe_compiler(candidates, cache=False)["path"]
    except BlockedToolchainError:
        return None


def classify_error(exc: Exception) -> str:
    if isinstance(exc, BlockedToolchainError):
        return BLOCKED_TOOLCHAIN
    if isinstance(exc, BlockedImageError):
        return BLOCKED_IMAGE
    if isinstance(exc, BootTimeoutError):
        return TIMEOUT
    if isinstance(exc, BenchmarkTimeoutError):
        return TIMEOUT
    if isinstance(exc, BuildError):
        return FAIL_BUILD
    if isinstance(exc, BootError):
        return FAIL_BOOT
    if isinstance(exc, BenchmarkError):
        return FAIL_BENCHMARK
    if isinstance(exc, BlockedError):
        text = str(exc).lower()
        if "kernel" in text or "image" in text:
            return BLOCKED_IMAGE
        return BLOCKED_TOOLCHAIN
    if isinstance(exc, subprocess.CalledProcessError):
        return FAIL_BUILD
    if isinstance(exc, ValueError):
        text = str(exc)
        if "did not finish within" in text or "timeout" in text.lower():
            return TIMEOUT
        if "BLOCKED" in text:
            return BLOCKED_TOOLCHAIN
        return FAIL_BENCHMARK
    return FAIL_BENCHMARK


def detect_qemu_version() -> str:
    for binary in (
        "qemu-system-x86_64",
        "qemu-system-aarch64",
        "qemu-system-riscv64",
        "qemu-system-arm",
        "qemu-system-riscv32",
    ):
        found = find_emulator(binary, None) or shutil.which(binary)
        if not found:
            continue
        try:
            proc = subprocess.run([found, "--version"], capture_output=True, text=True, check=False)
            line = _first_line(proc)
            if line:
                return line
        except OSError:
            continue
    return "QEMU (not found on PATH)"


def detect_emulator_version(cfg: BenchConfig) -> str:
    emulator = find_emulator(cfg.actual_linux_qemu_bin, cfg.actual_linux_machine)
    if not emulator:
        return "QEMU (not found on PATH)"
    try:
        proc = subprocess.run([emulator, "--version"], capture_output=True, text=True, check=False)
        return _first_line(proc) or "QEMU (version unknown)"
    except OSError:
        return "QEMU (version unknown)"


def load_target_yaml(target_name: Optional[str]) -> dict:
    if not target_name:
        return {}
    path = REPO / "delivery/targets/qemu" / f"{target_name}.yaml"
    try:
        return yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    except OSError:
        return {}


def _normalized_cpu(arch: str, cpu: Optional[str]) -> str:
    if cpu:
        return cpu
    return {"riscv64": "rv64", "riscv32": "rv32", "x86_64": "qemu64", "arm64": "cortex-a72"}.get(
        arch, "default"
    )


def hardware_alignment(cfg: BenchConfig) -> dict:
    """Compare native benchmark target run configuration with the actual peer QEMU run."""
    native = (load_target_yaml(cfg.native_target).get("run") or {})
    personality = (load_target_yaml(cfg.linux_personality_target).get("run") or {}) if cfg.linux_personality_target else {}
    native_machine = native.get("machine", cfg.native_machine)
    peer_machine = cfg.actual_linux_machine
    differences = []
    if str(native_machine) != str(peer_machine):
        differences.append(f"machine: native={native_machine} peer={peer_machine}")
    if _normalized_cpu(cfg.arch, native.get("cpu")) != _normalized_cpu(cfg.arch, cfg.actual_linux_cpu):
        differences.append(
            f"cpu: native={_normalized_cpu(cfg.arch, native.get('cpu'))} "
            f"peer={_normalized_cpu(cfg.arch, cfg.actual_linux_cpu)}"
        )
    if str(native.get("memory", "")) != str(cfg.actual_linux_memory):
        differences.append(f"memory: native={native.get('memory')} peer={cfg.actual_linux_memory}")
    if int(native.get("smp", cfg.cpus)) != int(cfg.cpus):
        differences.append(f"cpus: native={native.get('smp')} peer={cfg.cpus}")
    if cfg.linux_personality_target and personality:
        if str(personality.get("machine", native_machine)) != str(peer_machine):
            differences.append(
                f"personality machine: {personality.get('machine')} peer={peer_machine}"
            )
        if str(personality.get("memory", "")) != str(cfg.actual_linux_memory):
            differences.append(
                f"personality memory: {personality.get('memory')} peer={cfg.actual_linux_memory}"
            )
    if cfg.comparison_os == "rtos":
        alignment = "ALIGNED" if not differences else "DIFFERENT_HARDWARE"
    else:
        alignment = "ALIGNED" if not differences else "DIFFERENT_HARDWARE"
    return {
        "aligned": not differences,
        "classification": alignment,
        "differences": differences,
        "native": {
            "machine": native_machine,
            "cpu": _normalized_cpu(cfg.arch, native.get("cpu")),
            "memory": native.get("memory", cfg.actual_linux_memory),
            "cpus": int(native.get("smp", cfg.cpus)),
        },
        "personality": {
            "machine": personality.get("machine", native_machine) if personality else None,
            "cpu": _normalized_cpu(cfg.arch, personality.get("cpu", native.get("cpu"))) if personality else None,
            "memory": personality.get("memory", native.get("memory")) if personality else None,
            "cpus": int(personality.get("smp", cfg.cpus)) if personality else None,
        },
        "peer": {
            "machine": peer_machine,
            "cpu": _normalized_cpu(cfg.arch, cfg.actual_linux_cpu),
            "memory": cfg.actual_linux_memory,
            "cpus": int(cfg.cpus),
        },
        "memory_model_note": (
            "Peer OS uses its own memory model, not Bharat-OS "
            f"{cfg.memory_model}."
            if cfg.comparison_os == "linux" else
            "RTOS peer uses its own memory model/configuration."
        ),
        "native_semantics_note": "Native operations are analogous, not identical ABI/semantics.",
    }


def collect_phase_metadata(
    cfg: BenchConfig,
    phase: str,
    *,
    compiler: Optional[dict] = None,
    runtime: Optional[dict] = None,
    observed_cpus: Optional[int] = None,
    kernel_sha256: Optional[str] = None,
    kernel_format: Optional[str] = None,
    kernel_version_expected: Optional[str] = None,
    kernel_version_observed: Optional[str] = None,
    benchmark_sha256: Optional[str] = None,
    log_text: str = "",
    qemu_version: Optional[str] = None,
    firmware: Optional[str] = None,
) -> dict:
    """Record per-phase configuration and provenance metadata."""
    native_yaml = load_target_yaml(cfg.native_target)
    personality_yaml = load_target_yaml(cfg.linux_personality_target)
    native_run = native_yaml.get("run") or {}
    personality_run = personality_yaml.get("run") or {}
    if phase == "native":
        machine = native_run.get("machine", cfg.native_machine)
        cpu = _normalized_cpu(cfg.arch, native_run.get("cpu"))
        memory = str(native_run.get("memory", cfg.actual_linux_memory))
        irq = native_run.get("irq", f"per-target ({machine})")
        firmware_id = "none (QEMU direct kernel loader)"
        board = native_yaml.get("board", cfg.board)
        profile = native_yaml.get("execution_profile", cfg.execution_profile)
        os_release = "Bharat-OS Native"
        libc_version = "Bharat-OS native runtime (no Linux libc)"
        compiler_info = compiler or {
            "name": "bharat-os target build",
            "path": None,
            "version": None,
            "libc_version": None,
            "note": "native target toolchain is selected by tools/build.py",
        }
    elif phase == "bharat-linux":
        machine = personality_run.get("machine", cfg.native_machine)
        cpu = _normalized_cpu(cfg.arch, personality_run.get("cpu"))
        memory = str(personality_run.get("memory", cfg.actual_linux_memory))
        irq = f"per-target ({machine})"
        firmware_id = "none (QEMU direct kernel loader)"
        board = personality_yaml.get("board", cfg.board)
        profile = personality_yaml.get("execution_profile", cfg.execution_profile)
        os_release = (
            f"Bharat-OS Linux personality (runtime kernel={runtime.get('kernel')})"
            if runtime else "Bharat-OS Linux personality"
        )
        libc_version = compiler.get("libc_version") if compiler else None
        compiler_info = compiler
    else:
        machine = cfg.actual_linux_machine
        cpu = _normalized_cpu(cfg.arch, cfg.actual_linux_cpu)
        memory = cfg.actual_linux_memory
        irq = cfg.actual_linux_irq
        firmware_id = firmware or cfg.actual_linux_firmware
        if cfg.comparison_os != "rtos" and cfg.arch == "riscv64":
            opensbi = re.search(r"OpenSBI v[0-9A-Za-z._-]+", log_text)
            if opensbi:
                firmware_id = f"{opensbi.group(0)} (QEMU virt default dynamic firmware)"
        board = cfg.board
        profile = cfg.execution_profile
        os_release = (
            f"{cfg.comparison_os_label} (runtime kernel={runtime.get('kernel')})"
            if runtime else cfg.comparison_os_label
        )
        libc_version = compiler.get("libc_version") if compiler else None
        compiler_info = compiler
    return {
        "metadata_version": 1,
        "phase": phase,
        "architecture": cfg.arch,
        "memory_model": {
            "bharat": cfg.memory_model,
            "peer": cfg.peer_memory_model if phase != "bharat-linux" and phase != "native" else None,
            "note": (
                f"Peer Linux uses its own MMU/memory model, not Bharat-OS {cfg.memory_model}."
                if cfg.comparison_os == "linux" and phase == "actual-linux" else
                "Native operation mapping is analogous, not identical."
            ),
        },
        "execution_profile": profile,
        "board": board,
        "qemu_machine": machine,
        "cpu_model": cpu,
        "isa_extensions": (
            "see runtime log / QEMU cpu model" if phase != "native" else "target kernel build"
        ),
        "cpus_requested": int(cfg.cpus),
        "cpus_observed": observed_cpus,
        "guest_ram": memory,
        "interrupt_controller": irq,
        "firmware": firmware_id,
        "qemu_version": qemu_version or detect_emulator_version(cfg),
        "os_release": os_release,
        "compiler": compiler_info,
        "libc_version": libc_version,
        "kernel_sha256": kernel_sha256,
        "kernel_format": kernel_format,
        "kernel_version_expected": kernel_version_expected,
        "kernel_version_observed": kernel_version_observed,
        "benchmark_sha256": benchmark_sha256,
        "workload": dict(LINUX_BENCH_WORKLOAD),
        "configuration_alignment": hardware_alignment(cfg),
    }


def _stage(status: str, detail: str = "") -> dict:
    return {"status": status, "detail": detail}


def _stages(**kwargs) -> dict:
    names = ("image", "build", "boot", "benchmark")
    return {name: kwargs.get(name, _stage(NOT_RUN, "not reached")) for name in names}


def _all_stages(status: str, detail: str) -> dict:
    return {name: _stage(status, detail) for name in ("image", "build", "boot", "benchmark")}


def _write_log(logf, log_path: Path) -> str:
    logf.seek(0)
    text = logf.read()
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text(text, encoding="utf-8")
    return text


def run_qemu_capture(
    cmd: list[str],
    log_path: Path,
    *,
    timeout: int,
    boot_timeout: Optional[int] = None,
    boot_marker: Optional[str] = LINUX_BOOT_MARKER,
    done_marker: str = "LINUX_BENCH: DONE",
    boot_fail_markers: tuple[str, ...] = ("PANIC", "VM_CLIENT_FAILED"),
    benchmark_fail_markers: tuple[str, ...] = ("LINUX_BENCH: FAILED", "PANIC", "VM_CLIENT_FAILED"),
    cwd: Optional[Path] = None,
) -> dict:
    """Run QEMU and separate boot timeout from benchmark timeout."""
    boot_timeout = boot_timeout or timeout
    started = time.monotonic()
    boot_deadline = started + boot_timeout
    benchmark_deadline: Optional[float] = None
    booted_at: Optional[float] = None
    with tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace") as logf:
        p = subprocess.Popen(
            cmd, cwd=cwd or REPO, stdin=subprocess.DEVNULL, stdout=logf, stderr=subprocess.STDOUT
        )
        try:
            while True:
                logf.seek(0)
                text = logf.read()
                now = time.monotonic()
                if boot_marker is None and booted_at is None:
                    booted_at = now
                    benchmark_deadline = now + timeout
                elif boot_marker is not None and booted_at is None and boot_marker in text:
                    booted_at = now
                    benchmark_deadline = now + timeout
                if done_marker in text:
                    _write_log(logf, log_path)
                    return {
                        "text": text,
                        "boot_seconds": round((booted_at or started) - started, 3),
                        "benchmark_seconds": round(now - (booted_at or started), 3),
                        "completed": True,
                    }
                if booted_at is None:
                    hit = next((mark for mark in boot_fail_markers if mark in text), None)
                    if hit:
                        _write_log(logf, log_path)
                        raise BootError(f"guest reported {hit!r} before boot marker")
                    if p.poll() is not None:
                        logf.seek(0)
                        text = logf.read()
                        if done_marker in text:
                            _write_log(logf, log_path)
                            return {
                                "text": text,
                                "boot_seconds": round(now - started, 3),
                                "benchmark_seconds": 0.0,
                                "completed": True,
                            }
                        _write_log(logf, log_path)
                        raise BootError(
                            f"QEMU exited with code {p.returncode} before boot marker "
                            f"{boot_marker or done_marker!r} (see {log_path})"
                        )
                    if now > boot_deadline:
                        _write_log(logf, log_path)
                        raise BootTimeoutError(
                            f"boot timeout after {boot_timeout}s before marker "
                            f"{boot_marker or done_marker!r} (see {log_path})"
                        )
                else:
                    hit = next((mark for mark in benchmark_fail_markers if mark in text), None)
                    if hit:
                        _write_log(logf, log_path)
                        raise BenchmarkError(f"guest reported {hit!r} after boot (see {log_path})")
                    if p.poll() is not None:
                        logf.seek(0)
                        text = logf.read()
                        if done_marker in text:
                            _write_log(logf, log_path)
                            return {
                                "text": text,
                                "boot_seconds": round(booted_at - started, 3),
                                "benchmark_seconds": round(time.monotonic() - booted_at, 3),
                                "completed": True,
                            }
                        _write_log(logf, log_path)
                        raise BenchmarkError(
                            f"QEMU exited with code {p.returncode} after boot without "
                            f"completion marker {done_marker!r} (see {log_path})"
                        )
                    if benchmark_deadline is not None and now > benchmark_deadline:
                        _write_log(logf, log_path)
                        raise BenchmarkTimeoutError(
                            f"benchmark timeout after {timeout}s after boot (see {log_path})"
                        )
                time.sleep(0.25)
        finally:
            p.kill()
            p.wait()


def find_rtos_image(
    rtos_images_dir: Optional[Path],
    cfg: BenchConfig,
    rtos_kind: str = "auto",
) -> Optional[tuple[str, Path]]:
    """Locate an RTOS benchmark ELF image for an MPU target."""
    if not rtos_images_dir or not rtos_images_dir.is_dir():
        return None
    kinds = RTOS_KINDS if rtos_kind == "auto" else (rtos_kind,)
    for kind in kinds:
        for name in (
            f"{kind}-{cfg.config_id}.elf",
            f"{kind}-{cfg.arch}-mpu.elf",
            f"{kind}_{cfg.config_id}.elf",
        ):
            candidate = rtos_images_dir / name
            if candidate.is_file():
                return kind, candidate
    if rtos_kind == "auto":
        generic = rtos_images_dir / f"rtos-{cfg.config_id}.elf"
        if generic.is_file():
            return "rtos", generic
    return None


def build_rtos_qemu_cmd(
    cfg: BenchConfig,
    image: Path,
    emulator_path: str,
    windows: Optional[bool] = None,
) -> list[str]:
    """Build QEMU command to boot an RTOS ELF on the exact same machine/CPU/SMP as Bharat-OS."""
    if windows is None:
        windows = is_windows_host()
    cmd = [
        emulator_path,
        "-machine", cfg.actual_linux_machine,
    ]
    if cfg.actual_linux_cpu:
        cmd.extend(["-cpu", cfg.actual_linux_cpu])
    cmd.extend([
        "-m", cfg.actual_linux_memory,
        "-smp", str(cfg.cpus),
    ])
    if windows:
        cmd.extend(["-display", "none", "-serial", "stdio"])
    else:
        cmd.append("-nographic")
    cmd.extend([
        "-no-reboot",
        "-kernel", str(image),
        *cfg.actual_linux_extra_args,
    ])
    return cmd


def run_rtos_benchmark(
    cfg: BenchConfig,
    rtos_images_dir: Path,
    rtos_kind: str,
    timeout: int,
    log_path: Path,
    *,
    boot_timeout: Optional[int] = None,
    info: Optional[dict] = None,
) -> tuple[str, dict[str, float]]:
    info = info if info is not None else {}
    emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
    if not emulator:
        raise BlockedToolchainError(
            f"missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
        )
    found = find_rtos_image(rtos_images_dir, cfg, rtos_kind=rtos_kind)
    if found is None:
        expected = (
            f"{rtos_kind}-{cfg.config_id}.elf" if rtos_kind != "auto"
            else f"zephyr|freertos|rtems-{cfg.config_id}.elf"
        )
        raise BlockedImageError(
            f"missing RTOS benchmark image in {rtos_images_dir} (expected {expected})"
        )
    kind, image = found
    info.setdefault("stages", {})["image"] = _stage(
        PASS, f"{kind} image {image.name} sha256={sha256_file(image)}"
    )
    cmd = build_rtos_qemu_cmd(cfg, image, emulator)
    try:
        result = run_qemu_capture(
            cmd,
            log_path,
            timeout=timeout,
            boot_timeout=boot_timeout or timeout,
            boot_marker=None,
            done_marker="RTOS_BENCH: DONE",
            boot_fail_markers=(),
            benchmark_fail_markers=("RTOS_BENCH: FAILED",),
            cwd=REPO,
        )
    except BootError as exc:
        info.setdefault("stages", {})["boot"] = _stage(FAIL_BOOT, str(exc))
        raise
    except (BootTimeoutError, BenchmarkTimeoutError) as exc:
        info.setdefault("stages", {})["benchmark"] = _stage(TIMEOUT, str(exc))
        raise
    info.setdefault("stages", {})["build"] = _stage(NOT_RUN, "prebuilt RTOS image")
    info.setdefault("stages", {})["boot"] = _stage(PASS, "RTOS_BENCH output observed")
    text = result["text"]
    try:
        metrics = validate_rtos_output(text, kind)
    except BenchmarkError as exc:
        info["stages"]["benchmark"] = _stage(FAIL_BENCHMARK, str(exc))
        raise
    info["stages"]["benchmark"] = _stage(PASS, "completion marker and expected metrics present")
    info["log"] = str(log_path)
    info["timing"] = {
        "benchmark_seconds": result["benchmark_seconds"],
        "boot_timeout": boot_timeout or timeout,
        "benchmark_timeout": timeout,
    }
    info["runtime"] = {
        "rtos_kind": kind,
        "image_sha256": sha256_file(image),
        "metrics_count": len(metrics),
    }
    return kind, metrics


def configure_console_encoding() -> None:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass


def is_windows_host() -> bool:
    return sys.platform.startswith("win")


def build_actual_linux_qemu_cmd(
    cfg: BenchConfig,
    kernel: Path,
    initrd: Path,
    emulator_path: str,
    windows: Optional[bool] = None,
) -> list[str]:
    if windows is None:
        windows = is_windows_host()
    cmd = [
        emulator_path,
        "-machine", cfg.actual_linux_machine,
    ]
    if cfg.actual_linux_cpu:
        cmd.extend(["-cpu", cfg.actual_linux_cpu])
    cmd.extend([
        "-m", cfg.actual_linux_memory,
        "-smp", str(cfg.cpus),
    ])
    if windows:
        cmd.extend(["-display", "none", "-serial", "stdio"])
    else:
        cmd.append("-nographic")
    cmd.extend([
        "-no-reboot",
        "-kernel", str(kernel),
        "-initrd", str(initrd),
        "-append", cfg.actual_linux_append,
        *cfg.actual_linux_extra_args,
    ])
    return cmd


def select_configs(
    configs: Optional[list[str]] = None,
    archs: Optional[list[str]] = None,
    memory_models: Optional[list[str]] = None,
) -> list[BenchConfig]:
    selected = list(CONFIGS)
    if configs:
        wanted = set(configs)
        selected = [c for c in selected if c.config_id in wanted]
    if archs:
        wanted_archs = set(archs)
        selected = [c for c in selected if c.arch in wanted_archs]
    if memory_models:
        wanted_models = set(memory_models)
        selected = [c for c in selected if c.memory_model in wanted_models]
    return selected


def report_keys_for_display(report: dict) -> list[str]:
    """Return ordered column/section keys present in report (supports 7-config IDs and legacy arch keys)."""
    present = set()
    for section in ("bharat_native", "bharat_linux_personality", "actual_linux", "rtos_comparison"):
        present.update(report.get(section, {}).keys())
    ordered = [cid for cid in CONFIG_IDS if cid in present]
    for arch in ARCHS:
        if arch in present and arch not in ordered:
            ordered.append(arch)
    for key in sorted(present):
        if key not in ordered:
            ordered.append(key)
    return ordered or list(CONFIG_IDS)


def entry_from_log(log: Path, metrics: dict) -> dict:
    text = log.read_text(encoding="utf-8", errors="replace")
    return {"status": PASS, "metrics": metrics, "costs": parse_costs(text),
            "tails": parse_tails(text),
            "most_memory_kib": parse_memory_kib(text)}


def tail_table(native: dict, layer: dict, linux: dict, operations: list) -> list[str]:
    """How long single operations took, for all three systems"""
    parts = ("p50", "p95", "p99")
    lines = ["Single operations in µs, p50 / p95 / p99. Each time has one reading of the clock in it.",
             "", "| Operation | Native | Linux layer | Linux | Samples |", "|---|---:|---:|---:|---:|"]
    for operation in operations:
        own = native.get("tails", {}).get(NATIVE_COUNTERPARTS.get(operation))
        tails = [own and {"samples": own["samples"],
                          **{part: own[f"{part}_ns"] / 1000 for part in parts}},
                 *(system.get("tails", {}).get(operation) for system in (layer, linux))]
        if any(tails):
            lines.append(f"| `{operation}` | " + " | ".join(
                " / ".join(f"{tail[part]:.1f}" for part in parts) if tail else "-"
                for tail in tails) + " | "
                + " / ".join(str(tail["samples"]) if tail else "-" for tail in tails) + " |")
    return [*lines, ""] if len(lines) > 4 else []


def three_way_tables(report: dict) -> list[str]:
    """One table for each configuration: native Bharat-OS, its Linux layer, and Linux."""
    lines = ["## Native, Linux Layer and Linux Side by Side", "",
             "A native program starts another program where a Linux program forks, and sends a "
             "message to a service where it uses two pipes. The counts are for one operation. "
             "Linux does not tell a program about TLB flushes. Native mappings are analogous "
             "operations, not identical syscall semantics.", ""]
    for key in report_keys_for_display(report):
        native_entry = report.get("bharat_native", {}).get(key, {})
        native = native_entry.get("operations", {})
        layer = report.get("bharat_linux_personality", {}).get(key, {})
        linux = report.get("actual_linux", {}).get(key, {})
        operations = list(dict.fromkeys([*layer.get("metrics", {}), *linux.get("metrics", {})]))
        if not operations:
            continue
        lines += [f"### {key}", "",
                  "| Operation | Native (analogous, µs) | Linux layer (µs) | Linux (µs) | "
                  + " | ".join(f"{cost}, layer / Linux" for cost in COSTS) + " |",
                  "|---|" + "---:|\n" * 0 + "---:|" * (3 + len(COSTS))]
        for operation in operations:
            own = native.get(NATIVE_COUNTERPARTS.get(operation))
            cells = [f"{own['median_ns'] / 1000:.2f}" if own
                     else "unsupported" if operation in NATIVE_CANNOT else "-"]
            for system in (layer, linux):
                value = system.get("metrics", {}).get(operation)
                cells.append("-" if value is None else f"{value:.2f}")
            for cost in COSTS:
                counts = [system.get("costs", {}).get(operation, {}).get(cost)
                          for system in (layer, linux)]
                cells.append(" / ".join("-" if n is None else f"{n:.1f}" for n in counts))
            lines.append(f"| `{operation}` | " + " | ".join(cells) + " |")
        reasons = {}
        for operation in filter(NATIVE_CANNOT.get, operations):
            reasons.setdefault(NATIVE_CANNOT[operation], []).append(f"`{operation}`")
        lines += ["", *(f"- {', '.join(names)}: {reason}." for reason, names in reasons.items()),
                  "", *tail_table(native_entry, layer, linux, operations)]
        most = [system.get("most_memory_kib") for system in (layer, linux)]
        layer_kib, linux_kib = ("-" if kib is None else f"{kib} KiB" for kib in most)
        lines += ["", f"Most memory: {layer_kib} on the Linux layer for the benchmark and its "
                  f"copies together, {linux_kib} on Linux for the largest one of them.", ""]
    return lines


def rtos_comparison_tables(report: dict) -> list[str]:
    """Side-by-side tables for lower-hardware MPU configurations: Bharat-OS Native vs. RTOS."""
    rtos_section = report.get("rtos_comparison", {})
    rows_out: list[str] = []
    for key in report_keys_for_display(report):
        rtos_entry = rtos_section.get(key, {})
        rtos_metrics = rtos_entry.get("metrics", {})
        if not rtos_metrics:
            continue
        native = report.get("bharat_native", {}).get(key, {}).get("operations", {})
        kind = rtos_entry.get("rtos_kind", "RTOS")
        rows_out += [
            f"### {key} (Bharat-OS Native vs. {kind})",
            "",
            f"| Operation | Native (analogous, µs) | {markdown_escape(kind)} (µs) | Ratio ({markdown_escape(kind)} / Native) |",
            "|---|---:|---:|---:|",
        ]
        for op, rtos_us in rtos_metrics.items():
            native_key = RTOS_NATIVE_COUNTERPARTS.get(op)
            own = native.get(native_key) if native_key else None
            if own:
                native_us = own["median_ns"] / 1000.0
                ratio = f"{rtos_us / native_us:.2f}×" if native_us > 0 else "-"
                native_cell = f"{native_us:.2f}"
            else:
                native_cell = "-"
                ratio = "-"
            rows_out.append(f"| `{markdown_escape(op)}` | {native_cell} | {rtos_us:.2f} | {ratio} |")
        rows_out.append("")
    if not rows_out:
        return []
    return [
        "## Lower-Hardware MPU Comparison (Bharat-OS Native vs. RTOS)",
        "",
        "MPU targets (`arm32-mpu`, `riscv32-mpu`) target embedded/industrial controllers where "
        "RTOS platforms (Zephyr, FreeRTOS, RTEMS) are the relevant comparison peer rather than "
        "conventional MMU Linux. Native operations are analogous, not identical semantics.",
        "",
        *rows_out,
    ]


def _linux_personality_compiler_candidates(arch: str) -> tuple[str, ...]:
    for cfg in CONFIGS:
        if cfg.arch == arch and cfg.linux_personality_cc:
            return cfg.linux_personality_cc
    return ("gcc",)


def _actual_reference_spec(spec: Optional[dict]) -> Optional[dict]:
    return spec


def run_bharat_linux_personality(
    arch: str,
    target_name: str,
    timeout: int,
    log_path: Path,
    *,
    boot_timeout: Optional[int] = None,
    info: Optional[dict] = None,
    riscv64_toolchain: Optional[str] = None,
) -> dict:
    info = info if info is not None else {}
    stages = info.setdefault("stages", _stages())
    stages.setdefault("image", _stage(NOT_RUN, "kernel built from Bharat-OS source tree"))
    compiler_candidates = _linux_personality_compiler_candidates(arch)
    try:
        compiler = probe_compiler(
            compiler_candidates, arch=arch, require_no_vector=(arch == "riscv64")
        )
    except BlockedToolchainError as exc:
        stages["build"] = _stage(BLOCKED_TOOLCHAIN, str(exc))
        raise
    if arch == "riscv64":
        if riscv64_toolchain is None:
            try:
                riscv64_toolchain = resolve_compiler(compiler["path"])
                compiler["provenance"] = compiler_provenance(riscv64_toolchain)
            except ToolchainError as exc:
                stages["build"] = _stage(BLOCKED_TOOLCHAIN, str(exc))
                raise BlockedToolchainError(str(exc)) from exc
        info["toolchain"] = compiler_provenance(riscv64_toolchain)
    info["compiler"] = compiler
    stages["build"] = _stage(NOT_RUN, "building")

    src_yaml = REPO / "delivery/targets/qemu" / f"{target_name}.yaml"
    cfg_yaml = yaml.safe_load(src_yaml.read_text(encoding="utf-8"))
    cfg_yaml["name"] = f"{target_name}_bench"
    cmake_defs = cfg_yaml.setdefault("build", {}).setdefault("cmake_defs", {})
    cmake_defs["BHARAT_LINUX_BENCHMARK"] = "ON"
    cmake_defs["BHARAT_LINUX_PROGRAM_CC"] = compiler["path"]
    with tempfile.NamedTemporaryFile("w", suffix=".yaml", delete=False, encoding="utf-8") as tf:
        yaml.safe_dump(cfg_yaml, tf)
        tmp_yaml = Path(tf.name)
    try:
        for action in ("build", "package"):
            env = os.environ.copy()
            if riscv64_toolchain:
                env["BHARAT_RISCV64_LINUX_CC"] = riscv64_toolchain
            proc = subprocess.run(
                [sys.executable, "tools/build.py", action, "--target-yaml", str(tmp_yaml)],
                cwd=REPO, capture_output=True, text=True, check=False, env=env,
            )
            if proc.returncode != 0:
                tail = (proc.stderr or proc.stdout or "").strip().splitlines()[-8:]
                raise BuildError(
                    f"{arch} Bharat-OS Linux personality {action} failed (exit {proc.returncode}): "
                    + " | ".join(tail)
                )
        manifest = get_manifest_dir(resolve_yaml_target(tmp_yaml), REPO) / "run-manifest.json"
        manifest_data = load_run_manifest(manifest)
        cmd = build_qemu_command(manifest_data, "headless")
        artifacts = manifest_data.get("artifacts", {}) if isinstance(manifest_data, dict) else {}
        benchmark_sha = None
        for artifact_key in ("init_module", "boot_artifact"):
            artifact_path = artifacts.get(artifact_key)
            if artifact_path:
                candidate = Path(artifact_path)
                if not candidate.is_absolute():
                    candidate = manifest.parent / candidate
                benchmark_sha = sha256_file(candidate)
                if benchmark_sha:
                    break
    except subprocess.CalledProcessError as exc:
        stages["build"] = _stage(FAIL_BUILD, str(exc))
        raise BuildError(str(exc)) from exc
    except BuildError as exc:
        stages["build"] = _stage(FAIL_BUILD, str(exc))
        raise
    finally:
        tmp_yaml.unlink(missing_ok=True)
    stages["build"] = _stage(PASS, f"built with {compiler['name']} ({compiler['version']})")
    info["benchmark_sha256"] = benchmark_sha

    stages["boot"] = _stage(NOT_RUN, "starting QEMU")
    try:
        result = run_qemu_capture(
            cmd,
            log_path,
            timeout=timeout,
            boot_timeout=boot_timeout or timeout,
            boot_marker=LINUX_BOOT_MARKER,
            done_marker="LINUX_BENCH: DONE",
            boot_fail_markers=("PANIC", "VM_CLIENT_FAILED", "USER_INIT: FAILED"),
            benchmark_fail_markers=("LINUX_BENCH: FAILED", "PANIC", "VM_CLIENT_FAILED"),
            cwd=REPO,
        )
    except BootTimeoutError as exc:
        stages["boot"] = _stage(TIMEOUT, str(exc))
        raise
    except BootError as exc:
        stages["boot"] = _stage(FAIL_BOOT, str(exc))
        raise
    except BenchmarkTimeoutError as exc:
        stages["boot"] = _stage(PASS, "boot marker observed")
        stages["benchmark"] = _stage(TIMEOUT, str(exc))
        raise
    except BenchmarkError as exc:
        stages["boot"] = _stage(PASS, "boot marker observed")
        stages["benchmark"] = _stage(FAIL_BENCHMARK, str(exc))
        raise
    text = result["text"]
    stages["boot"] = _stage(PASS, "LINUX_BENCH_BOOT marker observed")
    try:
        runtime = validate_linux_runtime(
            text, expected_cpus=None, enforce_cpus=False, enforce_kernel=False
        )
        metrics = validate_linux_output(text, "bharat-linux")
    except (BootError, BenchmarkError) as exc:
        stages["benchmark"] = _stage(classify_error(exc), str(exc))
        raise
    stages["benchmark"] = _stage(PASS, "completion marker and expected metrics present")
    info["runtime"] = runtime
    info["observed_cpus"] = runtime["cpus_online"] if runtime["cpus_online"] > 0 else None
    info["timing"] = {
        "boot_seconds": result["boot_seconds"],
        "benchmark_seconds": result["benchmark_seconds"],
        "boot_timeout": boot_timeout or timeout,
        "benchmark_timeout": timeout,
    }
    info["log"] = str(log_path)
    return metrics


def find_precompiled_binary(precompiled_dir: Optional[Path], cfg: BenchConfig) -> Optional[Path]:
    if not precompiled_dir:
        return None
    for candidate_name in (
        f"linux_personality_bench-{cfg.config_id}",
        f"linux_personality_bench-{cfg.arch}",
        f"init-{cfg.config_id}",
        f"init-{cfg.arch}",
    ):
        candidate = precompiled_dir / candidate_name
        if candidate.is_file():
            return candidate
    return None


def load_reference_spec(path: Optional[Path]) -> Optional[dict]:
    if path is None:
        return None
    if not path.is_file():
        raise BlockedImageError(f"missing pinned reference kernel specification: {path}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise BlockedImageError(f"invalid pinned reference kernel specification {path}: {exc}") from exc
    if not isinstance(data, dict) or not isinstance(data.get("kernels", {}), dict):
        raise BlockedImageError(f"invalid pinned reference kernel specification {path}: missing kernels object")
    return data


def validate_pinned_kernel(
    spec: Optional[dict],
    arch: str,
    manifest_entry: Optional[dict],
) -> Optional[dict]:
    """Reject an unpinned or mismatched kernel instead of silently picking a new version."""
    if not spec:
        return None
    pin = spec.get("kernels", {}).get(arch)
    if not isinstance(pin, dict):
        raise BlockedImageError(f"pinned reference kernel specification has no {arch} entry")
    if not pin.get("version"):
        raise BlockedImageError(f"pinned reference kernel specification has no version for {arch}")
    if not isinstance(manifest_entry, dict):
        raise BlockedImageError(f"missing kernel manifest provenance for pinned {arch} kernel")
    status = str(manifest_entry.get("status", ""))
    if status != "OK":
        raise BlockedImageError(
            f"pinned {arch} kernel is not available: {status or 'no manifest status'}"
        )
    if manifest_entry.get("version") != pin["version"]:
        raise BlockedImageError(
            f"{arch} kernel version {manifest_entry.get('version')!r} does not match pinned "
            f"reference {pin['version']!r}; update the reference specification explicitly"
        )
    if pin.get("package") and manifest_entry.get("package") != pin["package"]:
        raise BlockedImageError(
            f"{arch} kernel package {manifest_entry.get('package')!r} does not match pinned "
            f"{pin['package']!r}"
        )
    if pin.get("sha256") and manifest_entry.get("sha256") != pin["sha256"]:
        raise BlockedImageError(
            f"{arch} kernel sha256 does not match pinned reference specification"
        )
    return pin


def run_actual_linux(
    cfg: BenchConfig,
    kernel_dir: Path,
    source: Path,
    timeout: int,
    log_path: Path,
    precompiled_dir: Optional[Path] = None,
    *,
    boot_timeout: Optional[int] = None,
    info: Optional[dict] = None,
    kernel_manifest_entry: Optional[dict] = None,
    reference_spec: Optional[dict] = None,
) -> dict:
    info = info if info is not None else {}
    stages = info.setdefault("stages", _stages())
    emulator = find_emulator(cfg.actual_linux_qemu_bin, cfg.actual_linux_machine)
    if not emulator:
        stages["image"] = _stage(BLOCKED_TOOLCHAIN, "missing emulator")
        stages["build"] = _stage(BLOCKED_TOOLCHAIN, "missing emulator")
        raise BlockedToolchainError(
            f"missing {cfg.actual_linux_qemu_bin} with machine '{cfg.actual_linux_machine}'"
        )

    kernel = kernel_dir / cfg.actual_linux_kernel
    if not kernel.is_file():
        stages["image"] = _stage(BLOCKED_IMAGE, f"missing Linux kernel: {kernel}")
        raise BlockedImageError(f"missing Linux kernel: {kernel}")
    try:
        kernel_data = kernel.read_bytes()
    except OSError as exc:
        stages["image"] = _stage(BLOCKED_IMAGE, str(exc))
        raise BlockedImageError(f"cannot read Linux kernel {kernel}: {exc}") from exc
    kind, detail = detect_image_kind(kernel_data, cfg.arch)
    if kind is None:
        message = (
            f"invalid kernel image format for {cfg.arch}: {detail}; "
            f"run tools/bench/prepare_linux_kernels.sh to produce a bootable image"
        )
        stages["image"] = _stage(BLOCKED_IMAGE, message)
        raise BlockedImageError(message)
    try:
        validate_pinned_kernel(reference_spec, cfg.arch, kernel_manifest_entry)
    except BlockedImageError as exc:
        stages["image"] = _stage(BLOCKED_IMAGE, str(exc))
        raise
    kernel_sha = sha256_file(kernel)
    stages["image"] = _stage(PASS, f"{kind}: {detail}")
    info["kernel_sha256"] = kernel_sha
    info["kernel_format"] = kind
    expected_kernel_version = None
    if isinstance(kernel_manifest_entry, dict):
        for key in ("version", "image_version"):
            value = kernel_manifest_entry.get(key)
            if value and value not in ("-", "local"):
                expected_kernel_version = value
                break
    info["kernel_version_expected"] = expected_kernel_version

    stages["build"] = _stage(NOT_RUN, "building benchmark init program")
    precompiled = find_precompiled_binary(precompiled_dir, cfg)
    with tempfile.TemporaryDirectory() as tmpdir:
        compiler = None
        if precompiled is not None:
            prog = precompiled
            benchmark_sha = sha256_file(prog)
            stages["build"] = _stage(PASS, f"precompiled binary {prog.name}")
        else:
            if not cfg.actual_linux_cc:
                stages["build"] = _stage(BLOCKED_TOOLCHAIN, "no Linux C compiler configured")
                raise BlockedToolchainError(f"no Linux C compiler configured for {cfg.config_id}")
            candidates = cfg.actual_linux_cc_candidates or (cfg.actual_linux_cc[0],)
            try:
                compiler = probe_compiler(
                    candidates, arch=cfg.arch, require_no_vector=(cfg.arch == "riscv64")
                )
            except BlockedToolchainError as exc:
                stages["build"] = _stage(BLOCKED_TOOLCHAIN, str(exc))
                raise
            info["compiler"] = compiler
            flags = list(cfg.actual_linux_cc[1:])
            prog = Path(tmpdir) / "init"
            proc = subprocess.run(
                [compiler["path"], *flags, str(source), "-o", str(prog)],
                capture_output=True, text=True, check=False,
            )
            if proc.returncode != 0:
                message = (
                    f"benchmark init build failed for {cfg.config_id} with {compiler['name']}: "
                    + (proc.stderr or proc.stdout or "").strip()[-400:]
                )
                stages["build"] = _stage(FAIL_BUILD, message)
                raise BuildError(message)
            benchmark_sha = sha256_file(prog)
            stages["build"] = _stage(
                PASS,
                f"compiled with {compiler['name']} ({compiler['version']}, {compiler['libc_version']})",
            )
        info["benchmark_sha256"] = benchmark_sha
        initrd = Path(tmpdir) / "initrd"
        initrd.write_bytes(cpio([
            ("dev", 0o40755, b"", 0, 0),
            ("dev/console", 0o20600, b"", 5, 1),
            ("init", 0o100755, prog.read_bytes(), 0, 0),
        ]))
        cmd = build_actual_linux_qemu_cmd(cfg, kernel, initrd, emulator)
        stages["boot"] = _stage(NOT_RUN, "starting QEMU")
        try:
            result = run_qemu_capture(
                cmd,
                log_path,
                timeout=timeout,
                boot_timeout=boot_timeout or timeout,
                boot_marker=LINUX_BOOT_MARKER,
                done_marker="LINUX_BENCH: DONE",
                boot_fail_markers=("PANIC", "Kernel panic", "VM_CLIENT_FAILED"),
                benchmark_fail_markers=("LINUX_BENCH: FAILED", "PANIC", "Kernel panic"),
                cwd=REPO,
            )
        except BootTimeoutError as exc:
            stages["boot"] = _stage(TIMEOUT, str(exc))
            raise
        except BootError as exc:
            stages["boot"] = _stage(FAIL_BOOT, str(exc))
            raise
        except BenchmarkTimeoutError as exc:
            stages["boot"] = _stage(PASS, "boot marker observed")
            stages["benchmark"] = _stage(TIMEOUT, str(exc))
            raise
        except BenchmarkError as exc:
            stages["boot"] = _stage(PASS, "boot marker observed")
            stages["benchmark"] = _stage(FAIL_BENCHMARK, str(exc))
            raise
        text = result["text"]
        stages["boot"] = _stage(PASS, "LINUX_BENCH_BOOT marker observed")
        try:
            runtime = validate_linux_runtime(
                text,
                expected_cpus=cfg.cpus,
                expected_kernel_version=expected_kernel_version,
                enforce_cpus=True,
                enforce_kernel=True,
            )
            metrics = validate_linux_output(text, "actual-linux")
        except BootError as exc:
            stages["boot"] = _stage(FAIL_BOOT, str(exc))
            raise
        except BenchmarkError as exc:
            stages["benchmark"] = _stage(FAIL_BENCHMARK, str(exc))
            raise
        stages["benchmark"] = _stage(PASS, "completion marker and expected metrics present")
        info["runtime"] = runtime
        info["observed_cpus"] = runtime["cpus_online"]
        info["timing"] = {
            "boot_seconds": result["boot_seconds"],
            "benchmark_seconds": result["benchmark_seconds"],
            "boot_timeout": boot_timeout or timeout,
            "benchmark_timeout": timeout,
        }
        info["log"] = str(log_path)
        return metrics


def _normalize_status(entry: dict) -> str:
    status = str(entry.get("status", NOT_RUN))
    if status in STATUS_CODES:
        return status
    upper = status.upper()
    if upper.startswith("UNSUPPORTED"):
        return UNSUPPORTED
    if upper.startswith("BLOCKED"):
        if "KERNEL" in upper or "IMAGE" in upper:
            return BLOCKED_IMAGE
        return BLOCKED_TOOLCHAIN
    if upper.startswith("FAIL_BUILD"):
        return FAIL_BUILD
    if upper.startswith("FAIL_BOOT"):
        return FAIL_BOOT
    if upper.startswith("FAIL"):
        return FAIL_BENCHMARK
    if upper.startswith("TIMEOUT"):
        return TIMEOUT
    if upper.startswith("NOT_RUN") or upper.startswith("SKIPPED"):
        return NOT_RUN
    if upper.startswith("PARTIAL"):
        return PARTIAL
    return status


def short_status(entry: dict) -> str:
    code = _normalize_status(entry)
    return SHORT_STATUS.get(code, markdown_escape(code))


SECTION_FOR_PHASE = {
    "native": "bharat_native",
    "bharat-linux": "bharat_linux_personality",
    "actual-linux": "actual_linux",
    "rtos": "rtos_comparison",
}
PHASE_FOR_SECTION = {value: key for key, value in SECTION_FOR_PHASE.items()}
REQUIRED_STAGES = {
    "native": ("build", "boot", "benchmark"),
    "bharat-linux": ("build", "boot", "benchmark"),
    "actual-linux": ("image", "build", "boot", "benchmark"),
    "rtos": ("image", "boot", "benchmark"),
}


def entry_has_complete_evidence(cfg: Optional[BenchConfig], phase: str, entry: dict) -> tuple[bool, str]:
    if _normalize_status(entry) != PASS:
        return False, f"status is {short_status(entry)}"
    stages = entry.get("stages")
    if isinstance(stages, dict):
        for required in REQUIRED_STAGES[phase]:
            stage = stages.get(required, {})
            if not isinstance(stage, dict) or stage.get("status") != PASS:
                return False, f"required {required} stage is not PASS"
    # Entries produced by older runners have no stages; do not treat them as PASS evidence.
    elif "metrics" not in entry and "operations" not in entry:
        return False, "missing stage and metric evidence"
    if phase in ("bharat-linux", "actual-linux"):
        metrics = entry.get("metrics")
        if not isinstance(metrics, dict) or not metrics:
            return False, "missing benchmark metrics"
        expected = set(expected_linux_metrics(phase))
        missing = sorted(expected - set(metrics))
        if missing:
            return False, f"missing expected metrics: {', '.join(missing)}"
    if phase == "native":
        if not entry.get("operations"):
            return False, "missing native operations"
    if phase == "rtos":
        if not entry.get("metrics"):
            return False, "missing RTOS metrics"
    if cfg is not None and phase == "actual-linux":
        runtime = entry.get("runtime")
        if not isinstance(runtime, dict):
            return False, "missing runtime evidence"
        if runtime.get("cpus_online") != cfg.cpus:
            return False, "runtime online CPU count mismatch"
        if not runtime.get("kernel"):
            return False, "missing runtime kernel version"
    return True, ""


def strict_failures(
    report: dict,
    phases: Optional[list[str]] = None,
    wanted_configs: Optional[list[str]] = None,
) -> list[dict]:
    """Return required comparisons that failed, timed out or lack required evidence."""
    if phases is None:
        phases = ["native", "bharat-linux", "actual-linux", "rtos"]
    wanted = wanted_configs or CONFIG_IDS
    failures: list[dict] = []
    for phase in phases:
        section = SECTION_FOR_PHASE.get(phase)
        if not section:
            continue
        entries = report.get(section, {}) if isinstance(report.get(section), dict) else {}
        for key in wanted:
            entry = entries.get(key)
            cfg = CONFIG_BY_ID.get(key)
            if not isinstance(entry, dict):
                failures.append({"phase": phase, "config": key, "status": NOT_RUN,
                                 "detail": "missing report entry"})
                continue
            code = _normalize_status(entry)
            if code == UNSUPPORTED:
                continue
            if code != PASS:
                failures.append({
                    "phase": phase, "config": key, "status": code,
                    "detail": str(entry.get("detail") or entry.get("status") or ""),
                })
                continue
            complete, reason = entry_has_complete_evidence(cfg, phase, entry)
            if not complete:
                failures.append({"phase": phase, "config": key, "status": PARTIAL,
                                 "detail": reason})
    return failures


def exit_code_for_mode(
    report: dict,
    *,
    strict: bool,
    phases: Optional[list[str]] = None,
    wanted_configs: Optional[list[str]] = None,
) -> int:
    if not strict:
        return 0
    return 1 if strict_failures(report, phases, wanted_configs) else 0


def _report_timestamp(data: dict) -> datetime.datetime:
    raw = data.get("generated_at")
    if not raw:
        raise ValueError("report is missing generated_at metadata")
    text = str(raw)
    if text.endswith("Z"):
        text = text[:-1] + "+00:00"
    try:
        stamp = datetime.datetime.fromisoformat(text)
    except ValueError as exc:
        raise ValueError(f"invalid generated_at timestamp {raw!r}") from exc
    if stamp.tzinfo is None:
        stamp = stamp.replace(tzinfo=datetime.timezone.utc)
    return stamp.astimezone(datetime.timezone.utc)


def merge_reports(
    report_paths: list[Path],
    *,
    expected_commit: Optional[str] = None,
    max_age_hours: float = 24.0,
    now: Optional[datetime.datetime] = None,
) -> dict:
    """Merge compatible per-config reports; reject duplicate, incompatible or stale evidence."""
    if not report_paths:
        raise ValueError("no report files to merge")
    merged: dict = {
        "schema_version": SCHEMA_VERSION,
        "bharat_native": {},
        "bharat_linux_personality": {},
        "actual_linux": {},
        "rtos_comparison": {},
        "kernel_manifest": {},
    }
    current = now or datetime.datetime.now(datetime.timezone.utc)
    if current.tzinfo is None:
        current = current.replace(tzinfo=datetime.timezone.utc)
    reference_signature: Optional[dict] = None
    latest_stamp: Optional[datetime.datetime] = None
    config_identity: dict[str, dict] = {}
    peer_identity: dict[str, Optional[str]] = {}
    seen_sources: dict[tuple[str, str], Path] = {}
    toolchain_versions: dict[tuple, str] = {}
    merged_toolchains: list[dict] = []

    for path in sorted(report_paths):
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            raise ValueError(f"cannot read report {path}: {exc}") from exc
        if not isinstance(data, dict):
            raise ValueError(f"report {path} is not a JSON object")
        for key in ("generated_at", "commit", "qemu"):
            if not data.get(key):
                raise ValueError(f"report {path} is missing required metadata field {key!r}")
        stamp = _report_timestamp(data)
        if max_age_hours is not None and max_age_hours >= 0:
            age_hours = (current - stamp).total_seconds() / 3600.0
            if age_hours > max_age_hours:
                raise ValueError(
                    f"stale report {path}: generated_at={data.get('generated_at')} is "
                    f"{age_hours:.2f}h old (max {max_age_hours}h)"
                )
        if expected_commit and str(data.get("commit")) != str(expected_commit):
            raise ValueError(
                f"incompatible report {path}: commit {data.get('commit')!r} does not match "
                f"expected commit {expected_commit!r}"
            )
        schema = data.get("schema_version")
        if schema is not None and int(schema) > SCHEMA_VERSION:
            raise ValueError(
                f"incompatible report {path}: schema version {schema} > {SCHEMA_VERSION}"
            )
        environment = data.get("environment")
        environment_core = None
        report_toolchains: list[dict] = []
        if isinstance(environment, dict):
            environment_core = {
                key: value for key, value in environment.items()
                if key not in ("toolchains", "reference_kernel_spec")
            }
            if isinstance(environment.get("toolchains"), list):
                report_toolchains = [t for t in environment["toolchains"] if isinstance(t, dict)]
        for toolchain in report_toolchains:
            tc_key = (toolchain.get("name"), toolchain.get("target"))
            version = str(toolchain.get("version"))
            if tc_key in toolchain_versions and toolchain_versions[tc_key] != version:
                raise ValueError(
                    f"incompatible report {path}: environment toolchain {tc_key[0]} "
                    f"version differs ({toolchain_versions[tc_key]!r} vs {version!r})"
                )
            toolchain_versions[tc_key] = version
            if not any(
                (existing.get("name"), existing.get("target")) == tc_key
                for existing in merged_toolchains
            ):
                merged_toolchains.append(dict(toolchain))
        signature = {
            "commit": str(data.get("commit")),
            "qemu": str(data.get("qemu")),
            "host": str(data.get("host", "")),
            "environment_core": environment_core,
            "reference_spec": data.get("reference_spec"),
        }
        if reference_signature is None:
            reference_signature = signature
            merged["commit"] = signature["commit"]
            merged["qemu"] = signature["qemu"]
            if signature["host"]:
                merged["host"] = signature["host"]
            if isinstance(environment, dict):
                merged_env = dict(environment)
                merged_env["toolchains"] = list(merged_toolchains)
                merged["environment"] = merged_env
            if signature["reference_spec"] is not None:
                merged["reference_spec"] = signature["reference_spec"]
        else:
            for field in ("commit", "qemu", "environment_core", "reference_spec"):
                if signature[field] != reference_signature[field]:
                    label = "environment" if field == "environment_core" else field
                    raise ValueError(
                        f"incompatible report {path}: {label} differs between reports "
                        f"({reference_signature[field]!r} vs {signature[field]!r})"
                    )
            if isinstance(merged.get("environment"), dict):
                merged["environment"]["toolchains"] = list(merged_toolchains)
        if latest_stamp is None or stamp > latest_stamp:
            latest_stamp = stamp

        manifest = data.get("kernel_manifest")
        if isinstance(manifest, dict):
            for arch_key, info in manifest.items():
                if not isinstance(info, dict):
                    continue
                previous = merged["kernel_manifest"].get(arch_key)
                if previous is not None:
                    for field in ("version", "sha256", "source_sha256", "format", "package"):
                        if previous.get(field) != info.get(field):
                            raise ValueError(
                                f"incompatible kernel provenance for {arch_key} in {path}: "
                                f"{field} differs ({previous.get(field)!r} vs {info.get(field)!r})"
                            )
                else:
                    merged["kernel_manifest"][arch_key] = dict(info)

        for section in ("bharat_native", "bharat_linux_personality", "actual_linux", "rtos_comparison"):
            entries = data.get(section, {})
            if not isinstance(entries, dict):
                continue
            for key, entry in entries.items():
                source_key = (section, key)
                if source_key in seen_sources:
                    raise ValueError(
                        f"duplicate evidence for {section}.{key}: present in "
                        f"{seen_sources[source_key]} and {path}"
                    )
                seen_sources[source_key] = path
                if isinstance(entry, dict):
                    status = entry.get("status")
                    if status is not None and _normalize_status(entry) not in STATUS_CODES:
                        raise ValueError(f"invalid status {status!r} for {section}.{key} in {path}")
                    metadata = entry.get("metadata")
                    if isinstance(metadata, dict):
                        identity = {
                            "architecture": metadata.get("architecture"),
                            "bharat_memory_model": (metadata.get("memory_model") or {}).get("bharat"),
                            "cpus_requested": metadata.get("cpus_requested"),
                        }
                        previous_identity = config_identity.get(key)
                        if previous_identity is None:
                            config_identity[key] = identity
                        elif previous_identity != identity:
                            raise ValueError(
                                f"incompatible configuration metadata for {key} in {path}: "
                                f"{previous_identity!r} vs {identity!r}"
                            )
                        if section in ("actual_linux", "rtos_comparison"):
                            peer_model = (metadata.get("memory_model") or {}).get("peer")
                            if key not in peer_identity:
                                peer_identity[key] = peer_model
                            elif peer_identity[key] != peer_model:
                                raise ValueError(
                                    f"incompatible peer memory model for {key} in {path}: "
                                    f"{peer_identity[key]!r} vs {peer_model!r}"
                                )
                merged[section][key] = entry
    if not merged["kernel_manifest"]:
        merged.pop("kernel_manifest", None)
    if latest_stamp is not None:
        merged["generated_at"] = latest_stamp.isoformat().replace("+00:00", "Z")
    return merged


def format_markdown(report: dict) -> str:
    keys = report_keys_for_display(report)
    lines = [
        "# Bharat-OS Native vs. Linux Personality vs. Actual Linux / RTOS (QEMU Comparison)",
        "",
        f"- **Host**: `{markdown_escape(report.get('host', 'unknown'))}` "
        f"(`{markdown_escape(report.get('qemu', 'QEMU'))}`, TCG emulation)",
        f"- **Commit**: `{markdown_escape(report.get('commit', 'unknown'))}`",
    ]
    if report.get("generated_at"):
        lines.append(f"- **Generated**: `{markdown_escape(report['generated_at'])}`")
    spec = report.get("reference_spec")
    if isinstance(spec, dict):
        env = spec.get("reference_environment", {})
        lines.append(
            "- **Pinned reference specification**: "
            + markdown_escape(
                f"Ubuntu {env.get('ubuntu', '?')}, QEMU {env.get('qemu', '?')}, "
                f"cross GCC {env.get('cross_gcc', '?')}, {env.get('cpus', '?')} CPUs"
            )
        )
    lines += [
        "- **Status vocabulary**: PASS, FAIL_BUILD, FAIL_BOOT, FAIL_BENCHMARK, TIMEOUT, "
        "BLOCKED_TOOLCHAIN, BLOCKED_IMAGE, UNSUPPORTED, NOT_RUN, PARTIAL.",
        "- **Memory model note**: standard Linux uses its own MMU/memory model. "
        "`mmu-lite` and `mpu` labels describe the Bharat-OS side only; the peer Linux "
        "column is not labelled as using Bharat's MMU-Lite.",
        "- **Note**: QEMU TCG translates instructions without hardware virtualization; compare "
        "relative ratios within the same architecture/memory-model column, not across different ISAs. "
        "Native operations are analogous mappings, not identical semantics.",
        "",
        *configuration_comparison_table(),
        *three_way_tables(report),
        *rtos_comparison_tables(report),
        "## Bharat-OS Native Kernel & Userland Syscalls (µs)",
        "",
    ]
    native_ops = [
        ("User: null syscall (`at_home`)", "program_on_cpu0.syscall.at_home"),
        ("User: clock_gettime (`at_home`)", "program_on_cpu0.clock.at_home"),
        ("User: capability call (`at_home`)", "program_on_cpu0.capability_call.at_home"),
        ("User: IPC round trip (`at_home`)", "program_on_cpu0.ipc_round_trip.at_home"),
        ("User: thread start+join (same CPU)", "program_on_cpu0.thread_start_and_join.same_cpu"),
        ("User: thread wake+wait (same CPU)", "program_on_cpu0.thread_round_trip.same_cpu"),
        ("Kernel: yield", "kernel.yield"),
        ("Kernel: thread_run (same CPU)", "kernel.thread_run.same_cpu"),
        ("Kernel: thread_run (other CPU)", "kernel.thread_run.other_cpu"),
        ("Kernel: thread_move (there & back)", "kernel.thread_move.there_and_back"),
        ("Kernel: cap_lookup", "kernel.cap_lookup"),
        ("Kernel: cap_share (same CPU)", "kernel.cap_share.same_cpu"),
        ("Kernel: cap_revoke (same CPU)", "kernel.cap_revoke.same_cpu"),
        ("Kernel: unmap_page_and_flush", "kernel.unmap_page_and_flush"),
    ]
    lines.append("| Operation (µs) | " + " | ".join(keys) + " |")
    lines.append("|---|" + "---:|\n" * 0 + "---:|" * len(keys))
    for label, op_key in native_ops:
        row = [label]
        for key in keys:
            entry = report.get("bharat_native", {}).get(key, {})
            ops = entry.get("operations", {})
            if op_key in ops:
                row.append(f"{ops[op_key]['median_ns'] / 1000.0:.2f}")
            elif _normalize_status(entry) == PASS:
                row.append("-")
            else:
                row.append(short_status(entry))
        lines.append("| " + " | ".join(row) + " |")

    has_rtos = bool(report.get("rtos_comparison"))
    lines += [
        "",
        "## Execution Status Matrix",
        "",
        "Short status codes only. Details and log paths are in Diagnostic Evidence below. "
        "`Bharat Memory Model` applies to Bharat-OS; Linux uses its own memory model.",
        "",
        "| Configuration | Arch | Bharat Memory Model | CPUs | Bharat-OS Native | "
        "Bharat-OS Linux Personality | Actual Linux (QEMU) |"
        + (" RTOS Peer (QEMU) |" if has_rtos else "")
        + " Peer Memory Model |",
        "|---|---|---|---:|---|---|---|---|" + ("---|" if has_rtos else "") + "---|",
    ]
    for key in keys:
        cfg = CONFIG_BY_ID.get(key)
        arch = cfg.arch if cfg else key
        mem_model = cfg.memory_model if cfg else "-"
        peer_model = cfg.peer_memory_model if cfg else "-"
        cpus = str(cfg.cpus) if cfg else "-"
        n_st = short_status(report.get("bharat_native", {}).get(key, {}))
        p_st = short_status(report.get("bharat_linux_personality", {}).get(key, {}))
        l_st = short_status(report.get("actual_linux", {}).get(key, {}))
        row_str = f"| `{key}` | `{arch}` | `{mem_model}` | {cpus} | {n_st} | {p_st} | {l_st} |"
        if has_rtos:
            r_st = short_status(report.get("rtos_comparison", {}).get(key, {}))
            row_str += f" {r_st} |"
        row_str += f" `{peer_model}` |"
        lines.append(row_str)

    lines += ["", "## Diagnostic Evidence", "",
              "| Configuration | Phase | Status | Detail | Log |",
              "|---|---|---|---|---|"]
    any_diag = False
    for section, phase in PHASE_FOR_SECTION.items():
        entries = report.get(section, {})
        if not isinstance(entries, dict):
            continue
        for key in keys:
            entry = entries.get(key)
            if not isinstance(entry, dict):
                continue
            any_diag = True
            status = short_status(entry)
            full_status = _normalize_status(entry)
            detail = entry.get("detail")
            if not detail:
                stages = entry.get("stages")
                if isinstance(stages, dict):
                    details = [
                        f"{name}:{markdown_escape((stage or {}).get('status', ''))}"
                        + (f" ({markdown_escape((stage or {}).get('detail', ''))})"
                           if (stage or {}).get("detail") else "")
                        for name, stage in stages.items()
                        if isinstance(stage, dict)
                    ]
                    detail = "; ".join(details)
                else:
                    detail = str(entry.get("status", ""))
            log_ref = entry.get("log") or ""
            log_cell = f"[{markdown_escape(Path(str(log_ref)).name)}]({markdown_escape(str(log_ref))})" if log_ref else "-"
            lines.append(
                f"| `{markdown_escape(key)}` | {markdown_escape(phase)} | {status} "
                f"({markdown_escape(full_status)}) | {markdown_escape(detail or '-')} | {log_cell} |"
            )
    if not any_diag:
        lines.append("| - | - | NOT_RUN | no entries | - |")

    kernel_manifest = report.get("kernel_manifest")
    if isinstance(kernel_manifest, dict) and kernel_manifest:
        lines += [
            "",
            "## Linux Kernel Provenance",
            "",
            "| Arch | Kernel File | Package / Version | Format | SHA256 | Status |",
            "|---|---|---|---|---|---|",
        ]
        for arch_key in sorted(kernel_manifest):
            info = kernel_manifest[arch_key]
            if not isinstance(info, dict):
                continue
            lines.append(
                f"| `{markdown_escape(arch_key)}` | `{markdown_escape(info.get('kernel_file', '-'))}` | "
                f"`{markdown_escape(info.get('package', '-'))}` "
                f"(`{markdown_escape(info.get('version', '-'))}`) | "
                f"`{markdown_escape(info.get('format', '-'))}` | "
                f"`{markdown_escape(info.get('sha256', '-'))}` | "
                f"{markdown_escape(info.get('status', '-'))} |"
            )
    toolchain_rows = []
    for key in keys:
        for label, entry_name in (
            ("Bharat Linux", "bharat_linux_personality"),
            ("Actual Linux", "actual_linux"),
        ):
            entry = report.get(entry_name, {}).get(key)
            toolchain = entry.get("toolchain") if isinstance(entry, dict) else None
            if isinstance(toolchain, dict) and toolchain and not toolchain.get("status"):
                toolchain_rows.append(
                    f"| `{markdown_escape(key)}` | {label} | "
                    f"`{markdown_escape(toolchain.get('compiler', '-'))}` | "
                    f"`{markdown_escape(toolchain.get('version', '-'))}` | "
                    f"`{markdown_escape(toolchain.get('target', '-'))}` | "
                    f"`{markdown_escape(toolchain.get('isa', '-'))}` / `{markdown_escape(toolchain.get('abi', '-'))}` | "
                    f"`{markdown_escape(toolchain.get('libc', '-'))}` |"
                )
    if toolchain_rows:
        lines += [
            "",
            "## RISC-V Linux Toolchain Provenance",
            "",
            "| Configuration | Measurement | Compiler | Version | Target | ISA / ABI | Libc |",
            "|---|---|---|---|---|---|---|",
            *toolchain_rows,
        ]
    lines.append("")
    return "\n".join(lines)


def configuration_comparison_table() -> list[str]:
    lines = [
        "## Corrected Configuration Comparison",
        "",
        "| Config | Profile | Bharat Memory Model | Peer Memory Model | Board | "
        "Native QEMU machine / CPU / RAM / CPUs | Linux personality machine / CPU / RAM / CPUs | "
        "Actual peer machine / CPU / RAM / CPUs | Hardware alignment |",
        "|---|---|---|---|---|---|---|---|---|",
    ]
    for cfg in CONFIGS:
        native = hardware_alignment(cfg)
        n = native["native"]
        p = native["personality"]
        peer = native["peer"]
        p_cell = (
            f"{p['machine']} / {p['cpu']} / {p['memory']} / {p['cpus']}"
            if p and p.get("machine") else "not configured"
        )
        lines.append(
            f"| `{cfg.config_id}` | {markdown_escape(cfg.execution_profile)} | "
            f"`{markdown_escape(cfg.memory_model)}` | `{markdown_escape(cfg.peer_memory_model)}` | "
            f"`{markdown_escape(cfg.board)}` | "
            f"`{markdown_escape(n['machine'])} / {markdown_escape(n['cpu'])} / "
            f"{markdown_escape(n['memory'])} / {n['cpus']}` | "
            f"`{markdown_escape(p_cell)}` | "
            f"`{markdown_escape(peer['machine'])} / {markdown_escape(peer['cpu'])} / "
            f"{markdown_escape(peer['memory'])} / {peer['cpus']}` | "
            f"{native['classification']}"
            + (f" ({markdown_escape('; '.join(native['differences']))})"
               if native["differences"] else "")
            + " |"
        )
    lines += [
        "",
        "Linux peer columns use Linux's own MMU/memory model, never Bharat-OS MMU-Lite.",
        "Native operations are analogous rather than identical semantics.",
        "",
    ]
    return lines


def print_config_matrix(configs: list[BenchConfig]) -> None:
    print(f"{'CONFIG':<18} {'ARCH':<8} {'BHARAT MMU':<10} {'CPUS':<5} {'PEER OS':<10} {'NATIVE TARGET':<28} {'LINUX PERSONALITY':<30} {'LINUX KERNEL'}")
    print("-" * 134)
    for cfg in configs:
        lp = cfg.linux_personality_target or "UNSUPPORTED"
        lk = cfg.actual_linux_kernel if cfg.comparison_os == "linux" else "RTOS (no MMU Linux)"
        print(
            f"{cfg.config_id:<18} {cfg.arch:<8} {cfg.memory_model:<10} {cfg.cpus:<5} "
            f"{cfg.comparison_os:<10} {cfg.native_target:<28} {lp:<30} {lk}"
        )


def _record_failure_entry(
    base: dict,
    exc: Exception,
    info: Optional[dict],
    cfg: BenchConfig,
    phase: str,
    *,
    partial: bool = False,
) -> dict:
    code = classify_error(exc)
    info = info or {}
    stages = info.get("stages") if isinstance(info.get("stages"), dict) else {}
    stages = {name: dict(stage) for name, stage in stages.items()}
    for name in ("image", "build", "boot", "benchmark"):
        stages.setdefault(name, _stage(NOT_RUN, "not reached"))
    if partial:
        status = PARTIAL
    elif isinstance(exc, BootTimeoutError):
        status = TIMEOUT
        stages["boot"] = _stage(TIMEOUT, str(exc))
    elif isinstance(exc, BenchmarkTimeoutError):
        status = TIMEOUT
        stages.setdefault("boot", _stage(PASS, "boot marker observed"))
        stages["benchmark"] = _stage(TIMEOUT, str(exc))
    else:
        status = code
        # Mark the earliest non-terminal stage with the classification.
        placed = False
        for name in ("image", "build", "boot", "benchmark"):
            if stages[name].get("status") in (NOT_RUN, "RUNNING", "building", "starting QEMU"):
                stages[name] = _stage(code, str(exc))
                placed = True
                break
        if not placed:
            stages["benchmark"] = _stage(code, str(exc))
    runtime = info.get("runtime") if isinstance(info.get("runtime"), dict) else None
    compiler = info.get("compiler") if isinstance(info.get("compiler"), dict) else None
    entry = {
        **base,
        "status": status,
        "detail": str(exc),
        "stages": stages,
        "metadata": collect_phase_metadata(
            cfg, phase,
            compiler=compiler,
            runtime=runtime,
            observed_cpus=info.get("observed_cpus"),
            kernel_sha256=info.get("kernel_sha256"),
            kernel_format=info.get("kernel_format"),
            kernel_version_expected=info.get("kernel_version_expected"),
            kernel_version_observed=runtime.get("kernel") if runtime else None,
            benchmark_sha256=info.get("benchmark_sha256"),
            log_text=(Path(info["log"]).read_text(encoding="utf-8", errors="replace")
                      if info.get("log") and Path(info["log"]).is_file() else ""),
        ),
    }
    if info.get("log"):
        entry["log"] = str(info["log"])
    if info.get("timing"):
        entry["timing"] = info["timing"]
    if runtime:
        entry["runtime"] = runtime
    if info.get("toolchain"):
        entry["toolchain"] = info["toolchain"]
    return entry


def _metadata_from_info(
    cfg: BenchConfig,
    phase: str,
    info: dict,
    log_path: Optional[Path] = None,
    observed_cpus: Optional[int] = None,
) -> dict:
    runtime = info.get("runtime") if isinstance(info.get("runtime"), dict) else {}
    log_text = ""
    if log_path and log_path.is_file():
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
    return collect_phase_metadata(
        cfg, phase,
        compiler=info.get("compiler"),
        runtime=runtime,
        observed_cpus=observed_cpus if observed_cpus is not None else info.get("observed_cpus"),
        kernel_sha256=info.get("kernel_sha256"),
        kernel_format=info.get("kernel_format"),
        kernel_version_expected=info.get("kernel_version_expected"),
        kernel_version_observed=runtime.get("kernel") if runtime else None,
        benchmark_sha256=info.get("benchmark_sha256"),
        log_text=log_text,
    )


def main() -> int:
    configure_console_encoding()
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--kernels-dir", type=Path, default=REPO / "build/linux-kernels",
                        help="directory containing vmlinuz-<arch>[-mpu] Linux kernels")
    parser.add_argument("--precompiled-dir", type=Path, default=None,
                        help="optional directory containing prebuilt linux_personality_bench-<arch> static ELFs "
                             "(useful on Windows without native Linux cross-compilers)")
    parser.add_argument("--rtos-images-dir", type=Path, default=REPO / "build/rtos-images",
                        help="directory containing RTOS benchmark ELFs for MPU targets "
                             "(e.g. zephyr-arm32-mpu.elf, freertos-riscv32-mpu.elf)")
    parser.add_argument("--rtos-kind", choices=["auto", *RTOS_KINDS], default="auto",
                        help="preferred RTOS peer for MPU targets (default: auto)")
    parser.add_argument("--merge-dir", type=Path, default=None,
                        help="directory containing per-config arch_comparison.json files to merge "
                             "(used with --phase report in CI)")
    parser.add_argument("--output-dir", type=Path, default=REPO / "build/bench-results")
    parser.add_argument("--boots", type=int, default=1)
    parser.add_argument("--timeout", type=int, default=120,
                        help="benchmark execution timeout per boot, in seconds")
    parser.add_argument("--boot-timeout", type=int, default=None,
                        help="boot timeout before the benchmark start marker, in seconds "
                             "(default: min(120, --timeout))")
    parser.add_argument("--kernel-spec", type=Path, default=None,
                        help="pinned reference kernel specification JSON")
    parser.add_argument("--max-report-age-hours", type=float, default=24.0,
                        help="reject merged reports older than this; negative disables freshness check")
    parser.add_argument("--expected-commit", default=None,
                        help="expected commit for merged reports (default: current git HEAD)")
    mode_group = parser.add_mutually_exclusive_group()
    mode_group.add_argument("--report-only", action="store_true",
                            help="write reports and logs, always return zero (default)")
    mode_group.add_argument("--strict", action="store_true",
                            help="return non-zero if a required comparison fails, times out or lacks evidence")
    parser.add_argument("--check-phase", action="append",
                        choices=["native", "bharat-linux", "actual-linux", "rtos"],
                        help="in --phase report with --strict, phase(s) to require in the merged report")
    parser.add_argument("--phase", choices=["all", "native", "bharat-linux", "actual-linux", "rtos", "report"],
                        default="all")
    parser.add_argument("--config", action="append", choices=CONFIG_IDS,
                        help="specific architecture+memory-model config (repeatable); all 7 if omitted")
    parser.add_argument("--arch", action="append", choices=ARCHS,
                        help="filter by architecture (repeatable; e.g. --arch arm32 runs both mmu-lite and mpu)")
    parser.add_argument("--memory-model", action="append", choices=MEMORY_MODELS,
                        help="filter by memory protection model (repeatable: mmu-full, mmu-lite, mpu)")
    parser.add_argument("--list", action="store_true",
                        help="print the comparison matrix and exit")
    args = parser.parse_args()

    if args.boots <= 0 or args.timeout <= 0 or (args.boot_timeout is not None and args.boot_timeout <= 0):
        parser.error("--boots, --timeout and --boot-timeout must be positive")
    boot_timeout = args.boot_timeout if args.boot_timeout is not None else min(120, args.timeout)
    strict_mode = bool(args.strict)

    wanted_configs = select_configs(args.config, args.arch, args.memory_model)
    if args.list:
        print_config_matrix(wanted_configs)
        return 0
    if not wanted_configs:
        parser.error("no benchmark configurations matched the given --config/--arch/--memory-model filters")

    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source = REPO / "quality/benchmarks/linux/linux_personality_bench.c"
    json_path = out / "arch_comparison.json"
    md_path = out / "arch_comparison.md"

    reference_spec = None
    if args.kernel_spec is not None:
        try:
            reference_spec = load_reference_spec(args.kernel_spec)
        except BlockedImageError as exc:
            print(f"ERROR: {exc}", file=sys.stderr)
            return 2

    if args.merge_dir is not None:
        report_files = sorted(args.merge_dir.rglob("arch_comparison.json"))
        if not report_files:
            print(f"ERROR: no arch_comparison.json files found under {args.merge_dir}", file=sys.stderr)
            return 2
        expected_commit = args.expected_commit
        if expected_commit is None:
            try:
                expected_commit = subprocess.run(
                    ["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True,
                    text=True, check=False,
                ).stdout.strip() or None
            except OSError:
                expected_commit = None
        try:
            report = merge_reports(
                report_files,
                expected_commit=expected_commit,
                max_age_hours=args.max_report_age_hours,
            )
        except ValueError as exc:
            print(f"ERROR: cannot merge reports: {exc}", file=sys.stderr)
            return 2
    elif json_path.exists():
        try:
            report = json.loads(json_path.read_text(encoding="utf-8"))
        except ValueError:
            report = {}
    else:
        report = {}

    for section in ("bharat_native", "bharat_linux_personality", "actual_linux", "rtos_comparison"):
        if not isinstance(report.get(section), dict):
            report[section] = {}

    manifest_default = args.kernels_dir / "manifest.json"
    manifest_data: dict = {}
    if manifest_default.is_file():
        try:
            loaded_manifest = json.loads(manifest_default.read_text(encoding="utf-8"))
            if isinstance(loaded_manifest, dict):
                manifest_data = loaded_manifest
                report.setdefault("kernel_manifest", {}).update(loaded_manifest)
        except (OSError, ValueError):
            manifest_data = {}

    report["schema_version"] = SCHEMA_VERSION
    report["generated_at"] = datetime.datetime.now(datetime.timezone.utc).isoformat().replace("+00:00", "Z")
    commit = subprocess.run(
        ["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True, text=True, check=False
    ).stdout.strip()
    report["commit"] = report.get("commit") or commit or "unknown"
    report["host"] = report.get("host") or f"{platform.system()} {platform.machine()}"
    report["qemu"] = report.get("qemu") or detect_qemu_version()
    if reference_spec is not None:
        report["reference_spec"] = reference_spec
    environment = report.setdefault("environment", {})
    if isinstance(environment, dict):
        toolchains = environment.setdefault("toolchains", [])
        if not isinstance(toolchains, list):
            toolchains = environment["toolchains"] = []

    if args.phase == "all":
        phases_requested = ["native", "bharat-linux", "actual-linux", "rtos"]
    elif args.phase == "report":
        phases_requested = args.check_phase or ["native", "bharat-linux", "actual-linux", "rtos"]
    else:
        phases_requested = [args.phase]

    if args.phase in ("all", "native"):
        bharat_native = report["bharat_native"]
        for cfg in wanted_configs:
            key = cfg.config_id
            base = {"target": cfg.native_target, "arch": cfg.arch,
                    "memory_model": cfg.memory_model, "cpus": cfg.cpus}
            print(f"[Native] Running {key} ({cfg.native_target}, {cfg.cpus} CPUs, {args.boots} boot(s))...", flush=True)
            emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
            if not emulator:
                exc = BlockedToolchainError(
                    f"missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
                )
                print(f"[Native] {key} {BLOCKED_TOOLCHAIN}: {exc}", file=sys.stderr)
                bharat_native[key] = _record_failure_entry(base, exc, None, cfg, "native")
                continue
            info: dict = {"stages": _stages(image=_stage(NOT_RUN, "native kernel built from source tree"))}
            try:
                res = run_smp_target(cfg.native_target, [cfg.cpus], args.boots, args.timeout, out)
                operations = res[0]["operations"]
                missing = [m for m in REQUIRED_NATIVE_METRICS if m not in operations]
                if cfg.native_has_user:
                    missing += [m for m in REQUIRED_NATIVE_PROGRAM_METRICS if m not in operations]
                if missing:
                    raise BenchmarkError(f"incomplete native metrics; missing: {', '.join(missing)}")
                log_candidate = out / f"{cfg.native_target}-{cfg.cpus}cpu-{args.boots - 1}.log"
                observed = None
                if log_candidate.is_file():
                    log_lines = log_candidate.read_text(encoding="utf-8", errors="replace").splitlines()
                    observed = online_cpus_from_log(log_lines)
                info["stages"] = _stages(
                    image=_stage(NOT_RUN, "native kernel built from source tree"),
                    build=_stage(PASS, "native benchmark target built"),
                    boot=_stage(PASS, f"{args.boots}/{args.boots} boots reached completion"),
                    benchmark=_stage(PASS, "completion markers and required metrics present"),
                )
                info["observed_cpus"] = observed
                info["log"] = str(log_candidate) if log_candidate.is_file() else None
                entry = {
                    **base,
                    "status": PASS,
                    "detail": "",
                    "boots": args.boots,
                    "operations": operations,
                    "tails": res[0].get("tails", {}),
                    "sizes": res[0].get("sizes", {}),
                    "stages": info["stages"],
                    "metadata": _metadata_from_info(cfg, "native", info, log_candidate if log_candidate.is_file() else None, observed),
                }
                if info.get("log"):
                    entry["log"] = info["log"]
                bharat_native[key] = entry
            except Exception as exc:
                print(f"[Native] {key} {classify_error(exc)}: {exc}", file=sys.stderr)
                bharat_native[key] = _record_failure_entry(base, exc, info, cfg, "native")
        report["bharat_native"] = bharat_native

    if args.phase in ("all", "bharat-linux"):
        bharat_linux = report["bharat_linux_personality"]
        for cfg in wanted_configs:
            key = cfg.config_id
            base = {"target": cfg.linux_personality_target, "arch": cfg.arch,
                    "memory_model": cfg.memory_model, "cpus": cfg.cpus}
            if cfg.linux_personality_target is None:
                reason = cfg.linux_personality_unsupported_reason or "UNSUPPORTED"
                fields = {
                    "arch": cfg.arch, "memory_model": cfg.memory_model, "cpus": cfg.cpus,
                    "status": UNSUPPORTED, "detail": reason,
                    "stages": _all_stages(UNSUPPORTED, reason),
                    "metadata": collect_phase_metadata(cfg, "bharat-linux"),
                }
                bharat_linux[key] = fields
                continue
            print(f"[Bharat-Linux] Running {key} ({cfg.linux_personality_target}, {args.boots} boot(s))...", flush=True)
            emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
            if not emulator:
                exc = BlockedToolchainError(
                    f"missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
                )
                print(f"[Bharat-Linux] {key} {BLOCKED_TOOLCHAIN}: {exc}", file=sys.stderr)
                bharat_linux[key] = _record_failure_entry(base, exc, None, cfg, "bharat-linux")
                continue
            try:
                probe_compiler(cfg.linux_personality_cc, arch=cfg.arch,
                               require_no_vector=(cfg.arch == "riscv64"))
            except BlockedToolchainError as exc:
                print(f"[Bharat-Linux] {key} {BLOCKED_TOOLCHAIN}: {exc}", file=sys.stderr)
                bharat_linux[key] = _record_failure_entry(base, exc, None, cfg, "bharat-linux")
                continue
            print(f"[Bharat-Linux] Running {key} ({cfg.linux_personality_target}, {args.boots} boot(s))...", flush=True)
            boot_metrics = []
            infos = []
            last_log = out / f"bharat-linux-{key}.log"
            try:
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"bharat-linux-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    boot_info: dict = {}
                    infos.append(boot_info)
                    boot_metrics.append(
                        run_bharat_linux_personality(
                            cfg.arch, cfg.linux_personality_target, args.timeout, log,
                            boot_timeout=boot_timeout, info=boot_info,
                        )
                    )
                    last_log = log
                    print(
                        f"[Bharat-Linux] {key} boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                last_info = infos[-1]
                entry = {
                    **base,
                    "status": PASS,
                    "detail": "",
                    "target": cfg.linux_personality_target,
                    "boots": args.boots,
                    "metric_stats": stats,
                    **entry_from_log(last_log, medians),
                    "stages": last_info.get("stages", _stages()),
                    "timing": last_info.get("timing"),
                    "runtime": last_info.get("runtime"),
                    "metadata": _metadata_from_info(cfg, "bharat-linux", last_info, last_log),
                    "log": str(last_log),
                }
                if last_info.get("toolchain"):
                    entry["toolchain"] = last_info["toolchain"]
                bharat_linux[key] = entry
            except Exception as exc:
                failed_boot = len(boot_metrics)
                if failed_boot > 0:
                    print(
                        f"[Bharat-Linux] {key} {PARTIAL}: {failed_boot}/{args.boots} boots passed; "
                        f"boot {failed_boot + 1} failed: {exc}", file=sys.stderr,
                    )
                    partial_info = infos[-1] if infos else {}
                    entry = _record_failure_entry(
                        base, exc, partial_info, cfg, "bharat-linux", partial=True
                    )
                    entry["boots"] = failed_boot
                    entry["boots_required"] = args.boots
                    bharat_linux[key] = entry
                else:
                    print(f"[Bharat-Linux] {key} {classify_error(exc)}: {exc}", file=sys.stderr)
                    bharat_linux[key] = _record_failure_entry(
                        base, exc, infos[-1] if infos else None, cfg, "bharat-linux"
                    )
        report["bharat_linux_personality"] = bharat_linux

    if args.phase in ("all", "actual-linux"):
        actual_linux = report["actual_linux"]
        for cfg in wanted_configs:
            key = cfg.config_id
            base = {"arch": cfg.arch, "memory_model": cfg.memory_model, "cpus": cfg.cpus}
            if cfg.comparison_os == "rtos":
                reason = f"MPU target: compare against {cfg.comparison_os_label}"
                actual_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "status": UNSUPPORTED,
                    "detail": reason,
                    "stages": _all_stages(UNSUPPORTED, reason),
                    "metadata": collect_phase_metadata(cfg, "actual-linux"),
                }
                continue
            kernel_path = args.kernels_dir / cfg.actual_linux_kernel
            manifest_entry = manifest_data.get(cfg.arch) if isinstance(manifest_data, dict) else None
            if reference_spec is not None and manifest_entry is None:
                manifest_entry = report.get("kernel_manifest", {}).get(cfg.arch)
            try:
                if not kernel_path.is_file():
                    raise BlockedImageError(f"missing Linux kernel: {kernel_path}")
                kind, detail = detect_image_kind(kernel_path.read_bytes(), cfg.arch)
                if kind is None:
                    raise BlockedImageError(
                        f"invalid kernel image format for {cfg.arch}: {detail}; "
                        f"run tools/bench/prepare_linux_kernels.sh"
                    )
                validate_pinned_kernel(reference_spec, cfg.arch, manifest_entry)
            except BlockedImageError as exc:
                print(f"[Actual-Linux] {key} {BLOCKED_IMAGE}: {exc}", file=sys.stderr)
                actual_linux[key] = _record_failure_entry(base, exc, None, cfg, "actual-linux")
                continue
            print(f"[Actual-Linux] Running {key} ({args.boots} boot(s))...", flush=True)
            boot_metrics = []
            infos = []
            last_log = out / f"actual-linux-{key}.log"
            try:
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"actual-linux-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    boot_info: dict = {}
                    infos.append(boot_info)
                    boot_metrics.append(
                        run_actual_linux(
                            cfg, args.kernels_dir, source, args.timeout, log,
                            precompiled_dir=args.precompiled_dir,
                            boot_timeout=boot_timeout,
                            info=boot_info,
                            kernel_manifest_entry=manifest_entry,
                            reference_spec=reference_spec,
                        )
                    )
                    last_log = log
                    print(
                        f"[Actual-Linux] {key} boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                last_info = infos[-1]
                entry = {
                    **base,
                    "status": PASS,
                    "detail": "",
                    "boots": args.boots,
                    "metric_stats": stats,
                    **entry_from_log(last_log, medians),
                    "stages": last_info.get("stages", _stages()),
                    "timing": last_info.get("timing"),
                    "runtime": last_info.get("runtime"),
                    "metadata": _metadata_from_info(cfg, "actual-linux", last_info, last_log),
                    "log": str(last_log),
                }
                if cfg.arch == "riscv64" and cfg.actual_linux_cc:
                    try:
                        actual_compiler = resolve_compiler(
                            (last_info.get("compiler") or {}).get("path") or cfg.actual_linux_cc[0]
                        )
                        entry["toolchain"] = compiler_provenance(actual_compiler)
                    except ToolchainError as exc:
                        entry["toolchain"] = {"status": "BLOCKED", "reason": str(exc)}
                actual_linux[key] = entry
            except Exception as exc:
                failed_boot = len(boot_metrics)
                if failed_boot > 0:
                    print(
                        f"[Actual-Linux] {key} {PARTIAL}: {failed_boot}/{args.boots} boots passed; "
                        f"boot {failed_boot + 1} failed: {exc}", file=sys.stderr,
                    )
                    partial_info = infos[-1] if infos else {}
                    entry = _record_failure_entry(
                        base, exc, partial_info, cfg, "actual-linux", partial=True
                    )
                    entry["boots"] = failed_boot
                    entry["boots_required"] = args.boots
                    actual_linux[key] = entry
                else:
                    print(f"[Actual-Linux] {key} {classify_error(exc)}: {exc}", file=sys.stderr)
                    actual_linux[key] = _record_failure_entry(
                        base, exc, infos[-1] if infos else None, cfg, "actual-linux"
                    )
        report["actual_linux"] = actual_linux

    if args.phase in ("all", "rtos"):
        rtos_comparison = report["rtos_comparison"]
        for cfg in wanted_configs:
            key = cfg.config_id
            base = {"arch": cfg.arch, "memory_model": cfg.memory_model, "cpus": cfg.cpus}
            if cfg.comparison_os != "rtos":
                reason = "Linux-class target does not use an RTOS peer"
                rtos_comparison[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": UNSUPPORTED,
                    "detail": reason,
                    "stages": _all_stages(UNSUPPORTED, reason),
                    "metadata": collect_phase_metadata(cfg, "rtos"),
                }
                continue
            print(f"[RTOS] Running {key} ({args.rtos_kind}, {args.boots} boot(s))...", flush=True)
            boot_metrics = []
            infos = []
            last_log = out / f"rtos-{key}.log"
            rtos_kind_used = args.rtos_kind
            try:
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"rtos-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    boot_info: dict = {}
                    infos.append(boot_info)
                    rtos_kind_used, metrics = run_rtos_benchmark(
                        cfg, args.rtos_images_dir, args.rtos_kind, args.timeout, log,
                        boot_timeout=boot_timeout, info=boot_info,
                    )
                    boot_metrics.append(metrics)
                    last_log = log
                    print(
                        f"[RTOS] {key} ({rtos_kind_used}) boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                last_info = infos[-1]
                entry = {
                    **base,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "boots": args.boots,
                    "rtos_kind": rtos_kind_used,
                    "status": PASS,
                    "detail": "",
                    "metrics": medians,
                    "metric_stats": stats,
                    "stages": last_info.get("stages", _stages()),
                    "timing": last_info.get("timing"),
                    "runtime": last_info.get("runtime"),
                    "metadata": _metadata_from_info(cfg, "rtos", last_info, last_log),
                    "log": str(last_log),
                }
                rtos_comparison[key] = entry
            except Exception as exc:
                failed_boot = len(boot_metrics)
                if failed_boot > 0:
                    print(
                        f"[RTOS] {key} {PARTIAL}: {failed_boot}/{args.boots} boots passed; "
                        f"boot {failed_boot + 1} failed: {exc}", file=sys.stderr,
                    )
                    entry = _record_failure_entry(
                        base, exc, infos[-1] if infos else None, cfg, "rtos", partial=True
                    )
                    entry["boots"] = failed_boot
                    entry["boots_required"] = args.boots
                    rtos_comparison[key] = entry
                else:
                    print(f"[RTOS] {key} {classify_error(exc)}: {exc}", file=sys.stderr)
                    rtos_comparison[key] = _record_failure_entry(
                        base, exc, infos[-1] if infos else None, cfg, "rtos"
                    )
        report["rtos_comparison"] = rtos_comparison

    # Collect compiler metadata used in this report into the environment fingerprint.
    toolchains = report.get("environment", {}).get("toolchains")
    if not isinstance(toolchains, list):
        toolchains = report.setdefault("environment", {}).setdefault("toolchains", [])
    seen_versions = {(t.get("name"), t.get("version")) for t in toolchains if isinstance(t, dict)}
    for section in ("bharat_native", "bharat_linux_personality", "actual_linux", "rtos_comparison"):
        for entry in report.get(section, {}).values():
            if not isinstance(entry, dict):
                continue
            meta_compiler = (entry.get("metadata") or {}).get("compiler")
            if isinstance(meta_compiler, dict) and meta_compiler.get("path"):
                key_pair = (meta_compiler.get("name"), meta_compiler.get("version"))
                if key_pair not in seen_versions:
                    seen_versions.add(key_pair)
                    toolchains.append({
                        "name": meta_compiler.get("name"),
                        "version": meta_compiler.get("version"),
                        "target": meta_compiler.get("target"),
                        "libc_version": meta_compiler.get("libc_version"),
                    })
    if reference_spec is not None:
        report["environment"]["reference_kernel_spec"] = {
            "reference_environment": reference_spec.get("reference_environment", {}),
            "kernels": {
                arch: {
                    "package": pin.get("package"),
                    "version": pin.get("version"),
                }
                for arch, pin in (reference_spec.get("kernels", {}) or {}).items()
                if isinstance(pin, dict)
            },
        }

    json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    md = format_markdown(report)
    md_path.write_text(md, encoding="utf-8")
    print("\n" + md)

    failures = strict_failures(report, phases_requested, [cfg.config_id for cfg in wanted_configs])
    code = exit_code_for_mode(
        report, strict=strict_mode, phases=phases_requested,
        wanted_configs=[cfg.config_id for cfg in wanted_configs],
    )
    if strict_mode:
        if failures:
            print("STRICT: required comparison failures:", file=sys.stderr)
            for item in failures:
                print(
                    f"  {item['phase']} {item['config']}: {item['status']} - {item['detail']}",
                    file=sys.stderr,
                )
        else:
            print("STRICT: all required comparisons passed")
    return code


if __name__ == "__main__":
    raise SystemExit(main())
