"""Compares a built image with its pack: what is in it, what is not, and how big it is.

The answer goes to pack-report.json beside the other manifests. Only a smoke run that saw the
lines of the boot contract can set the rest of the report (record_run).
"""

import json
import re
import subprocess
from pathlib import Path

from tools.build.switches import is_on
from tools.pack_resolver import facts
from tools.pack_resolver.artifacts import (
    ImageProblem, kernel_sizes, read_elf, read_map_sizes, read_modules,
)

PASS, FAIL, NOT_RUN = "PASS", "FAIL", "NOT_RUN"
REPORT_NAME = "pack-report.json"
CONFIG_HEADER = Path("generated/include/bharat_config.h")

# The lines of a boot that show each thing a pack can demand
RUN_CHECKS = {
    "boot": (),  # the whole boot contract of the target
    "services_running": ("RT_PROGRAMS: RUNNING", "USER_INIT: SERVICE_GRAPH_COMPLETE"),
    "isolation": ("RT_PROGRAMS: ISOLATED",),
    "restart": ("RT_PROGRAMS: RESTARTED",),
}


def _config_header_state(header_text: str, name: str):
    """What the C files see: True, False, or None if the header does not have the switch."""
    defined = re.findall(rf"^\s*#\s*define\s+{name}\b[ \t]*(\S*)", header_text, re.MULTILINE)
    if defined:
        return defined[-1] != "0"
    return False if re.search(rf"#\s*undef\s+{name}\b", header_text) else None


def wrong_switches(cache_text: str, switches: dict, header_text: str = "") -> list:
    """Switches that the build configuration changed (CMake policies can force them).

    cache_text is CMakeCache.txt, header_text the generated bharat_config.h. A switch that is
    missing or has another value than ON or OFF is an error, also where the pack says OFF.
    """
    cache = {}
    for name, value in re.findall(r"^([A-Za-z0-9_]+):[A-Z]+=(.*)$", cache_text, re.MULTILINE):
        cache.setdefault(name, []).append(value.strip())
    wrong = []
    for name, wanted in sorted(switches.items()):
        values = cache.get(name, [])
        if len(values) != 1:
            wrong.append(f"{name} is {'there twice' if values else 'missing'}, the pack says {wanted}")
            continue
        if wanted not in ("ON", "OFF"):
            if values[0] != wanted:
                wrong.append(f"{name} is {values[0] or 'empty'}, the pack says {wanted}")
            continue
        try:
            state = is_on(values[0], name)
        except ValueError:
            wrong.append(f"{name} is '{values[0]}', which is neither ON nor OFF, the pack says {wanted}")
            continue
        in_header = _config_header_state(header_text, name)
        if state != (wanted == "ON"):
            wrong.append(f"{name} is {values[0]}, the pack says {wanted}")
        elif in_header is not None and in_header != state:
            wrong.append(f"{name} is {'on' if in_header else 'off'} in bharat_config.h, "
                         f"the pack says {wanted}")
    return wrong


_LINKED = re.compile(r"(?:^|[\s/])(?:lib([\w.+-]+)\.a\(([^)\s]+)\)|((?:[\w.+-]+/)*CMakeFiles/\S+?\.(?:obj|o)))(?=[:)\s]|$)",
                     re.MULTILINE)


class SourceFinder:
    """Finds the source file of an object file. commands is the output of "ninja -t compdb"."""

    def __init__(self, commands: list, repo_root: Path):
        self.by_output, self.by_member = {}, {}
        root = repo_root.resolve()
        for command in commands:
            output = command.get("output", "")
            library = re.search(r"CMakeFiles/([^/]+)\.dir/", output)
            if not library:
                continue
            source = Path(command["directory"], command["file"]).resolve()
            if source.is_relative_to(root):
                name = source.relative_to(root).as_posix()
                self.by_output[output] = name
                self.by_member[(library.group(1), output.rsplit("/", 1)[1])] = name

    def find(self, library: str, member: str, output: str) -> str | None:
        return self.by_output.get(output) if output else self.by_member.get((library, member))

    def of_object(self, text: str) -> str | None:
        found = _LINKED.search(text)
        return self.find(*(part or "" for part in found.groups())) if found else None


def linked_sources(map_text: str, finder: SourceFinder) -> set:
    """The source files whose object files are in the kernel, relative to the repository."""
    sources, unknown = set(), set()
    for library, member, output in _LINKED.findall(map_text):
        name = finder.find(library, member, output)
        if name:
            sources.add(name)
        else:
            unknown.add(output or f"lib{library}.a({member})")
    if unknown:
        raise ImageProblem(f"the kernel map names unknown object files: {', '.join(sorted(unknown)[:5])}")
    if not sources:
        raise ImageProblem("the kernel map names no object files")
    return sources


def _belongs_to(source: str, own: str) -> bool:
    return source == own or source.startswith(own + "/")


def part_sizes(parts: dict, objects: dict, finder: SourceFinder, sizes: dict) -> dict:
    """How much of the kernel each part takes: {part: {"file_bytes": ..., "ram_bytes": ...}}

    An object file counts for the part that names it most exactly. Two entries are no parts:
    core_kernel is all code that no part names, linker is what the linker itself adds (merged
    text, the first page tables, padding). All entries together are the size of the kernel.
    """
    owners = sorted(((own, name) for name, part in parts.items()
                     if part["included"] and not part["shares_files"] and not part["in_program"]
                     for own in part["sources"]),
                    key=lambda owner: (-len(owner[0]), owner))
    used = {name: [0, 0] for _, name in owners}
    used.update(core_kernel=[0, 0], linker=[sizes["kernel_file_bytes"], sizes["kernel_ram_bytes"]])
    for text, (in_file, in_ram) in objects.items():
        source = finder.of_object(text)
        if source is None:
            continue  # stays with the linker
        name = next((name for own, name in owners if _belongs_to(source, own)), "core_kernel")
        for index, size in enumerate((in_file, in_ram)):
            used[name][index] += size
            used["linker"][index] -= size
    if min(used["linker"]) < 0:
        raise ImageProblem("the kernel map and the kernel file belong to different builds")
    return {name: {"file_bytes": in_file, "ram_bytes": in_ram}
            for name, (in_file, in_ram) in sorted(used.items())}


def compare_parts(parts: dict, sources: set) -> tuple:
    """(problems, parts proven absent, parts whose absence only the switch shows)"""
    problems, absent, switch_only = [], [], []
    for name, part in sorted(parts.items()):
        found = sorted(source for source in sources for own in part["sources"]
                       if _belongs_to(source, own))
        if part["included"]:
            if not found and not part["in_program"]:
                problems.append(f"{name}: belongs to the image, but none of its files is in the kernel")
        elif part["shares_files"] or part["in_program"]:
            switch_only.append(name)
        elif found:
            problems.append(f"{name}: must not be in the image, but the kernel has {found[0]}")
        else:
            absent.append(name)
    return problems, absent, switch_only


def memory_report(sizes: dict, symbols: dict, programs: dict, stacks: dict) -> dict:
    """Where the RAM goes, in bytes. programs: name -> Elf. stacks: facts.stack_sizes().

    Only what the image fixes is a number. The rest has the reason why it is not known here.
    """
    each = {name: {"file_bytes": elf.file_bytes, "ram_bytes": elf.ram_bytes,
                   "user_stack_bytes": stacks["user"], "kernel_stack_bytes": stacks["kernel"]}
            for name, elf in sorted(programs.items())}
    stack_symbol = symbols.get(stacks["cpu_symbol"])
    if stack_symbol is None:
        raise ImageProblem(f"the kernel map has no {stacks['cpu_symbol']}")
    running = sum(sum(value for name, value in program.items() if name != "file_bytes")
                  for program in each.values())
    return {
        "kernel_image_bytes": sizes["kernel_file_bytes"],
        "kernel_ram_bytes": sizes["kernel_ram_bytes"],
        "cpu_stacks_bytes": stack_symbol,  # part of kernel_ram_bytes
        "programs": each,
        "programs_started_once_bytes": running,
        "least_ram_bytes": sizes["kernel_ram_bytes"] + running,
        "not_measured": {
            "dma": "drivers allocate it at run time, and the kernel does not report it yet",
            "allocated_while_running": "page tables, kernel objects and memory that programs create",
        },
    }


def too_big(sizes: dict, budget: dict) -> list:
    return [f"{name}: {sizes[f'{name}_bytes']} bytes, the pack allows {budget[f'{name}_kib']} KiB"
            for name in ("kernel_file", "kernel_ram")
            if f"{name}_kib" in budget and sizes[f"{name}_bytes"] > budget[f"{name}_kib"] * 1024]


def check_configuration(answer: dict, build_dir: Path) -> None:
    """After CMake ran and before anything is compiled."""
    wrong = wrong_switches((build_dir / "CMakeCache.txt").read_text(encoding="utf-8"),
                           answer["build"]["switches"],
                           (build_dir / CONFIG_HEADER).read_text(encoding="utf-8"))
    if wrong:
        raise ImageProblem("the build does not follow the pack:\n  - " + "\n  - ".join(wrong))


def _inventory(answer: dict, present: list) -> dict:
    """What is in the image, by section. The build proved each kernel part and each program."""
    inventory = {}
    for name, part in sorted(answer["included_components"].items()):
        inventory.setdefault(part["section"], []).append(name)
    inventory["boot_modules"] = present
    return inventory


def check_image(target_name: str, answer: dict, root_program: str, module_ids: dict, kernel: Path,
                modules: Path, build_dir: Path, report: Path, repo_root: Path) -> None:
    """Writes the report. Raises ImageProblem if the image differs from the pack."""
    report.unlink(missing_ok=True)
    commands = json.loads(subprocess.run(["ninja", "-C", str(build_dir), "-t", "compdb"], check=True,
                                         capture_output=True, text=True).stdout)
    finder = SourceFinder(commands, repo_root)
    map_text = kernel.with_name("kernel.map").read_text(encoding="utf-8", errors="replace")
    part_problems, absent, switch_only = compare_parts(answer["image"], linked_sources(map_text, finder))

    expected = {f"services/{root_program}"} | {f"services/{module_ids[name]}"
                                               for name in answer["build"]["services"]}
    programs = {module.name: read_elf(module.payload, module.name)
                for module in read_modules(modules.read_bytes())}
    present = sorted(programs)
    if present != sorted(expected):
        part_problems.append(f"programs: the image has {', '.join(present)}, "
                             f"the pack says {', '.join(sorted(expected))}")

    elf = read_elf(kernel.read_bytes(), "the kernel")
    sizes = kernel_sizes(elf)
    objects, symbols = read_map_sizes(map_text, elf.sections)
    memory = memory_report(sizes, symbols, programs, facts.stack_sizes(repo_root))
    allowed = answer["resource_budgets"]["allowed"]
    size_problems = too_big(sizes, allowed)
    if memory["least_ram_bytes"] > allowed["ram_kib"] * 1024:
        size_problems.append(f"ram: the kernel and one of each program need {memory['least_ram_bytes']} "
                             f"bytes, the pack allows {allowed['ram_kib']} KiB")
    results = {"excluded_parts_absent": FAIL if part_problems else PASS,
               "size_budget": FAIL if size_problems else PASS}
    problems = part_problems + size_problems
    simulated = answer["simulated_board"]
    report.write_text(json.dumps({
        "target": target_name,
        "pack": answer["requested_pack"],
        "product": answer["product"],
        "machine": {**answer["target"], "memory_model": answer["profiles"]["memory"]},
        "pack_result_sha256": answer["result_sha256"],
        "simulated_board": simulated,
        "inventory": _inventory(answer, present),
        "parts_absent": absent,
        "parts_off_by_switch_only": switch_only,
        "sizes": sizes,
        "part_sizes": part_sizes(answer["image"], objects, finder, sizes),
        "memory": memory,
        "size_budget": {name: value for name, value in allowed.items() if name.endswith("_kib")},
        "problems": problems,
        "validation": {name: results.get(name, NOT_RUN) for name in answer["validation"]},
        "acceptance": {name: {"lines": lines, "result": NOT_RUN}
                       for name, lines in sorted(answer["acceptance"].items())},
        "qualification": "FAILED" if problems else NOT_RUN,
        # A run on one kind of board says nothing about the other, and neither is a certificate
        "simulation_status": NOT_RUN if simulated else "NOT_TESTED",
        "hardware_status": "NOT_TESTED" if simulated else NOT_RUN,
        "safety_certification": "NOT_ASSESSED",
    }, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    if problems:
        raise ImageProblem("the image is not what the pack says:\n  - " + "\n  - ".join(problems))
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
    for test in report["acceptance"].values():
        test["result"] = PASS if passed and seen.issuperset(test["lines"]) else FAIL
    results = set(report["validation"].values()) | {test["result"] for test in report["acceptance"].values()}
    complete = not report["problems"] and results == {PASS}
    where = "SIMULATION" if report["simulated_board"] else "HARDWARE"
    report["qualification"] = f"PASSED_IN_{where}" if complete else "FAILED"
    report[f"{where.lower()}_status"] = "PASSED" if complete else "FAILED"
    report_path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print("\n".join(f"[Pack] {line}" for line in summary(report)))
    return complete


def summary(report: dict) -> list:
    """The report in a few lines, for people."""
    def kib(size: int) -> str:
        return f"{(size + 1023) // 1024} KiB"

    memory, budget, machine = report["memory"], report["size_budget"], report["machine"]
    rows = [
        ("Pack", report["pack"]),
        ("Architecture", f"{machine['architecture']}, {machine['cpus']} CPU"),
        ("Memory model", machine["memory_model"]),
        ("Kernel image", kib(memory["kernel_image_bytes"])
         + (f" of {budget['kernel_file_kib']} KiB" if "kernel_file_kib" in budget else "")),
        ("Kernel RAM", kib(memory["kernel_ram_bytes"])
         + (f" of {budget['kernel_ram_kib']} KiB" if "kernel_ram_kib" in budget else "")
         + f", with {kib(memory['cpu_stacks_bytes'])} of CPU stacks"),
        ("Programs", f"{kib(memory['programs_started_once_bytes'])} with their stacks, each started once"),
        ("RAM", f"at least {kib(memory['least_ram_bytes'])} of {budget['ram_kib']} KiB"),
        ("DMA memory", "not measured"),
    ]
    rows += [(section.replace("_", " ").capitalize(), ", ".join(names))
             for section, names in sorted(report["inventory"].items())]
    rows += [("Excluded", ", ".join(report["parts_absent"]) or "nothing")]
    if report["parts_off_by_switch_only"]:
        rows += [("Off by switch", ", ".join(report["parts_off_by_switch_only"]))]
    rows += [("Check " + name, state) for name, state in sorted(report["validation"].items())]
    rows += [("Acceptance " + name, test["result"]) for name, test in sorted(report["acceptance"].items())]
    rows += [("Problem", problem) for problem in report["problems"]]
    rows += [("Simulation status", report["simulation_status"]),
             ("Hardware status", report["hardware_status"]),
             ("Safety certification", report["safety_certification"])]
    width = max(len(name) for name, _ in rows) + 1
    return [f"{name + ':':<{width}} {value}" for name, value in rows]
