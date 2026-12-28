#!/usr/bin/env python3
"""Compare kernel and syscall performance across architectures for:
1. Bharat-OS Native (x86_64, arm64, arm32, riscv64, riscv32)
2. Bharat-OS Linux Personality (x86_64, arm64, arm32, riscv64; riscv32 unsupported)
3. Actual Linux on QEMU (x86_64, arm64, arm32, riscv64; riscv32 blocked without kernel)

Outputs JSON and Markdown comparison tables under build/bench-results/.
"""

import argparse
import json
import os
import platform
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import yaml

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))

from tools.bench.run_linux_compare import cpio
from tools.bench.run_smp_bench import run_target as run_smp_target
from tools.build.paths import get_manifest_dir
from tools.build.target_resolver import resolve_yaml_target
from tools.run.runner_qemu import build_qemu_command, load_run_manifest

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
    "riscv32": None,  # UNSUPPORTED: Linux personality not implemented on riscv32 yet
}

ACTUAL_LINUX_SPECS = {
    "x86_64": {
        "cc": ["gcc", "-O2", "-static-pie", "-pthread"],
        "qemu": ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-m", "512M",
                 "-smp", "4", "-nographic", "-no-reboot"],
        "append": "console=ttyS0 quiet mitigations=off",
    },
    "arm64": {
        "cc": ["aarch64-linux-gnu-gcc", "-O2", "-static-pie", "-pthread"],
        "qemu": ["qemu-system-aarch64", "-machine", "virt,gic-version=3", "-cpu", "cortex-a72",
                 "-m", "512M", "-smp", "4", "-nographic", "-no-reboot"],
        "append": "console=ttyAMA0 quiet mitigations=off",
    },
    "arm32": {
        "cc": ["arm-linux-gnueabihf-gcc", "-O2", "-static", "-pthread"],
        "qemu": ["qemu-system-arm", "-machine", "virt", "-cpu", "cortex-a15", "-m", "512M",
                 "-smp", "4", "-nographic", "-no-reboot"],
        "append": "console=ttyAMA0 quiet",
    },
    "riscv64": {
        "cc": ["riscv64-linux-gnu-gcc", "-O2", "-static", "-pthread"],
        "qemu": ["qemu-system-riscv64", "-machine", "virt", "-cpu", "rv64", "-m", "512M",
                 "-smp", "4", "-nographic", "-no-reboot"],
        "append": "console=ttyS0 quiet",
    },
    "riscv32": None,
}

LINUX_BENCH_RE = re.compile(r"LINUX_BENCH:\s+([\w.]+)\s+([0-9]+(?:\.[0-9]+)?)\s*$")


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


def run_bharat_linux_personality(arch: str, target_name: str, timeout: int, log_path: Path) -> dict:
    src_yaml = REPO / "delivery/targets/qemu" / f"{target_name}.yaml"
    cfg = yaml.safe_load(src_yaml.read_text())
    cfg["name"] = f"{target_name}_bench"
    cfg.setdefault("build", {}).setdefault("cmake_defs", {})["BHARAT_LINUX_BENCHMARK"] = "ON"
    with tempfile.NamedTemporaryFile("w", suffix=".yaml", delete=False) as tf:
        yaml.safe_dump(cfg, tf)
        tmp_yaml = Path(tf.name)
    try:
        for action in ("build", "package"):
            subprocess.run([sys.executable, "tools/build.py", action, "--target-yaml", str(tmp_yaml)],
                           cwd=REPO, check=True, stdout=subprocess.DEVNULL)
        manifest = get_manifest_dir(resolve_yaml_target(tmp_yaml), REPO) / "run-manifest.json"
        cmd = build_qemu_command(load_run_manifest(manifest), "headless")
    finally:
        tmp_yaml.unlink(missing_ok=True)

    p = subprocess.Popen(cmd, cwd=REPO, stdin=subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    lines = []
    done = False
    deadline = time.monotonic() + timeout
    try:
        for line in p.stdout:
            lines.append(line)
            if "USER_INIT: LINUX_PROGRAM_OK" in line or "LINUX_BENCH: DONE" in line:
                if "LINUX_BENCH: DONE" in "".join(lines):
                    done = True
                    if "USER_INIT: LINUX_PROGRAM_OK" in line:
                        break
            if "PANIC" in line or "VM_CLIENT_FAILED" in line or time.monotonic() > deadline:
                break
    finally:
        p.kill()
        p.wait()
        log_path.write_text("".join(lines))
    output = "".join(lines)
    if not done:
        raise ValueError(f"{arch} Bharat-OS Linux personality did not complete within {timeout}s (see {log_path})")
    return parse_linux_bench(output)


def run_actual_linux(arch: str, kernel_dir: Path, source: Path, timeout: int, log_path: Path) -> dict:
    spec = ACTUAL_LINUX_SPECS[arch]
    kernel = kernel_dir / f"vmlinuz-{arch}"
    if not kernel.exists():
        raise FileNotFoundError(f"missing Linux kernel: {kernel}")
    with tempfile.TemporaryDirectory() as tmpdir:
        prog = Path(tmpdir) / "init"
        subprocess.run([*spec["cc"], str(source), "-o", str(prog)], check=True)
        initrd = Path(tmpdir) / "initrd"
        initrd.write_bytes(cpio([
            ("dev", 0o40755, b"", 0, 0),
            ("dev/console", 0o20600, b"", 5, 1),
            ("init", 0o100755, prog.read_bytes(), 0, 0),
        ]))
        cmd = [*spec["qemu"], "-kernel", str(kernel), "-initrd", str(initrd),
               "-append", spec["append"]]
        with tempfile.TemporaryFile("w+", errors="replace") as logf:
            p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=logf, stderr=subprocess.STDOUT)
            try:
                deadline = time.monotonic() + timeout
                text = ""
                while "LINUX_BENCH: DONE" not in text:
                    if p.poll() is not None or time.monotonic() > deadline:
                        logf.seek(0)
                        log_path.write_text(logf.read())
                        raise ValueError(f"{arch} actual Linux did not finish within {timeout}s (see {log_path})")
                    time.sleep(0.5)
                    logf.seek(0)
                    text = logf.read()
                log_path.write_text(text)
                return parse_linux_bench(text)
            finally:
                p.kill()
                p.wait()


def format_markdown(report: dict) -> str:
    lines = [
        "# Bharat-OS Native vs. Linux Personality vs. Actual Linux (QEMU Comparison)",
        "",
        f"- **Host**: `{report['host']}` (`QEMU 8.2.2`, TCG emulation, `-smp 4 -m 512M`)",
        f"- **Commit**: `{report['commit']}`",
        "- **Note**: QEMU TCG translates instructions without hardware virtualization; compare relative ratios within the same architecture column, not across different ISAs.",
        "",
        "## 1. Shared Syscall & Thread Benchmark: Bharat-OS Linux Personality vs. Actual Linux (µs, median of 21 batches)",
        "",
    ]
    shared_ops = [
        "syscall.getpid",
        "syscall.clock_gettime",
        "yield",
        "mmap_touch_munmap",
        "thread_start_and_join",
        "pipe_round_trip",
        "mmap_beside_3_reading_threads",
        "mmap_beside_3_polling_threads",
        "futex_round_trip",
        "compute_and_call.threads_4",
        "fork_exit_wait.own_0",
        "fork_exit_wait.own_1mib",
        "fork_exit_wait.own_1mib_written",
        "fork_exit_wait.own_16mib",
        "fork_exit_wait.own_16mib_written",
        "pipe_round_trip.programs",
    ]
    headers = ["Operation (µs)"]
    for arch in ARCHS:
        headers += [f"{arch} (Bharat-OS Linux)", f"{arch} (Actual Linux)"]
    lines.append("| " + " | ".join(headers) + " |")
    lines.append("|---|" + "---:|" * (len(headers) - 1))

    for op in shared_ops:
        row = [f"`{op}`"]
        for arch in ARCHS:
            bp = report["bharat_linux_personality"].get(arch, {})
            al = report["actual_linux"].get(arch, {})
            bp_val = bp.get("metrics", {}).get(op)
            al_val = al.get("metrics", {}).get(op)
            row.append(f"{bp_val:.2f}" if bp_val is not None else bp.get("status", "N/A"))
            row.append(f"{al_val:.2f}" if al_val is not None else al.get("status", "N/A"))
        lines.append("| " + " | ".join(row) + " |")

    lines += [
        "",
        "## 2. Bharat-OS Native Kernel & Userland Syscalls (µs, 4 CPUs)",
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
    lines.append("| Operation (µs) | " + " | ".join(ARCHS) + " |")
    lines.append("|---|" + "---:|" * len(ARCHS))
    for label, key in native_ops:
        row = [label]
        for arch in ARCHS:
            entry = report["bharat_native"].get(arch, {})
            ops = entry.get("operations", {})
            if key in ops:
                row.append(f"{ops[key]['median_ns'] / 1000.0:.2f}")
            elif entry.get("status") == "PASS":
                row.append("-")
            else:
                row.append(entry.get("status", "-"))
        lines.append("| " + " | ".join(row) + " |")

    lines += [
        "",
        "## 3. Execution Status Matrix",
        "",
        "| Architecture | Bharat-OS Native | Bharat-OS Linux Personality | Actual Linux (QEMU) |",
        "|---|---|---|---|",
    ]
    for arch in ARCHS:
        n_st = report["bharat_native"].get(arch, {}).get("status", "PASS")
        p_st = report["bharat_linux_personality"].get(arch, {}).get("status", "PASS")
        l_st = report["actual_linux"].get(arch, {}).get("status", "PASS")
        lines.append(f"| `{arch}` | {n_st} | {p_st} | {l_st} |")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernels-dir", type=Path, default=REPO / "build/linux-kernels")
    parser.add_argument("--output-dir", type=Path, default=REPO / "build/bench-results")
    parser.add_argument("--boots", type=int, default=1)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--phase", choices=["all", "native", "bharat-linux", "actual-linux", "report"],
                        default="all")
    args = parser.parse_args()

    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source = REPO / "quality/benchmarks/linux/linux_personality_bench.c"
    json_path = out / "arch_comparison.json"

    if json_path.exists():
        report = json.loads(json_path.read_text())
    else:
        report = {"bharat_native": {}, "bharat_linux_personality": {}, "actual_linux": {}}

    if args.phase in ("all", "native"):
        bharat_native = report.get("bharat_native", {})
        for arch, (target, _user) in NATIVE_TARGETS.items():
            print(f"[Native] Running {arch} ({target})...", flush=True)
            try:
                res = run_smp_target(target, [4], args.boots, args.timeout, out)
                bharat_native[arch] = {"target": target, "status": "PASS",
                                       "operations": res[0]["operations"], "sizes": res[0].get("sizes", {})}
            except Exception as exc:
                print(f"[Native] {arch} failed: {exc}", file=sys.stderr)
                bharat_native[arch] = {"target": target, "status": f"FAIL: {exc}"}
        report["bharat_native"] = bharat_native

    if args.phase in ("all", "bharat-linux"):
        bharat_linux = report.get("bharat_linux_personality", {})
        for arch, target in LINUX_PERSONALITY_TARGETS.items():
            if target is None:
                bharat_linux[arch] = {"status": "UNSUPPORTED (no riscv32 Linux personality)"}
                continue
            print(f"[Bharat-Linux] Running {arch} ({target})...", flush=True)
            try:
                metrics = run_bharat_linux_personality(arch, target, args.timeout, out / f"bharat-linux-{arch}.log")
                bharat_linux[arch] = {"target": target, "status": "PASS", "metrics": metrics}
            except Exception as exc:
                print(f"[Bharat-Linux] {arch} failed: {exc}", file=sys.stderr)
                bharat_linux[arch] = {"target": target, "status": f"FAIL: {exc}"}
        report["bharat_linux_personality"] = bharat_linux

    if args.phase in ("all", "actual-linux"):
        actual_linux = report.get("actual_linux", {})
        for arch, spec in ACTUAL_LINUX_SPECS.items():
            if spec is None:
                actual_linux[arch] = {"status": "BLOCKED (no riscv32 Linux kernel/toolchain)"}
                continue
            print(f"[Actual-Linux] Running {arch}...", flush=True)
            try:
                metrics = run_actual_linux(arch, args.kernels_dir, source, args.timeout, out / f"actual-linux-{arch}.log")
                actual_linux[arch] = {"status": "PASS", "metrics": metrics}
            except Exception as exc:
                print(f"[Actual-Linux] {arch} failed: {exc}", file=sys.stderr)
                actual_linux[arch] = {"status": f"BLOCKED: {exc}"}
        report["actual_linux"] = actual_linux

    commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True, text=True).stdout.strip()
    report["commit"] = commit
    report["host"] = platform.machine()
    json_path.write_text(json.dumps(report, indent=2) + "\n")
    md = format_markdown(report)
    (out / "arch_comparison.md").write_text(md)
    print("\n" + md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
