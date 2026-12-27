"""Compares a built image with its pack: what is in it, what is not, and how big it is.

The answer goes to pack-report.json beside the other manifests. Only a smoke run that saw the
lines of the boot contract can set the rest of the report (record_run).
"""

import json
import re
import struct
import subprocess
from pathlib import Path

PASS, FAIL, NOT_RUN = "PASS", "FAIL", "NOT_RUN"
REPORT_NAME = "pack-report.json"

# The lines of a boot that show each thing a pack can demand
RUN_CHECKS = {
    "boot": (),  # the whole boot contract of the target
    "services_running": ("RT_PROGRAMS: RUNNING", "USER_INIT: SERVICE_GRAPH_COMPLETE"),
    "isolation": ("RT_PROGRAMS: ISOLATED",),
    "restart": ("RT_PROGRAMS: RESTARTED",),
}

MODULE_MAGIC = 0xB4A2D1A5
MODULE_HEADER = struct.Struct("<IIIIIIIIIII32s32s20s")
ALLOCATED, NO_BITS = 0x2, 8


class ImageProblem(ValueError):
    """The image is not what the pack says."""


def wrong_switches(cache_text: str, switches: dict) -> list:
    """Switches that the build configuration changed (CMake policies can force them)."""
    cache = dict(re.findall(r"^([A-Za-z0-9_]+):[A-Z]+=(.*)$", cache_text, re.MULTILINE))
    on = ("ON", "TRUE", "1", "YES")

    def same(value: str, wanted: str) -> bool:
        return (value.upper() in on) == (wanted == "ON") if wanted in ("ON", "OFF") else value == wanted

    return [f"{name} is {cache.get(name, 'missing')}, the pack says {state}"
            for name, state in sorted(switches.items()) if not same(cache.get(name, ""), state)]


_LINKED = re.compile(r"(?:^|[\s/])(?:lib([\w.+-]+)\.a\(([^)\s]+)\)|((?:[\w.+-]+/)*CMakeFiles/\S+?\.(?:obj|o)))(?=[:)\s]|$)",
                     re.MULTILINE)


def linked_sources(map_text: str, commands: list, repo_root: Path) -> set:
    """The source files whose object files are in the kernel, relative to the repository.

    commands is the output of "ninja -t compdb".
    """
    by_output, by_member = {}, {}
    for command in commands:
        output = command.get("output", "")
        library = re.search(r"CMakeFiles/([^/]+)\.dir/", output)
        if not library:
            continue
        source = Path(command["directory"], command["file"]).resolve()
        if source.is_relative_to(repo_root.resolve()):
            name = source.relative_to(repo_root.resolve()).as_posix()
            by_output[output] = name
            by_member[(library.group(1), output.rsplit("/", 1)[1])] = name
    sources, unknown = set(), set()
    for library, member, output in _LINKED.findall(map_text):
        name = by_output.get(output) if output else by_member.get((library, member))
        if name:
            sources.add(name)
        else:
            unknown.add(output or f"lib{library}.a({member})")
    if unknown:
        raise ImageProblem(f"the kernel map names unknown object files: {', '.join(sorted(unknown)[:5])}")
    if not sources:
        raise ImageProblem("the kernel map names no object files")
    return sources


def compare_parts(parts: dict, sources: set) -> tuple:
    """(problems, parts proven absent, parts whose absence only the switch shows)"""
    problems, absent, switch_only = [], [], []
    for name, part in sorted(parts.items()):
        found = sorted(source for source in sources for own in part["sources"]
                       if source == own or source.startswith(own + "/"))
        if part["included"]:
            if not found:
                problems.append(f"{name}: belongs to the image, but none of its files is in the kernel")
        elif part["shares_files"]:
            switch_only.append(name)
        elif found:
            problems.append(f"{name}: must not be in the image, but the kernel has {found[0]}")
        else:
            absent.append(name)
    return problems, absent, switch_only


def module_names(bundle: bytes) -> list:
    """The programs in the boot module file."""
    names, offset = [], 0
    while offset < len(bundle):
        if offset + MODULE_HEADER.size > len(bundle):
            raise ImageProblem("the boot module file is cut off")
        header = MODULE_HEADER.unpack_from(bundle, offset)
        if header[0] != MODULE_MAGIC or header[2] < MODULE_HEADER.size:
            raise ImageProblem("the boot module file is damaged")
        names.append(header[12].rstrip(b"\0").decode("utf-8"))
        offset += header[4] + header[5]
    return names


def elf_sizes(elf: bytes) -> dict:
    """What the kernel needs, in bytes: in the file, and in RAM including cleared memory."""
    if elf[:4] != b"\x7fELF" or elf[5] != 1:
        raise ImageProblem("the kernel is not a little-endian ELF file")
    if elf[4] == 2:
        table, entry_size, count = (*struct.unpack_from("<Q", elf, 40), *struct.unpack_from("<HH", elf, 58))
        layout, positions = "<IIQQQQ", (1, 2, 5)
    else:
        table, entry_size, count = (*struct.unpack_from("<I", elf, 32), *struct.unpack_from("<HH", elf, 46))
        layout, positions = "<IIIIII", (1, 2, 5)
    stored = cleared = 0
    for index in range(count):
        values = struct.unpack_from(layout, elf, table + index * entry_size)
        kind, flags, size = (values[position] for position in positions)
        if flags & ALLOCATED:
            if kind == NO_BITS:
                cleared += size
            else:
                stored += size
    return {"kernel_file_bytes": stored, "kernel_ram_bytes": stored + cleared}


def too_big(sizes: dict, budget: dict) -> list:
    return [f"{name}: {sizes[f'{name}_bytes']} bytes, the pack allows {budget[f'{name}_kib']} KiB"
            for name in ("kernel_file", "kernel_ram")
            if f"{name}_kib" in budget and sizes[f"{name}_bytes"] > budget[f"{name}_kib"] * 1024]


def check_configuration(answer: dict, build_dir: Path) -> None:
    """After CMake ran and before anything is compiled."""
    wrong = wrong_switches((build_dir / "CMakeCache.txt").read_text(encoding="utf-8"),
                           answer["build"]["switches"])
    if wrong:
        raise ImageProblem("the build does not follow the pack:\n  - " + "\n  - ".join(wrong))


def check_image(target_name: str, answer: dict, root_program: str, module_ids: dict, kernel: Path,
                modules: Path, build_dir: Path, report: Path, repo_root: Path) -> None:
    """Writes the report. Raises ImageProblem if the image differs from the pack."""
    report.unlink(missing_ok=True)
    commands = json.loads(subprocess.run(["ninja", "-C", str(build_dir), "-t", "compdb"], check=True,
                                         capture_output=True, text=True).stdout)
    sources = linked_sources(kernel.with_name("kernel.map").read_text(encoding="utf-8", errors="replace"),
                             commands, repo_root)
    part_problems, absent, switch_only = compare_parts(answer["image"], sources)

    expected = {f"services/{root_program}"} | {f"services/{module_ids[name]}"
                                               for name in answer["build"]["services"]}
    present = module_names(modules.read_bytes())
    if sorted(present) != sorted(expected):
        part_problems.append(f"programs: the image has {', '.join(sorted(present))}, "
                             f"the pack says {', '.join(sorted(expected))}")

    sizes = elf_sizes(kernel.read_bytes())
    size_problems = too_big(sizes, answer["resource_budgets"]["allowed"])
    results = {"excluded_parts_absent": FAIL if part_problems else PASS,
               "size_budget": FAIL if size_problems else PASS}
    report.write_text(json.dumps({
        "target": target_name,
        "pack": answer["requested_pack"],
        "product": answer["product"],
        "pack_result_sha256": answer["result_sha256"],
        "simulated_board": answer["simulated_board"],
        "programs": sorted(present),
        "parts_absent": absent,
        "parts_off_by_switch_only": switch_only,
        "sizes": sizes,
        "size_budget": {name: value for name, value in answer["resource_budgets"]["allowed"].items()
                        if name.startswith("kernel_")},
        "problems": part_problems + size_problems,
        "validation": {name: results.get(name, NOT_RUN) for name in answer["validation"]},
        "qualification": "FAILED" if part_problems or size_problems else NOT_RUN,
    }, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    if part_problems or size_problems:
        raise ImageProblem("the image is not what the pack says:\n  - "
                           + "\n  - ".join(part_problems + size_problems))
    print(f"[Pack] {answer['requested_pack']}: {len(present)} programs, {len(absent)} parts proven "
          f"absent, kernel {sizes['kernel_file_bytes'] // 1024} KiB in the file and "
          f"{sizes['kernel_ram_bytes'] // 1024} KiB of RAM; report in {report}")


def record_run(report_path: Path, target_name: str, passed: bool, seen: set) -> bool:
    """Adds a finished smoke run to the report. False if something that the pack demands failed."""
    report = json.loads(report_path.read_text(encoding="utf-8"))
    if report["target"] != target_name:
        raise ImageProblem(f"{report_path} belongs to {report['target']}")
    for name in report["validation"]:
        if name in RUN_CHECKS:
            lines = RUN_CHECKS[name]
            shown = passed and (not lines or not seen.isdisjoint(lines))
            report["validation"][name] = PASS if shown else FAIL
    complete = not report["problems"] and set(report["validation"].values()) == {PASS}
    where = "SIMULATION" if report["simulated_board"] else "HARDWARE"
    report["qualification"] = f"PASSED_IN_{where}" if complete else "FAILED"
    report_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"[Pack] {report['pack']}: {report['qualification']} "
          + ", ".join(f"{name} {state}" for name, state in sorted(report["validation"].items())))
    return complete
