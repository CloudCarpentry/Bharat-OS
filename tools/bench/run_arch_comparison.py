#!/usr/bin/env python3
"""Compare thread, IPC, and syscall performance across architectures and memory models:
1. Bharat-OS Native
2. Bharat-OS Linux Personality
3. Actual Linux on QEMU

Matrix:
  MMU-Full:  x86_64, arm64, riscv64
  MMU-Lite:  arm32, riscv32
  MPU:       arm32 (Cortex-R52, 2 CPUs), riscv32 (4 CPUs)

Runs natively on both Windows and Linux. Outputs JSON and Markdown comparison tables
under build/bench-results/.
"""

import argparse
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

from tools.bench.run_linux_compare import cpio
from tools.bench.run_smp_bench import run_target as run_smp_target
from tools.build.paths import get_manifest_dir
from tools.build.target_resolver import resolve_yaml_target
from tools.run.emulator import find_emulator
from tools.run.runner_qemu import build_qemu_command, load_run_manifest
from tools.bench.riscv_linux_toolchain import (
    ToolchainError,
    compiler_provenance,
    resolve_compiler,
)


@dataclass(frozen=True)
class BenchConfig:
    config_id: str
    arch: str
    memory_model: str  # "mmu-full", "mmu-lite", "mpu"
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
        actual_linux_qemu_bin="qemu-system-x86_64",
        actual_linux_machine="q35",
        actual_linux_cpu="max",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 quiet mitigations=off",
        native_qemu_bin="qemu-system-x86_64",
        native_machine="q35",
    ),
    BenchConfig(
        config_id="arm64-mmu-full",
        arch="arm64",
        memory_model="mmu-full",
        cpus=4,
        native_target="arm64_desktop_smp_bench",
        native_has_user=True,
        linux_personality_target="arm64_desktop_headless_linux",
        linux_personality_cc=("aarch64-linux-gnu-gcc",),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-arm64",
        actual_linux_cc=("aarch64-linux-gnu-gcc", "-O2", "-static-pie", "-pthread"),
        actual_linux_qemu_bin="qemu-system-aarch64",
        actual_linux_machine="virt,gic-version=3",
        actual_linux_cpu="cortex-a72",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyAMA0 quiet mitigations=off",
        native_qemu_bin="qemu-system-aarch64",
        native_machine="virt",
    ),
    BenchConfig(
        config_id="riscv64-mmu-full",
        arch="riscv64",
        memory_model="mmu-full",
        cpus=4,
        native_target="riscv64_desktop_smp_bench",
        native_has_user=True,
        linux_personality_target="riscv64_desktop_headless_linux",
        linux_personality_cc=("riscv64-linux-gnu-gcc",),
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
        actual_linux_qemu_bin="qemu-system-riscv64",
        actual_linux_machine="virt",
        actual_linux_cpu="rv64",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 quiet",
        native_qemu_bin="qemu-system-riscv64",
        native_machine="virt",
    ),
    BenchConfig(
        config_id="arm32-mmu-lite",
        arch="arm32",
        memory_model="mmu-lite",
        cpus=4,
        native_target="arm32_mmu_lite_smp_bench",
        native_has_user=False,
        linux_personality_target="arm32_edge_headless_linux",
        linux_personality_cc=("arm-linux-gnueabihf-gcc",),
        linux_personality_unsupported_reason=None,
        actual_linux_kernel="vmlinuz-arm32",
        actual_linux_cc=("arm-linux-gnueabihf-gcc", "-O2", "-static", "-pthread"),
        actual_linux_qemu_bin="qemu-system-arm",
        actual_linux_machine="virt",
        actual_linux_cpu="cortex-a15",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyAMA0 quiet",
        native_qemu_bin="qemu-system-arm",
        native_machine="virt",
        comparison_os="linux",
        comparison_os_label="Linux (MMU-Lite)",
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
        actual_linux_qemu_bin="qemu-system-riscv32",
        actual_linux_machine="virt",
        actual_linux_cpu="rv32",
        actual_linux_memory="512M",
        actual_linux_append="console=ttyS0 quiet",
        native_qemu_bin="qemu-system-riscv32",
        native_machine="virt",
        comparison_os="linux",
        comparison_os_label="Linux (RV32)",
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

# What a native program does for the same purpose. It starts another program instead of copying
# itself, and asks a service with a message instead of through two pipes.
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

COSTS = ("faults", "waits", "preempts", "moves", "flushes")
COST_RE = re.compile(r"LINUX_BENCH_COST: ([\w.]+) (\d+)((?: -?\d+){%d})\s*$" % len(COSTS))
MEMORY_RE = re.compile(r"LINUX_BENCH_MEMORY: (\d+)\s*$")

TAIL_RE = re.compile(r"LINUX_BENCH_TAIL: ([\w.]+) (\d+) ([\d.]+) ([\d.]+) ([\d.]+)\s*$")

LINUX_BENCH_RE = re.compile(r"LINUX_BENCH:\s+([\w.]+)\s+([0-9]+(?:\.[0-9]+)?)\s*$")
RTOS_BENCH_RE = re.compile(r"RTOS_BENCH:\s+([\w.]+)\s+([0-9]+(?:\.[0-9]+)?)\s*$")
RTOS_KINDS = ("zephyr", "freertos", "rtems")

RTOS_NATIVE_COUNTERPARTS = {
    "yield": "kernel.yield",
    "thread_run.same_cpu": "kernel.thread_run.same_cpu",
    "thread_run.other_cpu": "kernel.thread_run.other_cpu",
    "thread_move.there_and_back": "kernel.thread_move.there_and_back",
    "thread_start_and_join": "program_on_cpu0.thread_start_and_join.same_cpu",
    "sem_round_trip": "program_on_cpu0.thread_round_trip.same_cpu",
    "ipc_round_trip": "program_on_cpu0.ipc_round_trip.at_home",
}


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
) -> tuple[str, dict[str, float]]:
    emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
    if not emulator:
        raise BlockedError(
            f"missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
        )
    found = find_rtos_image(rtos_images_dir, cfg, rtos_kind=rtos_kind)
    if found is None:
        expected = f"{rtos_kind}-{cfg.config_id}.elf" if rtos_kind != "auto" else f"zephyr|freertos|rtems-{cfg.config_id}.elf"
        raise BlockedError(f"missing RTOS benchmark image in {rtos_images_dir} (expected {expected})")
    kind, image = found
    cmd = build_rtos_qemu_cmd(cfg, image, emulator)
    with tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace") as logf:
        p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=logf, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + timeout
            text = ""
            while "RTOS_BENCH: DONE" not in text:
                if p.poll() is not None or time.monotonic() > deadline:
                    logf.seek(0)
                    log_path.write_text(logf.read(), encoding="utf-8")
                    raise ValueError(f"{cfg.config_id} RTOS ({kind}) did not finish within {timeout}s (see {log_path})")
                time.sleep(0.5)
                logf.seek(0)
                text = logf.read()
            log_path.write_text(text, encoding="utf-8")
            return kind, parse_rtos_bench(text)
        finally:
            p.kill()
            p.wait()


def merge_reports(report_paths: list[Path]) -> dict:
    """Merge multiple per-config arch_comparison.json reports into one unified report."""
    merged: dict = {
        "bharat_native": {},
        "bharat_linux_personality": {},
        "actual_linux": {},
        "rtos_comparison": {},
        "kernel_manifest": {},
    }
    for path in sorted(report_paths):
        data = json.loads(path.read_text(encoding="utf-8"))
        for section in ("bharat_native", "bharat_linux_personality", "actual_linux", "rtos_comparison"):
            merged[section].update(data.get(section, {}))
        if isinstance(data.get("kernel_manifest"), dict):
            merged["kernel_manifest"].update(data["kernel_manifest"])
        for meta in ("host", "qemu", "commit"):
            if data.get(meta) and not merged.get(meta):
                merged[meta] = data[meta]
    if not merged["kernel_manifest"]:
        merged.pop("kernel_manifest", None)
    return merged


class BlockedError(RuntimeError):
    """Raised when a benchmark phase is blocked by a missing host tool, emulator, or kernel."""


def configure_console_encoding() -> None:
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass


def is_windows_host() -> bool:
    return sys.platform.startswith("win")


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
            lines = proc.stdout.splitlines()
            if lines:
                return lines[0].strip()
        except OSError:
            continue
    return "QEMU (not found on PATH)"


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


def entry_from_log(log: Path, metrics: dict) -> dict:
    text = log.read_text(encoding="utf-8", errors="replace")
    return {"status": "PASS", "metrics": metrics, "costs": parse_costs(text),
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
             "Linux does not tell a program about TLB flushes.", ""]
    for key in report_keys_for_display(report):
        native_entry = report.get("bharat_native", {}).get(key, {})
        native = native_entry.get("operations", {})
        layer = report.get("bharat_linux_personality", {}).get(key, {})
        linux = report.get("actual_linux", {}).get(key, {})
        operations = list(dict.fromkeys([*layer.get("metrics", {}), *linux.get("metrics", {})]))
        if not operations:
            continue
        lines += [f"### {key}", "",
                  "| Operation | Native (µs) | Linux layer (µs) | Linux (µs) | "
                  + " | ".join(f"{cost}, layer / Linux" for cost in COSTS) + " |",
                  "|---|" + "---:|" * (3 + len(COSTS))]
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


def check_linux_compiler_available(candidates: tuple[str, ...]) -> Optional[str]:
    for name in candidates:
        found = shutil.which(name)
        if found:
            return found
    return None


def run_bharat_linux_personality(
    arch: str,
    target_name: str,
    timeout: int,
    log_path: Path,
    risc_v64_compiler: str | None = None,
) -> dict:
    src_yaml = REPO / "delivery/targets/qemu" / f"{target_name}.yaml"
    cfg = yaml.safe_load(src_yaml.read_text(encoding="utf-8"))
    cfg["name"] = f"{target_name}_bench"
    cfg.setdefault("build", {}).setdefault("cmake_defs", {})["BHARAT_LINUX_BENCHMARK"] = "ON"
    with tempfile.NamedTemporaryFile("w", suffix=".yaml", delete=False, encoding="utf-8") as tf:
        yaml.safe_dump(cfg, tf)
        tmp_yaml = Path(tf.name)
    try:
        for action in ("build", "package"):
            env = os.environ.copy()
            if risc_v64_compiler:
                env["BHARAT_RISCV64_LINUX_CC"] = risc_v64_compiler
            subprocess.run(
                [sys.executable, "tools/build.py", action, "--target-yaml", str(tmp_yaml)],
                cwd=REPO, check=True, stdout=subprocess.DEVNULL, env=env,
            )
        manifest = get_manifest_dir(resolve_yaml_target(tmp_yaml), REPO) / "run-manifest.json"
        cmd = build_qemu_command(load_run_manifest(manifest), "headless")
    finally:
        tmp_yaml.unlink(missing_ok=True)

    p = subprocess.Popen(
        cmd, cwd=REPO, stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
    )
    watchdog = threading.Timer(timeout, p.kill)
    watchdog.start()
    lines = []
    done = False
    try:
        assert p.stdout is not None
        for line in p.stdout:
            lines.append(line)
            if "USER_INIT: LINUX_PROGRAM_OK" in line or "LINUX_BENCH: DONE" in line:
                if "LINUX_BENCH: DONE" in "".join(lines):
                    done = True
                    if "USER_INIT: LINUX_PROGRAM_OK" in line:
                        break
            if "PANIC" in line or "VM_CLIENT_FAILED" in line:
                break
    finally:
        watchdog.cancel()
        p.kill()
        p.wait()
        log_path.write_text("".join(lines), encoding="utf-8")
    output = "".join(lines)
    if not done:
        raise ValueError(f"{arch} Bharat-OS Linux personality did not complete within {timeout}s (see {log_path})")
    return parse_linux_bench(output)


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


def run_actual_linux(
    cfg: BenchConfig,
    kernel_dir: Path,
    source: Path,
    timeout: int,
    log_path: Path,
    precompiled_dir: Optional[Path] = None,
) -> dict:
    emulator = find_emulator(cfg.actual_linux_qemu_bin, cfg.actual_linux_machine)
    if not emulator:
        raise BlockedError(
            f"missing {cfg.actual_linux_qemu_bin} with machine '{cfg.actual_linux_machine}'"
        )

    kernel = kernel_dir / cfg.actual_linux_kernel
    if not kernel.exists():
        raise BlockedError(f"missing Linux kernel: {kernel}")

    precompiled = find_precompiled_binary(precompiled_dir, cfg)
    with tempfile.TemporaryDirectory() as tmpdir:
        if precompiled is not None:
            prog = precompiled
        else:
            if not cfg.actual_linux_cc:
                raise BlockedError(f"no Linux C compiler configured for {cfg.config_id}")
            cc_bin = shutil.which(cfg.actual_linux_cc[0])
            if not cc_bin:
                hint = " (on Windows, build under WSL/Linux and pass --precompiled-dir)" if is_windows_host() else ""
                raise BlockedError(f"missing compiler '{cfg.actual_linux_cc[0]}'{hint}")
            prog = Path(tmpdir) / "init"
            subprocess.run([cc_bin, *cfg.actual_linux_cc[1:], str(source), "-o", str(prog)], check=True)

        initrd = Path(tmpdir) / "initrd"
        initrd.write_bytes(cpio([
            ("dev", 0o40755, b"", 0, 0),
            ("dev/console", 0o20600, b"", 5, 1),
            ("init", 0o100755, prog.read_bytes(), 0, 0),
        ]))
        cmd = build_actual_linux_qemu_cmd(cfg, kernel, initrd, emulator)
        with tempfile.TemporaryFile("w+", encoding="utf-8", errors="replace") as logf:
            p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=logf, stderr=subprocess.STDOUT)
            try:
                deadline = time.monotonic() + timeout
                text = ""
                while "LINUX_BENCH: DONE" not in text:
                    if p.poll() is not None or time.monotonic() > deadline:
                        logf.seek(0)
                        log_path.write_text(logf.read(), encoding="utf-8")
                        raise ValueError(f"{cfg.config_id} actual Linux did not finish within {timeout}s (see {log_path})")
                    time.sleep(0.5)
                    logf.seek(0)
                    text = logf.read()
                log_path.write_text(text, encoding="utf-8")
                return parse_linux_bench(text)
            finally:
                p.kill()
                p.wait()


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
            f"| Operation | Native (µs) | {kind} (µs) | Ratio ({kind} / Native) |",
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
            rows_out.append(f"| `{op}` | {native_cell} | {rtos_us:.2f} | {ratio} |")
        rows_out.append("")
    if not rows_out:
        return []
    return [
        "## Lower-Hardware MPU Comparison (Bharat-OS Native vs. RTOS)",
        "",
        "MPU targets (`arm32-mpu`, `riscv32-mpu`) target embedded/industrial controllers where "
        "RTOS platforms (Zephyr, FreeRTOS, RTEMS) are the relevant comparison peer rather than "
        "conventional MMU Linux.",
        "",
        *rows_out,
    ]


def format_markdown(report: dict) -> str:
    keys = report_keys_for_display(report)
    lines = [
        "# Bharat-OS Native vs. Linux Personality vs. Actual Linux / RTOS (QEMU Comparison)",
        "",
        f"- **Host**: `{report['host']}` (`{report.get('qemu', 'QEMU')}`, TCG emulation)",
        f"- **Commit**: `{report['commit']}`",
        "- **Note**: QEMU TCG translates instructions without hardware virtualization; compare relative ratios within the same architecture/memory-model column, not across different ISAs.",
        "",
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
    lines.append("|---|" + "---:|" * len(keys))
    for label, op_key in native_ops:
        row = [label]
        for key in keys:
            entry = report.get("bharat_native", {}).get(key, {})
            ops = entry.get("operations", {})
            if op_key in ops:
                row.append(f"{ops[op_key]['median_ns'] / 1000.0:.2f}")
            elif entry.get("status") == "PASS":
                row.append("-")
            else:
                row.append(entry.get("status", "-"))
        lines.append("| " + " | ".join(row) + " |")

    has_rtos = bool(report.get("rtos_comparison"))
    lines += [
        "",
        "## Execution Status Matrix",
        "",
        "| Configuration | Arch | Memory Model | CPUs | Bharat-OS Native | Bharat-OS Linux Personality | Actual Linux (QEMU) |"
        + (" RTOS Peer (QEMU) |" if has_rtos else ""),
        "|---|---|---|---:|---|---|---|" + ("---|" if has_rtos else ""),
    ]
    for key in keys:
        cfg = CONFIG_BY_ID.get(key)
        arch = cfg.arch if cfg else key
        mem_model = cfg.memory_model if cfg else "-"
        cpus = str(cfg.cpus) if cfg else "-"
        n_st = report.get("bharat_native", {}).get(key, {}).get("status", "SKIPPED")
        p_st = report.get("bharat_linux_personality", {}).get(key, {}).get("status", "SKIPPED")
        l_st = report.get("actual_linux", {}).get(key, {}).get("status", "SKIPPED")
        row_str = f"| `{key}` | `{arch}` | `{mem_model}` | {cpus} | {n_st} | {p_st} | {l_st} |"
        if has_rtos:
            r_st = report.get("rtos_comparison", {}).get(key, {}).get("status", "SKIPPED")
            row_str += f" {r_st} |"
        lines.append(row_str)

    kernel_manifest = report.get("kernel_manifest")
    if isinstance(kernel_manifest, dict) and kernel_manifest:
        lines += [
            "",
            "## Linux Kernel Provenance",
            "",
            "| Arch | Kernel File | Package / Version | Status |",
            "|---|---|---|---|",
        ]
        for arch_key in sorted(kernel_manifest):
            info = kernel_manifest[arch_key]
            if not isinstance(info, dict):
                continue
            lines.append(
                f"| `{arch_key}` | `{info.get('kernel_file', '-')}` | "
                f"`{info.get('package', '-')}` (`{info.get('version', '-')}`) | {info.get('status', '-')} |"
            )
    toolchain_rows = []
    for key in keys:
        for label, entry_name in (
            ("Bharat Linux", "bharat_linux_personality"),
            ("Actual Linux", "actual_linux"),
        ):
            entry = report.get(entry_name, {}).get(key)
            toolchain = entry.get("toolchain") if isinstance(entry, dict) else None
            if isinstance(toolchain, dict) and toolchain:
                toolchain_rows.append(
                    f"| `{key}` | {label} | "
                    f"`{toolchain.get('compiler', '-')}` | "
                    f"`{toolchain.get('version', '-')}` | "
                    f"`{toolchain.get('target', '-')}` | "
                    f"`{toolchain.get('isa', '-')}` / `{toolchain.get('abi', '-')}` | "
                    f"`{toolchain.get('libc', '-')}` |"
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


def print_config_matrix(configs: list[BenchConfig]) -> None:
    print(f"{'CONFIG':<18} {'ARCH':<8} {'MEM MODEL':<10} {'CPUS':<5} {'PEER OS':<10} {'NATIVE TARGET':<28} {'LINUX PERSONALITY':<30} {'LINUX KERNEL'}")
    print("-" * 134)
    for cfg in configs:
        lp = cfg.linux_personality_target or "UNSUPPORTED"
        lk = cfg.actual_linux_kernel if cfg.comparison_os == "linux" else "RTOS (no MMU Linux)"
        print(
            f"{cfg.config_id:<18} {cfg.arch:<8} {cfg.memory_model:<10} {cfg.cpus:<5} "
            f"{cfg.comparison_os:<10} {cfg.native_target:<28} {lp:<30} {lk}"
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
    parser.add_argument("--timeout", type=int, default=120)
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

    if args.boots <= 0 or args.timeout <= 0:
        parser.error("--boots and --timeout must be positive")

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

    if args.merge_dir is not None:
        report_files = sorted(args.merge_dir.rglob("arch_comparison.json"))
        if not report_files:
            parser.error(f"no arch_comparison.json files found under {args.merge_dir}")
        report = merge_reports(report_files)
    elif json_path.exists():
        report = json.loads(json_path.read_text(encoding="utf-8"))
    else:
        report = {
            "bharat_native": {},
            "bharat_linux_personality": {},
            "actual_linux": {},
            "rtos_comparison": {},
        }

    manifest_file = args.kernels_dir / "manifest.json"
    if manifest_file.is_file():
        try:
            loaded_manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
            if isinstance(loaded_manifest, dict):
                report.setdefault("kernel_manifest", {}).update(loaded_manifest)
        except (OSError, ValueError):
            pass

    if args.phase in ("all", "native"):
        bharat_native = report.get("bharat_native", {})
        for cfg in wanted_configs:
            key = cfg.config_id
            print(f"[Native] Running {key} ({cfg.native_target}, {cfg.cpus} CPUs, {args.boots} boot(s))...", flush=True)
            emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
            if not emulator:
                msg = f"BLOCKED: missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
                print(f"[Native] {key} {msg}", file=sys.stderr)
                bharat_native[key] = {"target": cfg.native_target, "cpus": cfg.cpus, "status": msg}
                continue
            try:
                res = run_smp_target(cfg.native_target, [cfg.cpus], args.boots, args.timeout, out)
                bharat_native[key] = {
                    "target": cfg.native_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "boots": args.boots,
                    "status": "PASS",
                    "operations": res[0]["operations"],
                    "tails": res[0].get("tails", {}),
                    "sizes": res[0].get("sizes", {}),
                }
            except Exception as exc:
                print(f"[Native] {key} failed: {exc}", file=sys.stderr)
                bharat_native[key] = {
                    "target": cfg.native_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "status": f"FAIL: {exc}",
                }
        report["bharat_native"] = bharat_native

    if args.phase in ("all", "bharat-linux"):
        bharat_linux = report.get("bharat_linux_personality", {})
        for cfg in wanted_configs:
            key = cfg.config_id
            if cfg.linux_personality_target is None:
                bharat_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": cfg.linux_personality_unsupported_reason or "UNSUPPORTED",
                }
                continue
            if not check_linux_compiler_available(cfg.linux_personality_cc):
                expected = " or ".join(cfg.linux_personality_cc)
                hint = " (run on Linux/WSL for Linux personality builds)" if is_windows_host() else ""
                msg = f"BLOCKED: missing Linux compiler ({expected}){hint}"
                print(f"[Bharat-Linux] {key} {msg}", file=sys.stderr)
                bharat_linux[key] = {
                    "target": cfg.linux_personality_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": msg,
                }
                continue
            riscv64_toolchain = None
            if cfg.arch == "riscv64":
                try:
                    riscv64_toolchain = resolve_compiler(
                        check_linux_compiler_available(cfg.linux_personality_cc)
                    )
                    riscv64_toolchain_provenance = compiler_provenance(riscv64_toolchain)
                except ToolchainError as exc:
                    msg = f"BLOCKED: {exc}"
                    print(f"[Bharat-Linux] {key} {msg}", file=sys.stderr)
                    bharat_linux[key] = {
                        "target": cfg.linux_personality_target,
                        "arch": cfg.arch,
                        "memory_model": cfg.memory_model,
                        "status": msg,
                    }
                    continue
            emulator = find_emulator(cfg.native_qemu_bin, cfg.native_machine)
            if not emulator:
                msg = f"BLOCKED: missing {cfg.native_qemu_bin} with machine '{cfg.native_machine}'"
                print(f"[Bharat-Linux] {key} {msg}", file=sys.stderr)
                bharat_linux[key] = {
                    "target": cfg.linux_personality_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": msg,
                }
                continue
            print(f"[Bharat-Linux] Running {key} ({cfg.linux_personality_target}, {args.boots} boot(s))...", flush=True)
            try:
                boot_metrics = []
                last_log = out / f"bharat-linux-{key}.log"
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"bharat-linux-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    boot_metrics.append(
                        run_bharat_linux_personality(
                            cfg.arch,
                            cfg.linux_personality_target,
                            args.timeout,
                            log,
                            riscv64_toolchain,
                        )
                    )
                    last_log = log
                    print(
                        f"[Bharat-Linux] {key} boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                bharat_linux[key] = {
                    "target": cfg.linux_personality_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "boots": args.boots,
                    "metric_stats": stats,
                    **entry_from_log(last_log, medians),
                }
                if cfg.arch == "riscv64":
                    bharat_linux[key]["toolchain"] = riscv64_toolchain_provenance
            except Exception as exc:
                print(f"[Bharat-Linux] {key} failed: {exc}", file=sys.stderr)
                bharat_linux[key] = {
                    "target": cfg.linux_personality_target,
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"FAIL: {exc}",
                }
        report["bharat_linux_personality"] = bharat_linux

    if args.phase in ("all", "actual-linux"):
        actual_linux = report.get("actual_linux", {})
        for cfg in wanted_configs:
            key = cfg.config_id
            if cfg.comparison_os == "rtos" and not (args.kernels_dir / cfg.actual_linux_kernel).exists():
                actual_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"UNSUPPORTED (MPU target: compare against {cfg.comparison_os_label})",
                }
                continue
            print(f"[Actual-Linux] Running {key} ({args.boots} boot(s))...", flush=True)
            try:
                boot_metrics = []
                last_log = out / f"actual-linux-{key}.log"
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"actual-linux-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    boot_metrics.append(
                        run_actual_linux(
                            cfg, args.kernels_dir, source, args.timeout, log,
                            precompiled_dir=args.precompiled_dir,
                        )
                    )
                    last_log = log
                    print(
                        f"[Actual-Linux] {key} boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                actual_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "boots": args.boots,
                    "metric_stats": stats,
                    **entry_from_log(last_log, medians),
                }
                if cfg.arch == "riscv64" and cfg.actual_linux_cc:
                    try:
                        actual_compiler = resolve_compiler(cfg.actual_linux_cc[0])
                        actual_linux[key]["toolchain"] = compiler_provenance(actual_compiler)
                    except ToolchainError as exc:
                        actual_linux[key]["toolchain"] = {"status": "BLOCKED", "reason": str(exc)}
            except BlockedError as exc:
                print(f"[Actual-Linux] {key} BLOCKED: {exc}", file=sys.stderr)
                actual_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"BLOCKED: {exc}",
                }
            except Exception as exc:
                print(f"[Actual-Linux] {key} failed: {exc}", file=sys.stderr)
                actual_linux[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"FAIL: {exc}",
                }
        report["actual_linux"] = actual_linux

    if args.phase in ("all", "rtos"):
        rtos_comparison = report.get("rtos_comparison", {})
        for cfg in wanted_configs:
            key = cfg.config_id
            if cfg.comparison_os != "rtos":
                rtos_comparison[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": "N/A (Linux-class target)",
                }
                continue
            print(f"[RTOS] Running {key} ({args.rtos_kind}, {args.boots} boot(s))...", flush=True)
            try:
                boot_metrics = []
                rtos_kind_used = args.rtos_kind
                last_log = out / f"rtos-{key}.log"
                for boot_idx in range(args.boots):
                    started = time.monotonic()
                    log = out / f"rtos-{key}-boot{boot_idx}.log" if args.boots > 1 else last_log
                    rtos_kind_used, metrics = run_rtos_benchmark(
                        cfg, args.rtos_images_dir, args.rtos_kind, args.timeout, log,
                    )
                    boot_metrics.append(metrics)
                    last_log = log
                    print(
                        f"[RTOS] {key} ({rtos_kind_used}) boot {boot_idx + 1}/{args.boots}: "
                        f"{time.monotonic() - started:.0f} s",
                        flush=True,
                    )
                medians, stats = summarize_boot_metrics(boot_metrics)
                rtos_comparison[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "cpus": cfg.cpus,
                    "boots": args.boots,
                    "rtos_kind": rtos_kind_used,
                    "status": "PASS",
                    "metrics": medians,
                    "metric_stats": stats,
                }
            except BlockedError as exc:
                print(f"[RTOS] {key} BLOCKED: {exc}", file=sys.stderr)
                rtos_comparison[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"BLOCKED: {exc}",
                }
            except Exception as exc:
                print(f"[RTOS] {key} failed: {exc}", file=sys.stderr)
                rtos_comparison[key] = {
                    "arch": cfg.arch,
                    "memory_model": cfg.memory_model,
                    "status": f"FAIL: {exc}",
                }
        report["rtos_comparison"] = rtos_comparison

    commit = subprocess.run(
        ["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True, text=True, check=False
    ).stdout.strip()
    report["commit"] = report.get("commit") or commit
    report["host"] = report.get("host") or f"{platform.system()} {platform.machine()}"
    report["qemu"] = report.get("qemu") or detect_qemu_version()
    json_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    md = format_markdown(report)
    (out / "arch_comparison.md").write_text(md, encoding="utf-8")
    print("\n" + md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
