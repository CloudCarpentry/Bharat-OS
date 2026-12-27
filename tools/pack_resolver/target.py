"""Lets a target file name a pack, which then decides the parts and the programs."""

from pathlib import Path

from tools.pack_resolver import facts
from tools.pack_resolver.registry import BrokenList, load_registry
from tools.pack_resolver.resolver import PACKS, RESOLVED, load_pack, resolve_pack

SERVICE_SWITCH = "BHARAT_BUILD_SVC_"


class PackProblem(ValueError):
    """The target cannot be built from its pack."""


def _memory_kib(text: str) -> int:
    units = {"K": 1, "M": 1024, "G": 1024 * 1024}
    return int(text[:-1]) * units[text[-1].upper()]


def _disagreements(raw_target: dict, answer: dict, catalog: dict, repo_root: Path) -> list:
    """What the target says itself although it belongs to the pack, or says differently."""
    pack_target, profiles = answer["target"], answer["profiles"]
    wanted = (pack_target["architecture"], pack_target["board"], profiles["memory"], profiles["runtime"])
    problems = []
    if facts.configuration_of(raw_target) != wanted:
        problems.append(f"the pack is for {', '.join(wanted)}, "
                        f"the target is {', '.join(facts.configuration_of(raw_target))}")
    for name, field in (("execution", "execution_profile"), ("personality", "personality_profile")):
        if str(raw_target.get(field, "")).upper() != profiles[name]:
            problems.append(f"{field} is {raw_target.get(field)}, the pack says {profiles[name]}")
    if "gui_level" in raw_target:
        problems.append("gui_level: the pack decides it (profiles/display)")
    if raw_target.get("services"):
        problems.append("services: the pack decides them")
    owned = set(answer["build"]["switches"]) | {SERVICE_SWITCH + name.upper() for name in catalog}
    for switch in sorted(owned & set(raw_target["build"].get("cmake_defs", {}))):
        problems.append(f"{switch}: the pack decides this switch")
    cpus = raw_target.get("run", {}).get("smp", 1)
    if cpus > pack_target["cpus"]:
        problems.append(f"run/smp is {cpus}, the pack is for {pack_target['cpus']}")
    memory = raw_target.get("run", {}).get("memory")
    allowed = answer["resource_budgets"]["allowed"]["ram_kib"]
    if memory and _memory_kib(str(memory)) > allowed:
        problems.append(f"run/memory is {memory}, the pack allows {allowed} KiB")
    contracts = facts.load_yaml(repo_root / facts.BOOT_CONTRACT)["targets"]
    if raw_target["name"] in contracts:
        demanded = facts.required_lines(contracts, raw_target["name"])
        for name, lines in sorted(answer["acceptance"].items()):
            for line in sorted(set(lines) - demanded):
                problems.append(f"validation: {name} is accepted by the line {line!r}, "
                                "which the boot contract of the target does not demand")
    elif answer["acceptance"]:
        problems.append("validation: the target has no boot contract")
    return problems


def apply_pack(raw_target: dict, repo_root: Path) -> tuple:
    """The target with the switches and services of its pack, and the pack's answer.

    Raises PackProblem if the target cannot be built.
    """
    pack_id = raw_target["pack"]
    path = repo_root / PACKS / f"{pack_id}.yaml"
    if not path.is_file():
        raise PackProblem(f"{raw_target['name']}: there is no pack {pack_id}")
    try:
        registry = load_registry(repo_root)
    except BrokenList as problem:
        raise PackProblem(f"the list of parts is wrong: {problem}") from problem
    answer = resolve_pack(load_pack(path), registry, repo_root, pack_id)
    problems = answer["refused_because"] + answer["blocked_because"]
    if answer["result"] == RESOLVED:
        problems = _disagreements(raw_target, answer, registry.inputs["catalog"], repo_root)
    if problems:
        raise PackProblem(f"{raw_target['name']} cannot be built from the pack {pack_id} "
                          f"({answer['result']}):\n  - " + "\n  - ".join(problems))

    services = answer["build"]["services"]
    build = dict(raw_target["build"])
    build["cmake_defs"] = {
        **build.get("cmake_defs", {}), **answer["build"]["switches"],
        **{SERVICE_SWITCH + name.upper(): "ON" if name in services else "OFF"
           for name in registry.inputs["catalog"]}}
    states = {name: {"state": "required" if name in services else "disabled"}
              for name in registry.inputs["catalog"]}
    # What the image check needs to know about the parts
    answer["image"] = {
        part.id: {"included": part.id in answer["included_components"], "sources": part.sources,
                  "shares_files": part.shares_files, "in_program": part.in_program}
        for part in registry.parts.values()
        if part.exists and part.section in ("kernel_facilities", "drivers")}
    return {**raw_target, "build": build, "services": states,
            "gui_level": answer["profiles"]["display"]}, answer
