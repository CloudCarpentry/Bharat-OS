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

# What a native program does for the same purpose. It starts another program instead of copying
# itself, and asks a service with a message instead of through two pipes.
NATIVE_COUNTERPARTS = {
    "syscall.getpid": "program_on_cpu0.syscall.at_home",
    "syscall.clock_gettime": "program_on_cpu0.clock.at_home",
    "thread_start_and_join": "program_on_cpu0.thread_start_and_join.same_cpu",
    "futex_round_trip": "program_on_cpu0.thread_round_trip.same_cpu",
    "fork_exit_wait.own_0": "program_on_cpu0.program_start.until_reaped",
    "pipe_round_trip.programs": "program_on_cpu0.ipc_round_trip.at_home",
}

COSTS = ("faults", "waits", "preempts", "moves", "flushes")
COST_RE = re.compile(r"LINUX_BENCH_COST: ([\w.]+) (\d+)((?: -?\d+){%d})\s*$" % len(COSTS))
MEMORY_RE = re.compile(r"LINUX_BENCH_MEMORY: (\d+)\s*$")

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


def parse_costs(text: str) -> dict:
    """Returns {operation: {cost: how often for each operation, or None if unknown}}."""
    costs = {}
    for match in filter(None, map(COST_RE.search, text.splitlines())):
        operations = int(match.group(2))
        counts = map(int, match.group(3).split())
        costs[match.group(1)] = {cost: None if count < 0 else count / operations
                                 for cost, count in zip(COSTS, counts)}
    return costs


def parse_memory_kib(text: str) -> int | None:
    """The most memory that the benchmark had: on Bharat-OS together with its copies, and on
    Linux the largest one of them."""
    found = [match.group(1) for match in map(MEMORY_RE.search, text.splitlines()) if match]
    return int(found[-1]) if found else None


def entry_from_log(log: Path, metrics: dict) -> dict:
    text = log.read_text(errors="replace")
    return {"status": "PASS", "metrics": metrics, "costs": parse_costs(text),
            "most_memory_kib": parse_memory_kib(text)}


def three_way_tables(report: dict) -> list:
    """One table for each architecture: native Bharat-OS, its Linux layer, and Linux."""
    lines = ["## Native, Linux Layer and Linux Side by Side", "",
             "A native program starts another program where a Linux program forks, and sends a "
             "message to a service where it uses two pipes. The counts are for one operation. "
             "Linux does not tell a program about TLB flushes.", ""]
    for arch in ARCHS:
        native = report["bharat_native"].get(arch, {}).get("operations", {})
        layer = report["bharat_linux_personality"].get(arch, {})
        linux = report["actual_linux"].get(arch, {})
        operations = list(dict.fromkeys([*layer.get("metrics", {}), *linux.get("metrics", {})]))
        if not operations:
            continue
        lines += [f"### {arch}", "",
                  "| Operation | Native (µs) | Linux layer (µs) | Linux (µs) | "
                  + " | ".join(f"{cost}, layer / Linux" for cost in COSTS) + " |",
                  "|---|" + "---:|" * (3 + len(COSTS))]
        for operation in operations:
            own = native.get(NATIVE_COUNTERPARTS.get(operation))
            cells = [f"{own['median_ns'] / 1000:.2f}" if own else "-"]
            for system in (layer, linux):
                value = system.get("metrics", {}).get(operation)
                cells.append("-" if value is None else f"{value:.2f}")
            for cost in COSTS:
                counts = [system.get("costs", {}).get(operation, {}).get(cost)
                          for system in (layer, linux)]
                cells.append(" / ".join("-" if n is None else f"{n:.1f}" for n in counts))
            lines.append(f"| `{operation}` | " + " | ".join(cells) + " |")
        most = [system.get("most_memory_kib") for system in (layer, linux)]
        layer_kib, linux_kib = ("-" if kib is None else f"{kib} KiB" for kib in most)
        lines += ["", f"Most memory: {layer_kib} on the Linux layer for the benchmark and its "
                  f"copies together, {linux_kib} on Linux for the largest one of them.", ""]
    return lines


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
        f"- **Host**: `{report['host']}` (`{report.get('qemu', 'QEMU')}`, TCG emulation, `-smp 4 -m 512M`)",
        f"- **Commit**: `{report['commit']}`",
        "- **Note**: QEMU TCG translates instructions without hardware virtualization; compare relative ratios within the same architecture column, not across different ISAs.",
        "",
        *three_way_tables(report),
        "## Bharat-OS Native Kernel & Userland Syscalls (µs, 4 CPUs)",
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
        "## Execution Status Matrix",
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
    parser.add_argument("--arch", action="append", choices=ARCHS,
                        help="may be given several times; all if left out")
    args = parser.parse_args()
    wanted = args.arch or ARCHS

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
            if arch not in wanted:
                continue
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
            if arch not in wanted:
                continue
            if target is None:
                bharat_linux[arch] = {"status": "UNSUPPORTED (no riscv32 Linux personality)"}
                continue
            print(f"[Bharat-Linux] Running {arch} ({target})...", flush=True)
            try:
                log = out / f"bharat-linux-{arch}.log"
                metrics = run_bharat_linux_personality(arch, target, args.timeout, log)
                bharat_linux[arch] = {"target": target, **entry_from_log(log, metrics)}
            except Exception as exc:
                print(f"[Bharat-Linux] {arch} failed: {exc}", file=sys.stderr)
                bharat_linux[arch] = {"target": target, "status": f"FAIL: {exc}"}
        report["bharat_linux_personality"] = bharat_linux

    if args.phase in ("all", "actual-linux"):
        actual_linux = report.get("actual_linux", {})
        for arch, spec in ACTUAL_LINUX_SPECS.items():
            if arch not in wanted:
                continue
            if spec is None:
                actual_linux[arch] = {"status": "BLOCKED (no riscv32 Linux kernel/toolchain)"}
                continue
            print(f"[Actual-Linux] Running {arch}...", flush=True)
            try:
                log = out / f"actual-linux-{arch}.log"
                metrics = run_actual_linux(arch, args.kernels_dir, source, args.timeout, log)
                actual_linux[arch] = entry_from_log(log, metrics)
            except Exception as exc:
                print(f"[Actual-Linux] {arch} failed: {exc}", file=sys.stderr)
                actual_linux[arch] = {"status": f"BLOCKED: {exc}"}
        report["actual_linux"] = actual_linux

    commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True, text=True).stdout.strip()
    report["commit"] = commit
    report["host"] = platform.machine()
    report["qemu"] = subprocess.run(["qemu-system-x86_64", "--version"], capture_output=True,
                                    text=True).stdout.splitlines()[0]
    json_path.write_text(json.dumps(report, indent=2) + "\n")
    md = format_markdown(report)
    (out / "arch_comparison.md").write_text(md)
    print("\n" + md)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
