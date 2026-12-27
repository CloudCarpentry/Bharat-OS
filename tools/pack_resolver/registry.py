"""The list of parts that a pack can choose: components.yaml and services_catalog.yaml."""

from dataclasses import dataclass, field
from pathlib import Path

import jsonschema

from tools.check_implementation_maturity import load_manifest
from tools.pack_resolver import facts

COMPONENTS = Path("delivery/packs/components.yaml")
COMPONENTS_SCHEMA = Path("tools/schemas/components.schema.yaml")
CATALOG = Path("interface/contracts/services_catalog.yaml")
MATURITY = Path("interface/contracts/implementation_maturity.json")

SECTIONS = ("kernel_facilities", "drivers", "services", "protocols", "applications")
UNFINISHED = ("STUB", "TEST_ONLY", "UNSUPPORTED")


class BrokenList(Exception):
    """The component list contradicts itself or the repository."""

    def __init__(self, errors):
        super().__init__("\n".join(errors))
        self.errors = errors


@dataclass
class Part:
    id: str
    section: str
    summary: str
    exists: bool = True
    always_on: bool = False
    switch: str | None = None
    switch_works: bool = False
    sources: list = field(default_factory=list)
    shares_files: bool = False
    in_program: bool = False
    maturity: dict = field(default_factory=dict)
    proof: list = field(default_factory=list)
    memory: list = field(default_factory=list)
    architectures: list = field(default_factory=list)
    runtimes: list | None = None
    requires: list = field(default_factory=list)
    conflicts: list = field(default_factory=list)
    comes_with: list = field(default_factory=list)
    hardware: list = field(default_factory=list)
    grants: list | None = None
    uses: dict = field(default_factory=dict)

    @property
    def is_program(self) -> bool:
        return self.section in ("services", "applications")

    @property
    def always_built(self) -> bool:
        """Whether every image has the part, whatever a pack says."""
        return (self.section == "kernel_facilities" and self.exists and not self.switch_works)


@dataclass
class Registry:
    parts: dict
    architectures: dict
    boards: dict
    boot_tests: list
    capability_kinds: set
    inputs: dict  # what the answer depends on, for its checksum


def schema_errors(instance, schema: dict, name: str) -> list:
    validator = jsonschema.Draft7Validator(schema)
    return [f"{name}: {'/'.join(str(p) for p in error.absolute_path) or 'file'}: {error.message}"
            for error in sorted(validator.iter_errors(instance), key=lambda e: [str(p) for p in e.absolute_path])]


def _read_parts(listed: dict, catalog: dict, maturity: dict, working_switches: set) -> tuple:
    parts, errors = {}, []
    for section in SECTIONS:
        for part_id, raw in listed[section].items():
            if part_id in parts:
                errors.append(f"{part_id}: listed twice")
                continue
            values = {key: value for key, value in raw.items() if key != "maturity"}
            part = Part(id=part_id, section=section, **values)
            part.switch_works = part.switch in working_switches
            for identifier in raw.get("maturity", []):
                if identifier not in maturity:
                    errors.append(f"{part_id}: {identifier} is not in {MATURITY}")
                else:
                    part.maturity[identifier] = maturity[identifier]
            parts[part_id] = part

    for name, service in catalog.items():
        part = parts.get(name)
        if part is None:
            part = parts[name] = Part(id=name, section="services",
                                      summary=f"The program {service['executable']}")
        elif part.section != "services":
            errors.append(f"{name}: is a program of {CATALOG}, so it belongs to services")
        part.runtimes = [model.lower() for model in service["supported_runtime_models"]]
        part.requires = sorted(set(part.requires) | set(service.get("dependencies", [])))
        if service.get("requires", {}).get("virtual_memory"):
            part.memory = part.memory or ["MMU_FULL"]
    return parts, errors


def _find_cycle(parts: dict) -> list:
    done, path = set(), []

    def visit(part_id):
        if part_id in path:
            return path[path.index(part_id):] + [part_id]
        if part_id in done or part_id not in parts:
            return []
        path.append(part_id)
        for needed in parts[part_id].requires:
            cycle = visit(needed)
            if cycle:
                return cycle
        path.pop()
        done.add(part_id)
        return []

    for part_id in sorted(parts):
        cycle = visit(part_id)
        if cycle:
            return cycle
    return []


def _check_parts(registry: Registry, repo_root: Path, all_switches: str) -> list:
    errors = []
    demanded = set().union(*(lines for _, _, lines in registry.boot_tests))
    owner_of_switch = {}
    for part in registry.parts.values():
        name = part.id
        for other in part.requires + part.conflicts:
            if other not in registry.parts:
                errors.append(f"{name}: refers to the unknown part {other}")
        if set(part.requires) & set(part.conflicts):
            errors.append(f"{name}: requires a part and conflicts with it")
        for source in part.comes_with:
            kind, _, value = source.rpartition(":")
            known = {"arch": registry.architectures, "board": registry.boards,
                     "": registry.parts}[kind]
            if value not in known:
                errors.append(f"{name}: comes with the unknown {source}")
        for architecture in part.architectures:
            if architecture not in registry.architectures:
                errors.append(f"{name}: unknown architecture {architecture}")
        if part.exists:
            if not part.sources and part.runtimes is None:
                errors.append(f"{name}: exists, so it needs sources")
            for source in part.sources:
                if not (repo_root / source).exists():
                    errors.append(f"{name}: source does not exist: {source}")
        elif part.sources or part.proof or part.switch or part.maturity or part.runtimes:
            errors.append(f"{name}: has sources, proof, a switch or a maturity, so it exists")
        for line in part.proof:
            if line not in demanded:
                errors.append(f"{name}: no boot test that CI runs demands the line {line!r}")
        if part.switch:
            if part.switch in owner_of_switch:
                errors.append(f"{name}: {part.switch} already belongs to {owner_of_switch[part.switch]}")
            owner_of_switch[part.switch] = name
            if part.switch not in all_switches:
                errors.append(f"{name}: the build has no option {part.switch}")
        if part.always_on and (part.switch or part.section != "kernel_facilities"):
            errors.append(f"{name}: security belongs to the kernel and must not have a switch")
        if part.section == "drivers" and part.exists and not part.switch_works:
            errors.append(f"{name}: no working switch puts this driver into the image")
        for kind in part.grants or []:
            if kind not in registry.capability_kinds:
                errors.append(f"{name}: the kernel has no capability kind {kind}")
    for name, board in registry.boards.items():
        for architecture in board["architectures"]:
            if architecture not in registry.architectures:
                errors.append(f"board {name}: unknown architecture {architecture}")
    cycle = _find_cycle(registry.parts)
    if cycle:
        errors.append("parts require each other in a circle: " + " > ".join(cycle))
    return errors


def _option_names(repo_root: Path) -> str:
    files = [repo_root / "CMakeLists.txt"]
    files += sorted((repo_root / "core").rglob("CMakeLists.txt"))
    files += sorted((repo_root / "delivery/cmake").rglob("*.cmake"))
    return "\n".join(path.read_text(encoding="utf-8", errors="replace") for path in files)


def load_registry(repo_root: Path, listed: dict | None = None) -> Registry:
    """Reads the component list and compares it with the repository. Raises BrokenList.

    listed takes the place of components.yaml.
    """
    if listed is None:
        listed = facts.load_yaml(repo_root / COMPONENTS)
    errors = schema_errors(listed, facts.load_yaml(repo_root / COMPONENTS_SCHEMA), str(COMPONENTS))
    if errors:
        raise BrokenList(errors)
    catalog = facts.load_yaml(repo_root / CATALOG)["services"]
    maturity = {entry["id"]: entry["maturity"]
                for entry in load_manifest(repo_root / MATURITY)["implementations"]}
    parts, errors = _read_parts(listed, catalog, maturity, facts.switches_with_effect(repo_root))
    boot_tests = facts.load_boot_tests(repo_root)
    registry = Registry(
        parts=parts, architectures=listed["architectures"], boards=listed["boards"],
        boot_tests=boot_tests, capability_kinds=facts.capability_kinds(repo_root),
        inputs={"components": listed, "catalog": catalog, "maturity": maturity,
                "switches": {part.switch: part.switch_works for part in parts.values() if part.switch},
                "boot_tests": [[name, list(configuration), sorted(lines)]
                               for name, configuration, lines in boot_tests]})
    errors += _check_parts(registry, repo_root, _option_names(repo_root))
    if errors:
        raise BrokenList(errors)
    return registry
