#!/usr/bin/env python3
"""Compare the speed of this tree with that of another commit, on the same machine.

Both versions are built and booted in turn, because numbers from another machine or another day
say nothing. The exit status is 1 if an operation became slower. The programs that measure are
those of each version, so operations that only one of them has are left out.

--instructions lets the emulator count one nanosecond for each instruction instead. The numbers
then hardly differ between boots, and tell whether a small difference in time is more work for the
kernel or comes from where the code and the data lie. The emulator then runs the CPUs of the guest
in turn, so operations that need more than one CPU are left out.
"""

import argparse
import json
import re
import statistics
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
ARCHS = ("x86_64", "arm64", "riscv64")
SUITES = ("linux", "native")
NEEDS_SEVERAL_CPUS = re.compile(r"other_cpu|all_cpus|away|there_and_back|load\.|threads_")

# Runs in the tree that it measures, with the tools of that tree
MEASURE = """
import json, sys
from pathlib import Path
tree, suite, arch, timeout, instructions, log, result = sys.argv[1:]
sys.path[:0] = [tree, tree + "/tools/bench", tree + "/tools"]
import tools.bench.run_arch_comparison as bench
if instructions == "1":
    import tools.run.runner_qemu as runner
    usual = runner.build_qemu_command
    def counting(*arguments, **named):
        command = usual(*arguments, **named)
        while "-accel" in command:
            at = command.index("-accel")
            del command[at:at + 2]
        return [*command, "-icount", "shift=0,sleep=off"]
    bench.build_qemu_command = runner.build_qemu_command = counting
log = Path(log)
if suite == "linux":
    target = bench.LINUX_PERSONALITY_TARGETS[arch]
    values = bench.run_bharat_linux_personality(arch, target, int(timeout), log)
else:
    log.mkdir(parents=True, exist_ok=True)
    run = bench.run_smp_target(bench.NATIVE_TARGETS[arch][0], [4], 1, int(timeout), log)
    values = {name: value["median_ns"] / 1000 for name, value in run[0]["operations"].items()}
Path(result).write_text(json.dumps(values))
"""


def judge(before: list, after: list, limit: float) -> str:
    """The medians of the boots of both versions. A change counts only if it is larger than the
    limit and no boot of one version is as fast as a boot of the other."""
    ratio = ratio_of(before, after)
    if ratio >= limit and min(after) > max(before):
        return "slower"
    if ratio <= 1 / limit and max(after) < min(before):
        return "faster"
    return ""


def ratio_of(before: list, after: list) -> float:
    old = statistics.median(before)
    return statistics.median(after) / old if old > 0 else 1.0


def compare(before: list, after: list, limit: float) -> dict:
    """Each list holds one {operation: µs} for each boot."""
    names = [name for name in before[0] if all(name in boot for boot in before + after)]
    result = {}
    for name in names:
        old, new = [boot[name] for boot in before], [boot[name] for boot in after]
        result[name] = {"before": old, "after": new, "ratio": ratio_of(old, new),
                        "verdict": judge(old, new, limit)}
    return result


def as_table(title: str, result: dict, unit: str = "µs") -> str:
    lines = [f"### {title}", "", f"| Operation ({unit}) | Before | After | After / before | |",
             "|---|---:|---:|---:|---|"]
    for name, row in result.items():
        lines.append(f"| `{name}` | {statistics.median(row['before']):.2f} | "
                     f"{statistics.median(row['after']):.2f} | {row['ratio']:.2f} | "
                     f"{row['verdict']} |")
    return "\n".join([*lines, ""])


def git(*arguments: str, cwd: Path = REPO) -> str:
    return subprocess.run(["git", *arguments], cwd=cwd, check=True, capture_output=True,
                          text=True).stdout.strip()


def other_tree(revision: str) -> Path:
    """A working tree of the other commit, which stays so that the next build is quick."""
    commit = git("rev-parse", "--verify", f"{revision}^{{commit}}")
    tree = REPO / "build/bench-other-tree"
    if tree.exists():
        git("checkout", "--quiet", "--detach", commit, cwd=tree)
    else:
        git("worktree", "prune")
        git("worktree", "add", "--quiet", "--detach", str(tree), commit)
    return tree


def measure(tree: Path, suite: str, arch: str, timeout: int, instructions: bool,
            name: Path) -> dict:
    result = name.with_suffix(".json")
    result.unlink(missing_ok=True)
    log = name if suite == "native" else name.with_suffix(".log")
    subprocess.run([sys.executable, "-c", MEASURE, str(tree), suite, arch, str(timeout),
                    str(int(instructions)), str(log), str(result)], cwd=tree, check=True)
    return json.loads(result.read_text())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--against", default="origin/developer", help="the commit to compare with")
    parser.add_argument("--arch", action="append", choices=ARCHS,
                        help="may be given several times; x86_64 if left out")
    parser.add_argument("--suite", action="append", choices=SUITES,
                        help="may be given several times; both if left out")
    parser.add_argument("--instructions", action="store_true",
                        help="count instructions instead of the time")
    parser.add_argument("--boots", type=int, help="of each version; 3, or 1 with --instructions")
    parser.add_argument("--limit", type=float,
                        help="how many times slower an operation may be; 1.3, or 1.05 with "
                             "--instructions")
    parser.add_argument("--timeout", type=int, default=180, help="seconds for each boot")
    parser.add_argument("--output", type=Path, default=Path("build/bench-results/diff"))
    args = parser.parse_args()
    if args.boots is None:
        args.boots = 1 if args.instructions else 3
    if args.limit is None:
        args.limit = 1.05 if args.instructions else 1.3
    if args.boots <= 0 or args.timeout <= 0 or args.limit <= 1:
        parser.error("--boots and --timeout must be positive, and --limit more than 1")
    output = (REPO / args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    record, tables = {}, []
    try:
        trees = {"before": other_tree(args.against), "after": REPO}
        for arch in args.arch or ["x86_64"]:
            for suite in args.suite or SUITES:
                runs = {"before": [], "after": []}
                for boot in range(args.boots):
                    for version, tree in trees.items():
                        print(f"{arch}, {suite}, {version}, boot {boot + 1} of {args.boots}",
                              flush=True)
                        runs[version].append(measure(tree, suite, arch, args.timeout,
                                                     args.instructions, output / f"{arch}-{suite}-{version}-{boot}"))
                result = compare(runs["before"], runs["after"], args.limit)
                if args.instructions:
                    result = {name: row for name, row in result.items()
                              if not NEEDS_SEVERAL_CPUS.search(name)}
                record[f"{arch}.{suite}"] = result
                tables.append(as_table(f"{arch}, {suite}", result,
                                       "1000 instructions" if args.instructions else "µs"))
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"The comparison failed: {error}", file=sys.stderr)
        return 2
    (output / "bench_diff.json").write_text(json.dumps(record, indent=2) + "\n")
    (output / "bench_diff.md").write_text("\n".join(tables))
    print("\n".join(tables))
    slower = [f"{part} {name} ({row['ratio']:.2f} times)" for part, result in record.items()
              for name, row in result.items() if row["verdict"] == "slower"]
    print("Slower: " + (", ".join(slower) if slower else "nothing"))
    return 1 if slower else 0


if __name__ == "__main__":
    raise SystemExit(main())
