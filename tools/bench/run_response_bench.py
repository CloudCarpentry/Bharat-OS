#!/usr/bin/env python3
"""Measure how soon real-time programs run on four CPUs, and what keeps them waiting.

Boots one target for each execution mode: general purpose, mixed and real time. A program with a
real-time priority is woken 1,000 times by another CPU and works in 500 periods with a time budget,
first alone and then beside ordinary programs. A third pass records how long the kernel keeps
interrupts off, holds spinlocks and stays in the kernel without letting another thread run.
At the end, such a program asks a service of lower priority 200 times in each of six cases.

The load can be made smaller or larger. Ordinary programs beside the measured one only (--load-cpus 1)
show the kernel's own work: where several CPUs compute, the emulator lets a CPU that waits for the
others, as in the flush of a TLB, wait for their turns as well. Much memory (--load-kib) shows what
grows with the size of a request.

These are observations in an emulator. They are no guarantee of a worst case, and no hardware
performance: the host may stop a CPU of the guest at any time. Compare numbers of one run only.
"""

import argparse
import bisect
import json
import platform
import re
import shutil
import statistics
import subprocess
import sys
from pathlib import Path

import yaml

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO))

from tools.bench.run_smp_bench import (  # noqa: E402
    FAILURES, build_command, counting_instructions, join_tails, parse_output, parse_tails, read_until,
    summarize, with_cpu_model, with_cpus)

TARGETS = {
    "arm64_desktop_response_bench": "General purpose",
    "arm64_edge_response_bench": "Mixed",
    "arm64_rtos_response_bench": "Real time",
}
# The fair policy of the general-purpose system has no time budgets, and so no periods
WITHOUT_PERIODS = {"arm64_desktop_response_bench"}
CPUS = 4
SCOPE = ("Emulator measurements (QEMU without hardware virtualization): observed values of these "
         "boots, no guaranteed worst case and no hardware performance")
COUNTED = ("Counted instructions (QEMU, one nanosecond for each, the CPUs of the guest in turn): shows how "
           "much work something is, and is no time of any processor")
EVERY_LOAD = ([0, 1, 2, 3], 64)  # the CPUs with an ordinary program, and the KiB that each one uses
PHASES = ("quiet", "loaded", "recorded")
WAITS = {"wake": "Woken by another CPU",
         "period": "Start of a period"}
# A program with a real-time priority on CPU 1 asks a service of lower priority
REQUEST_PLACES = {"same_cpu": "the same CPU", "other_cpu": "another CPU"}
REQUEST_CASES = {"alone": "nothing", "middle": "a program between the two priorities, on the CPU of the service",
                 "others": "three programs of low priority that ask it all the time"}
# With which build options
REQUEST_OPTIONS = {"urgent": ("BHARAT_IPC_URGENT_REQUESTS",),
                   "caller_pays": ("BHARAT_IPC_URGENT_REQUESTS", "BHARAT_IPC_CALLER_PAYS")}
REQUESTS = {f"request.{where}.{case}": (place, beside) for where, place in REQUEST_PLACES.items()
            for case, beside in REQUEST_CASES.items()}
HOLDS = {"interrupts_off": "Interrupts off", "lock_held": "Spinlock held",
         "in_kernel": "In the kernel without a thread switch"}
# What a program with a real-time priority pays for although it did not ask for it
TAKEN = {"tick": "A tick", "event": "The timer between two ticks",
         "message": "A message of another CPU", "device": "A device",
         "window": "All of these in 10 ms", "over_budget": "Ran on after its budget was used up",
         "late_start": "Ran again after the start of its period"}
HOLD = re.compile(r"RESPONSE_BENCH_HOLD: (\w+) (\d+) (\d+) (\d+) (\d+) (\d+) ([0-9a-f]+)\s*$")
MISSED = re.compile(r"RESPONSE_BENCH_MISSED: (\w+) (\d+)\s*$")
LOAD = re.compile(r"RESPONSE_BENCH_LOAD: cpus (\d+)\s*$")
COMPLETE = "RESPONSE_BENCH: COMPLETE"
FAILED = "RESPONSE_BENCH: FAILED"
# As in hold_times.c
REASONS = {0x1000: "an interrupt", 0x1001: "a fault",
           0x1002: "a thread that had waited in the kernel"}


def parse_response(output: str, periods: bool) -> dict:
    """Everything that one boot reported. Raises ValueError if a part is missing."""
    lines = output.splitlines()
    failed = [line.strip() for line in lines if FAILED in line]
    if failed:
        raise ValueError(f"the guest reported a failure: {failed[0]}")
    if not any(COMPLETE in line for line in lines):
        raise ValueError("the benchmark did not finish")
    result = {"operations": parse_output(output), "tails": parse_tails(output),
              "missed": {}, "holds": {}, "loaded_cpus": None}
    for line in lines:
        if match := MISSED.search(line):
            result["missed"][match.group(1)] = int(match.group(2))
        elif match := LOAD.search(line):
            mask = int(match.group(1))
            result["loaded_cpus"] = [cpu for cpu in range(32) if mask >> cpu & 1]
        elif match := HOLD.search(line):
            samples, *times = (int(match.group(i)) for i in range(2, 7))
            # No device interrupts these CPUs today, and without budgets nobody uses one up
            may_be_none = {"device"} if periods else {"device", "event", "over_budget", "late_start"}
            if (samples == 0 and match.group(1) not in may_be_none) or times != sorted(times):
                raise ValueError(f"not possible: {line.strip()}")
            result["holds"][match.group(1)] = {
                "samples": samples, "p50_ns": times[0], "p95_ns": times[1], "p99_ns": times[2],
                "longest_ns": times[3], "where": int(match.group(7), 16)}

    waits = [wait for wait in WAITS if periods or wait != "period"]
    expected = {f"program_on_cpu1.{wait}.{phase}" for wait in waits for phase in PHASES}
    expected |= {f"program_on_cpu1.{request}" for request in REQUESTS}
    for part, found, wanted in (
            ("times", result["operations"].keys(), expected),
            ("tails", result["tails"].keys(), expected),
            ("holds", result["holds"].keys(), {*HOLDS, *TAKEN}),
            ("missed periods", result["missed"].keys(), set(PHASES) if periods else set())):
        if set(found) != wanted:
            raise ValueError(f"{part}: expected {sorted(wanted)}, got {sorted(found)}")
    if not result["loaded_cpus"] or 1 not in result["loaded_cpus"]:
        raise ValueError("no ordinary program ran on the CPU of the measured one")
    return result


def read_symbols(elf: Path) -> list:
    """[(address, name)] of the functions, in order"""
    tool = next((path for path in map(shutil.which, ("llvm-nm", "nm")) if path), None)
    if not tool:
        return []
    listing = subprocess.run([tool, "--defined-only", str(elf)], capture_output=True, text=True,
                             check=False).stdout
    rows = (line.split() for line in listing.splitlines())
    return sorted((int(row[0], 16), row[2]) for row in rows if len(row) == 3 and row[1] in "tT")


def place(kind: str, where: int, symbols: list) -> str:
    """What held the longest, in words"""
    if kind == "in_kernel":
        if where >= 0x10000:
            return f"capability operation {where - 0x10000}"
        return REASONS.get(where, f"system call {where}")
    at = bisect.bisect_right(symbols, (where, "\x7f")) - 1
    if at < 0:
        return hex(where)
    name = symbols[at][1]
    # Interrupts were off from the entry into the kernel until the return to the program
    return "a whole visit to the kernel" if name in (
        "__wrap_trap_handle", "__wrap_bh_syscall_entry_dispatch", "__wrap_arch_enter_user") else name


def join_holds(boots: list, symbols: list) -> dict:
    joined = {}
    for kind in (*HOLDS, *TAKEN):
        found = [boot["holds"][kind] for boot in boots]
        longest = max(found, key=lambda hold: hold["longest_ns"])
        joined[kind] = {
            "samples": sum(hold["samples"] for hold in found),
            **{part: int(statistics.median(hold[part] for hold in found))
               for part in ("p50_ns", "p95_ns", "p99_ns")},
            "longest_ns": longest["longest_ns"],
            "longest_in": place(kind, longest["where"], symbols)}
    return joined


def with_changes(name: str, output: Path, load: tuple = EVERY_LOAD, requests: str = "") -> Path:
    """A target with another load or option, which has a name and so a build directory of its own"""
    target = yaml.safe_load((REPO / "delivery/targets/qemu" / f"{name}.yaml").read_text(encoding="utf-8"))
    if load != EVERY_LOAD:
        cpus, kib = load
        target["name"] += f"_cpus{''.join(map(str, cpus))}_{kib}kib"
        target["build"]["cmake_defs"].update(BHARAT_RESPONSE_LOAD_CPUS=str(sum(1 << cpu for cpu in cpus)),
                                             BHARAT_RESPONSE_LOAD_KIB=str(kib))
    if requests:
        target["name"] += f"_{requests}"
        target["build"]["cmake_defs"].update(dict.fromkeys(REQUEST_OPTIONS[requests], "ON"))
    path = output / f"{target['name']}.yaml"
    path.write_text(yaml.safe_dump(target, sort_keys=False), encoding="utf-8")
    return path


def run_profile(name: str, boots: int, timeout: int, output: Path, cpu_model: str = "",
                counts: bool = False, load: tuple = EVERY_LOAD, requests: str = "") -> dict:
    command, directory = build_command(
        name, None if load == EVERY_LOAD and not requests
        else with_changes(name, output, load, requests))
    command = with_cpus(command, CPUS)
    if cpu_model:
        command = with_cpu_model(command, cpu_model)
    if counts:
        command = counting_instructions(command)
    results = []
    for number in range(boots):
        log = output / f"{name}-{number}.log"
        text, _ = read_until(command, lambda seen: COMPLETE in seen, (*FAILURES, FAILED), timeout, log)
        try:
            results.append(parse_response(text, name not in WITHOUT_PERIODS))
        except ValueError as error:
            raise ValueError(f"{name}, boot {number + 1}: {error}, see {log}") from error
        print(f"{name}, boot {number + 1} of {boots}: complete", flush=True)
    elf = directory.parent / "kernel/kernel.elf"
    return {"target": name, "profile": TARGETS[name], "cpus": CPUS, "boots": boots,
            "loaded_cpus": results[0]["loaded_cpus"], "load_kib": load[1],
            "request_options": list(REQUEST_OPTIONS.get(requests, ())),
            "operations": summarize([result["operations"] for result in results]),
            "tails": join_tails([result["tails"] for result in results]),
            "missed": {phase: sum(result["missed"].get(phase, 0) for result in results)
                       for phase in PHASES},
            "holds": join_holds(results, read_symbols(elf) if elf.is_file() else [])}


def microseconds(ns: int) -> str:
    return f"{ns / 1000:,.0f}" if ns >= 100_000 else f"{ns / 1000:.1f}"


def as_table(results: list) -> str:
    text = ["### Response of a program with a real-time priority, in µs", "",
            "| Profile | What | Other programs | p50 | p95 | p99 | Largest |",
            "|---|---|---|---:|---:|---:|---:|"]
    for result in results:
        for wait, title in WAITS.items():
            for phase, others in (("quiet", "none"), ("loaded", "on CPUs " + ", ".join(
                    map(str, result["loaded_cpus"])))):
                name = f"program_on_cpu1.{wait}.{phase}"
                if name not in result["tails"]:
                    continue
                tail = result["tails"][name]
                cells = [tail["p50_ns"], tail["p95_ns"], tail["p99_ns"],
                         result["operations"][name]["max_ns"]]
                text.append(f"| {result['profile']} | {title} | {others} | "
                            + " | ".join(map(microseconds, cells)) + " |")
    text += ["", "### Waiting for the answer of a service with a lower priority, in µs", "",
             "| Profile | The service is on | Beside it | p50 | p95 | p99 | Largest |",
             "|---|---|---|---:|---:|---:|---:|"]
    for result in results:
        for request, (where, beside) in REQUESTS.items():
            name = f"program_on_cpu1.{request}"
            tail = result["tails"][name]
            cells = [tail["p50_ns"], tail["p95_ns"], tail["p99_ns"], result["operations"][name]["max_ns"]]
            text.append(f"| {result['profile']} | {where} | {beside} | "
                        + " | ".join(map(microseconds, cells)) + " |")
    text += ["", "### What keeps a thread waiting, beside other programs, in µs", "",
             "| Profile | What | Times | p50 | p95 | p99 | Longest | Longest in |",
             "|---|---|---:|---:|---:|---:|---:|---|"]
    for result in results:
        for kind, title in HOLDS.items():
            hold = result["holds"][kind]
            cells = [hold["p50_ns"], hold["p95_ns"], hold["p99_ns"], hold["longest_ns"]]
            text.append(f"| {result['profile']} | {title} | {hold['samples']:,} | "
                        + " | ".join(map(microseconds, cells)) + f" | {hold['longest_in']} |")
    text += ["", "### What is taken from programs with a real-time priority, in µs", "",
             "| Profile | What | Times | p50 | p95 | p99 | Longest |", "|---|---|---:|---:|---:|---:|---:|"]
    for result in results:
        for kind, title in TAKEN.items():
            hold = result["holds"][kind]
            cells = [microseconds(hold[part]) for part in ("p50_ns", "p95_ns", "p99_ns", "longest_ns")]
            text.append(f"| {result['profile']} | {title} | {hold['samples']:,} | "
                        + (" | ".join(cells) if hold["samples"] else "none | none | none | none") + " |")
    missed = [f"{result['profile']}: {result['missed']['quiet']} alone, {result['missed']['loaded']} "
              "beside other programs"
              for result in results if result["target"] not in WITHOUT_PERIODS]
    text += ["", "Periods that the program finished too late: " + ("; ".join(missed) or "not measured")
             + ".", ""]
    return "\n".join(text)


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--target", action="append", choices=sorted(TARGETS),
                        help="may be given several times; all targets if left out")
    parser.add_argument("--boots", type=int, default=3)
    parser.add_argument("--timeout", type=int, default=300, help="seconds for each boot")
    parser.add_argument("--cpu-model", default="",
                        help="another processor for QEMU than that of the targets, such as neoverse-v1")
    parser.add_argument("--count-instructions", action="store_true",
                        help="one nanosecond for each instruction, so the host does not matter")
    parser.add_argument("--load-cpus", type=int, nargs="+", choices=range(CPUS), default=EVERY_LOAD[0],
                        help="the CPUs with an ordinary program; 1 has to be among them")
    parser.add_argument("--load-kib", type=int, default=EVERY_LOAD[1],
                        help="how much memory each of these takes and gives back at a time")
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--urgent-requests", dest="requests", action="store_const", const="urgent", default="",
                         help="with BHARAT_IPC_URGENT_REQUESTS; not for general purpose")
    options.add_argument("--caller-pays", dest="requests", action="store_const", const="caller_pays",
                         help="the same, and with BHARAT_IPC_CALLER_PAYS. The caller has the time for its "
                              "requests then, and not the service")
    parser.add_argument("--output", type=Path, default=Path("build/response-results"))
    args = parser.parse_args()
    if args.boots <= 0 or args.timeout <= 0:
        parser.error("--boots and --timeout must be positive")
    if 1 not in args.load_cpus or args.load_kib <= 0 or args.load_kib % 4 != 0:
        parser.error("--load-cpus has to contain 1, and --load-kib to be a multiple of 4")
    targets = args.target or [name for name in TARGETS if not (args.requests and name in WITHOUT_PERIODS)]
    if args.requests and WITHOUT_PERIODS.intersection(targets):
        parser.error("--urgent-requests and --caller-pays need a kernel with time budgets")
    load = (sorted(set(args.load_cpus)), args.load_kib)
    output = (REPO / args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    try:
        results = [run_profile(name, args.boots, args.timeout, output, args.cpu_model,
                               args.count_instructions, load, args.requests)
                   for name in targets]
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Response benchmark failed: {error}", file=sys.stderr)
        return 1
    commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO, capture_output=True,
                            text=True, check=False).stdout.strip()
    scope = COUNTED if args.count_instructions else SCOPE
    record = {"scope": scope, "commit": commit, "host": platform.machine(),
              "cpu_model": args.cpu_model or "of the targets", "results": results}
    (output / "response_bench.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    table = f"{scope}. Median of {args.boots} boots; the last time is the largest of all boots.\n\n" \
            + as_table(results)
    (output / "response_bench.md").write_text(table, encoding="utf-8")
    print(table)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
