#!/usr/bin/env python3
"""Build and boot the SMP benchmark targets and summarize what operations cost.

QEMU without hardware virtualization translates instructions, so the numbers are not
hardware performance. Compare operations of the same run with each other only.
"""

import argparse
import json
import platform
import re
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))

TARGETS = {
    # name: whether programs measure too
    "x86_64_desktop_smp_bench": True,
    "arm64_desktop_smp_bench": True,
    "riscv64_desktop_smp_bench": True,
    "arm32_mmu_lite_smp_bench": False,
    "arm32_rtos_mpu_smp_bench": False,
    "arm64_rtos_mmu_lite_smp_bench": False,
    "riscv32_mmu_lite_smp_bench": False,
    "riscv32_rtos_mpu_smp_bench": False,
}
TARGET_MAX_CPUS = {
    "arm32_rtos_mpu_smp_bench": 2,
}
SCOPE = "QEMU software paths, same-run comparison only, not hardware performance"
LINE = re.compile(r"SMP_BENCH: ((?:kernel|program_on_cpu\d)\.[\w.]+) (\d+) (\d+) (\d+)\s*$")
TAIL = re.compile(r"SMP_BENCH_TAIL: ((?:kernel|program_on_cpu\d)\.[\w.]+) (\d+) (\d+) (\d+) (\d+)\s*$")
SIZE = re.compile(r"SMP_BENCH_SIZE: (kernel\.[\w.]+) (\d+)\s*$")
FAILURES = ("SMP_BENCH: NOT_MEASURED", "SMP_BENCH: INCOMPLETE", "VM_CLIENT_FAILED",
            "does not answer", "PANIC")
FAILURE_DRAIN_SECONDS = 3


def parse_output(output: str) -> dict:
    """Returns {operation: (min, median, max)} in nanoseconds."""
    result = {}
    for line in output.splitlines():
        found = [mark for mark in FAILURES if mark in line]
        if found:
            raise ValueError(f"the guest reported a failure: {line.strip()}")
        match = LINE.search(line)
        if not match:
            continue
        name = match.group(1)
        if name.startswith("program") and any(op.startswith("kernel") for op in result):
            raise ValueError("a program measured at the same time as the kernel")
        if name in result:
            raise ValueError(f"{name} was reported twice")
        values = tuple(int(match.group(i)) for i in (2, 3, 4))
        if not values[0] <= values[1] <= values[2]:
            raise ValueError(f"{name} is not in order: {values}")
        result[name] = values
    if not result:
        raise ValueError("no measurement found")
    return result


def parse_sizes(output: str) -> dict:
    """Returns {part: bytes}. They do not depend on the boot."""
    return {match.group(1): int(match.group(2))
            for match in map(SIZE.search, output.splitlines()) if match}


def parse_tails(output: str) -> dict:
    """Returns {operation: (samples, p50, p95, p99)}, in nanoseconds, of single operations."""
    return {match.group(1): tuple(int(match.group(i)) for i in range(2, 6))
            for match in map(TAIL.search, output.splitlines()) if match}


def join_tails(boots: list) -> dict:
    """The median of the boots for each part of the samples"""
    return {name: {"samples": boots[0][name][0],
                   **{f"{part}_ns": int(statistics.median(boot[name][i] for boot in boots))
                      for i, part in enumerate(("p50", "p95", "p99"), 1)}}
            for name in boots[0] if all(name in boot for boot in boots)}


def summarize(boots: list) -> dict:
    """Joins the boots of one configuration. All must have measured the same operations."""
    names = boots[0].keys()
    if any(boot.keys() != names for boot in boots):
        raise ValueError("the boots did not measure the same operations")
    summary = {}
    for name in names:
        medians = [boot[name][1] for boot in boots]
        summary[name] = {
            "min_ns": min(boot[name][0] for boot in boots),
            "median_ns": int(statistics.median(medians)),
            "median_of_boots_ns": medians,
            "max_ns": max(boot[name][2] for boot in boots),
        }
    return summary


def with_cpus(command: list, cpus: int) -> list:
    command = list(command)
    if "-smp" in command:
        command[command.index("-smp") + 1] = str(cpus)
    elif cpus > 1:
        command.extend(["-smp", str(cpus)])
    return command


def with_cpu_model(command: list, model: str) -> list:
    command = list(command)
    command[command.index("-cpu") + 1] = model
    return command


def counting_instructions(command: list) -> list:
    """One nanosecond passes for each instruction, and the CPUs of the guest run in turn."""
    command = list(command)
    while "-accel" in command:
        at = command.index("-accel")
        del command[at:at + 2]
    return [*command, "-icount", "shift=0,sleep=off"]


def cpu_text(cpus: int) -> str:
    return "1 CPU" if cpus == 1 else f"{cpus} CPUs"


def read_until(command: list, finished, failures: tuple, timeout: int, log: Path) -> tuple:
    """Boots until finished(output) is true. Returns what the guest wrote, and whether it was."""
    process = subprocess.Popen(command, cwd=REPO, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               errors="replace")
    watchdog = threading.Timer(timeout, process.kill)
    watchdog.start()
    lines = []
    done = False
    try:
        for line in process.stdout:
            lines.append(line)
            if any(mark in line for mark in failures):
                # Keep what the guest still says about it
                watchdog.cancel()
                watchdog = threading.Timer(FAILURE_DRAIN_SECONDS, process.kill)
                watchdog.start()
            if "BENCH" in line and finished("".join(lines)):
                done = True
                break
    finally:
        watchdog.cancel()
        process.kill()
        process.wait()
        log.write_text("".join(lines), encoding="utf-8")
    return "".join(lines), done


def boot(command: list, programs: bool, timeout: int, log: Path) -> tuple:
    output, done = read_until(
        command, lambda text: "SMP_BENCH: COMPLETE" in text
        and (not programs or "USER_INIT: BENCHMARK_OK" in text), FAILURES, timeout, log)
    result = parse_output(output)
    if not done:
        raise ValueError(f"the benchmark did not finish within {timeout} s, see {log}")
    return result, parse_sizes(output), parse_tails(output)


def build_command(name: str, target: Path = None) -> tuple:
    """Builds a target. Returns the command that boots it, and the directory of the build."""
    from tools.build.paths import get_manifest_dir
    from tools.build.target_resolver import resolve_yaml_target
    from tools.run.runner_qemu import build_qemu_command, load_run_manifest

    target = target or REPO / "delivery/targets/qemu" / f"{name}.yaml"
    for action in ("build", "package"):
        subprocess.run([sys.executable, "tools/build.py", action, "--target-yaml", str(target)],
                       cwd=REPO, check=True, stdout=subprocess.DEVNULL)
    directory = get_manifest_dir(resolve_yaml_target(target), REPO)
    manifest = load_run_manifest(directory / "run-manifest.json")
    return build_qemu_command(manifest, "headless"), directory


def run_target(name: str, cpu_counts: list, boots: int, timeout: int, output: Path,
               instructions: bool = False) -> list:
    command, _ = build_command(name)
    if instructions:
        command = counting_instructions(command)
    results = []
    for cpus in cpu_counts:
        runs, tails = [], []
        for number in range(boots):
            started = time.monotonic()
            log = output / f"{name}-{cpus}cpu-{number}.log"
            run, sizes, tail = boot(with_cpus(command, cpus), TARGETS[name], timeout, log)
            runs.append(run)
            tails.append(tail)
            print(f"{name}, {cpu_text(cpus)}, boot {number + 1} of {boots}: "
                  f"{time.monotonic() - started:.0f} s", flush=True)
        results.append({"target": name, "cpus": cpus, "boots": boots,
                        "operations": summarize(runs), "tails": join_tails(tails),
                        "sizes": sizes})
    return results


def as_table(results: list) -> str:
    """One table for each target: the median, and the range of the medians of the boots."""
    text = []
    for name in dict.fromkeys(result["target"] for result in results):
        columns = [result for result in results if result["target"] == name]
        operations = dict.fromkeys(op for result in columns for op in result["operations"])
        text += [f"### {name}", "",
                 "| Operation (µs) | " + " | ".join(cpu_text(c["cpus"]) for c in columns) + " |",
                 "|---|" + "---:|" * len(columns)]
        for operation in operations:
            cells = []
            for column in columns:
                values = column["operations"].get(operation)
                if values is None:
                    cells.append("-")
                    continue
                medians = values["median_of_boots_ns"]
                cells.append(f"{values['median_ns'] / 1000:.1f} "
                             f"({min(medians) / 1000:.1f} to {max(medians) / 1000:.1f})")
            text.append(f"| `{operation}` | " + " | ".join(cells) + " |")
        tails = columns[-1].get("tails")
        if tails:
            text += ["", f"Single operations with {cpu_text(columns[-1]['cpus'])}, each with one "
                     "reading of the clock:", "",
                     "| Operation (µs) | Samples | p50 | p95 | p99 | Largest of all boots |",
                     "|---|---:|---:|---:|---:|---:|",
                     *(f"| `{operation}` | {tail['samples']} | " + " | ".join(
                         f"{tail[part] / 1000:.1f}" for part in ("p50_ns", "p95_ns", "p99_ns"))
                       + f" | {columns[-1]['operations'][operation]['max_ns'] / 1000:.1f} |"
                       for operation, tail in tails.items())]
        sizes = columns[-1].get("sizes")
        if sizes:
            text += ["", "| Memory | Bytes |", "|---|---:|",
                     *(f"| `{part}` | {size} |" for part, size in sizes.items())]
        text.append("")
    return "\n".join(text)


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        try:
            sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", action="append", choices=sorted(TARGETS),
                        help="may be given several times; all targets if left out")
    parser.add_argument("--cpus", type=int, action="append",
                        help="number of CPUs, may be given several times; 1 and 4 if left out")
    parser.add_argument("--boots", type=int, default=3)
    parser.add_argument("--instructions", action="store_true",
                        help="let one nanosecond pass for each instruction, so that the numbers "
                             "are 1000 instructions instead of µs")
    parser.add_argument("--timeout", type=int, default=180, help="seconds for each boot")
    parser.add_argument("--output", type=Path, default=Path("build/bench-results"))
    args = parser.parse_args()
    if args.boots <= 0 or args.timeout <= 0:
        parser.error("--boots and --timeout must be positive")
    output = (REPO / args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    results = []
    try:
        for name in args.target or TARGETS:
            default_cpus = [1, TARGET_MAX_CPUS.get(name, 4)]
            results += run_target(name, args.cpus or default_cpus, args.boots, args.timeout, output,
                                  args.instructions)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"SMP benchmark failed: {error}", file=sys.stderr)
        return 1
    commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True,
                            text=True, check=False).stdout.strip()
    record = {"scope": SCOPE, "commit": commit, "host": platform.machine(),
              "instructions": args.instructions, "results": results}
    (output / "smp_bench.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    table = as_table(results)
    if args.instructions:
        table = table.replace("(µs)", "(1000 instructions)")
    (output / "smp_bench.md").write_text(f"{SCOPE}\n\n{table}", encoding="utf-8")
    print(table)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
