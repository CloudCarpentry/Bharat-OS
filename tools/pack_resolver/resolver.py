"""Decides what one industry pack is made of, or why it cannot be built.

RESOLVED  every required part works on this board; the answer has the build switches
BLOCKED   the pack is right, but a required part is unfinished or no boot test shows it
REFUSED   the pack is wrong

Only RESOLVED contains anything that a build can use.
"""

import csv
import hashlib
import json
from pathlib import Path

from tools.build.service_graph import GUI_LEVELS
from tools.pack_resolver import facts
from tools.pack_resolver.registry import SECTIONS, UNFINISHED, Part, Registry, schema_errors

PACKS = Path("delivery/packs")
PACK_SCHEMA = Path("tools/schemas/pack.schema.yaml")
FOOTPRINTS = Path("delivery/configs/footprint/footprint_matrix.csv")

RESULT_VERSION = 1
RESOLVED, BLOCKED, REFUSED = "RESOLVED", "BLOCKED", "REFUSED"

# Kinds of problems. Each reason has one, so that "this board cannot" is never mistaken for
# "nobody has shown it yet".
WRONG_PACK = "wrong_pack"
UNSUPPORTED = "unsupported_hardware"
NOT_FINISHED = "unfinished"
NO_EVIDENCE = "missing_evidence"
PROBLEM_KINDS = (WRONG_PACK, UNSUPPORTED, NOT_FINISHED, NO_EVIDENCE)

PERSONALITY_LAYERS = {"LINUX": "linux_layer", "ANDROID": "android_layer", "WINDOWS": "windows_layer"}
FOOTPRINT_MODELS = {"MPU": "MPU_ONLY", "MMU_LITE": "MMU_LITE", "MMU_FULL": "MMU_FULL"}
# The program that starts all others (tools/build/target_resolver.py)
ROOT_PROGRAM = {"processes": 1, "threads": 1, "ipc_endpoints": 0}


def _checksum(value) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _read_footprints(repo_root: Path) -> dict:
    with open(repo_root / FOOTPRINTS, encoding="utf-8", newline="") as file:
        return {row["profile_id"]: row for row in csv.DictReader(file)}


class _Resolution:
    def __init__(self, pack: dict, registry: Registry, footprints: dict):
        self.pack = pack
        self.registry = registry
        self.footprints = footprints
        self.refusals = []
        self.blockers = []
        self.problems = {kind: [] for kind in PROBLEM_KINDS}
        self.left_out = {}  # optional parts that the image does not get, with the reason
        self.included = {}  # part -> why the image has it
        self.required, self.optional, self.excluded = [], [], set()
        self.architecture = pack["target"]["architecture"]
        self.board = pack["target"]["board"]
        self.memory = pack["profiles"]["memory"]
        self.runtime = pack["profiles"]["runtime"]
        self.configuration = (self.architecture, self.board, self.memory, self.runtime)

    def refuse(self, reason: str, kind: str = WRONG_PACK) -> None:
        if reason not in self.refusals:
            self.refusals.append(reason)
            self.problems[kind].append(reason)

    def block(self, reason: str, kind: str = NOT_FINISHED) -> None:
        if reason not in self.blockers:
            self.blockers.append(reason)
            self.problems[kind].append(reason)

    # The machine

    def check_target(self) -> bool:
        before = len(self.refusals)
        architecture = self.registry.architectures.get(self.architecture)
        board = self.registry.boards.get(self.board)
        if architecture is None:
            self.refuse(f"target: unknown architecture {self.architecture}")
        elif self.memory not in architecture["memory"]:
            self.refuse(f"target: {self.architecture} has no {self.memory}, only "
                        f"{' and '.join(architecture['memory'])}", UNSUPPORTED)
        if board is None:
            self.refuse(f"target: unknown board {self.board}")
        elif architecture is not None and self.architecture not in board["architectures"]:
            self.refuse(f"target: the board {self.board} is not {self.architecture}", UNSUPPORTED)
        return len(self.refusals) == before

    # What the pack asks for

    def read_choices(self) -> None:
        for section in SECTIONS:
            chosen = self.pack.get(section, {})
            seen = {}
            for wish in ("required", "optional", "excluded"):
                for part_id in chosen.get(wish, []):
                    part = self.registry.parts.get(part_id)
                    if part is None:
                        self.refuse(f"{section}: unknown part {part_id}")
                        continue
                    if part.section != section:
                        self.refuse(f"{section}: {part_id} belongs to {part.section}")
                        continue
                    if part_id in seen:
                        self.refuse(f"{section}: {part_id} is both {seen[part_id]} and {wish}")
                        continue
                    seen[part_id] = wish
                    if wish == "excluded":
                        self.exclude(part)
                    else:
                        getattr(self, wish).append(part_id)

    def exclude(self, part: Part) -> None:
        if part.always_on:
            self.refuse(f"{part.id}: security, which no pack can leave out")
        elif part.always_built:
            why = (f"nothing reads its switch {part.switch}" if part.switch
                   else "it has no build switch")
            self.refuse(f"{part.id}: every image has this part, because {why}")
        elif self.brought_by_machine(part):
            self.refuse(f"{part.id}: the build always adds this part for {self.board}")
        self.excluded.add(part.id)

    def brought_by_machine(self, part: Part) -> bool:
        return (f"arch:{self.architecture}" in part.comes_with
                or f"board:{self.board}" in part.comes_with)

    # What a part needs

    def misfit(self, part: Part) -> str | None:
        """Why the part can never work in this image."""
        if part.architectures and self.architecture not in part.architectures:
            return f"does not run on {self.architecture}"
        if part.memory and self.memory not in part.memory:
            return f"does not work with {self.memory}"
        if part.runtimes is not None and self.runtime not in part.runtimes:
            return f"cannot start in the {self.runtime} runtime, only in {' or '.join(part.runtimes)}"
        missing = [name for name in part.hardware
                   if name not in self.registry.boards[self.board]["hardware"]]
        if missing:
            return f"needs {' and '.join(missing)}, which {self.board} does not have"
        return None

    def proven_by(self, part: Part) -> list:
        """The boot tests of the same configuration that show the part at work."""
        return [name for name, configuration, lines in self.registry.boot_tests
                if configuration == self.configuration and not lines.isdisjoint(part.proof)]

    def unfinished(self, part: Part) -> str | None:
        """Why the part does not work yet, or why nobody can know that it does."""
        return self.not_ready(part) or self.not_shown(part)

    def not_ready(self, part: Part) -> str | None:
        if not part.exists:
            return "is not written yet"
        for identifier, level in part.maturity.items():
            if level in UNFINISHED:
                return f"is {level} in the maturity list ({identifier})"
        if part.section == "services" and part.runtimes is None:
            return "cannot be put into an image yet (it is not in the services catalog)"
        return None

    def not_shown(self, part: Part) -> str | None:
        if not self.proven_by(part):
            return (f"is not shown at work by any boot test on {self.board} with {self.memory} "
                    f"and the {self.runtime} runtime")
        return None

    def closure(self, part_id: str, why: str, found: dict) -> dict:
        """The part and everything that comes with it, each with the reason."""
        if part_id in found:
            return found
        found[part_id] = why
        for needed in self.registry.parts[part_id].requires:
            self.closure(needed, f"required by {part_id}", found)
        for part in self.registry.parts.values():
            if part_id in part.comes_with:
                self.closure(part.id, f"the build adds it with {part_id}", found)
        return found

    def conflicts_with(self, part: Part, others) -> list:
        return sorted(other for other in others
                      if other in part.conflicts or part.id in self.registry.parts[other].conflicts)

    # The image

    def include_required(self) -> None:
        wanted = {}
        for part in self.registry.parts.values():
            if part.always_on:
                self.closure(part.id, "security, in every image", wanted)
            elif self.brought_by_machine(part):
                self.closure(part.id, f"the build adds it for {self.board}", wanted)
        profiles = self.pack["profiles"]
        layer = PERSONALITY_LAYERS.get(profiles["personality"])
        if layer:
            self.closure(layer, f"the personality is {profiles['personality']}", wanted)
        display = profiles["display"]
        if display not in GUI_LEVELS:
            self.block(f"profiles: display {display} is only in the simulator, no image has it")
        elif display != "none":
            for name in ("screen_output", *GUI_LEVELS[display]):
                self.closure(name, f"the display is {display}", wanted)
        for part_id in self.required:
            # What the pack asks for itself is a better reason than another part's need
            wanted.pop(part_id, None)
            self.closure(part_id, "required by the pack", wanted)

        for part_id, why in wanted.items():
            part = self.registry.parts[part_id]
            if part_id in self.excluded:
                if not part.always_on and not self.brought_by_machine(part):
                    self.refuse(f"{part_id}: excluded by the pack, but {why}")
                continue
            misfit = self.misfit(part)
            if misfit:
                self.refuse(f"{part_id}: {misfit} ({why})", UNSUPPORTED)
                continue
            not_ready, not_shown = self.not_ready(part), self.not_shown(part)
            if not_ready:
                self.block(f"{part_id}: {not_ready} ({why})")
            elif not_shown:
                self.block(f"{part_id}: {not_shown} ({why})", NO_EVIDENCE)
            for other in self.conflicts_with(part, self.included):
                self.refuse(f"{part_id}: cannot be together with {other}")
            self.included[part_id] = why

    def include_optional(self) -> None:
        for part_id in self.optional:
            if part_id in self.included:
                continue
            added = {}
            reason = None
            for needed, why in self.closure(part_id, "optional, and it works here", {}).items():
                if needed in self.included:
                    continue
                part = self.registry.parts[needed]
                subject = "" if needed == part_id else f"needs {needed}, which "
                conflicts = self.conflicts_with(part, [*self.included, *added])
                if needed in self.excluded:
                    reason = f"{subject}is excluded by the pack"
                elif conflicts:
                    reason = f"{subject}cannot be together with {conflicts[0]}"
                else:
                    problem = self.misfit(part) or self.unfinished(part)
                    reason = f"{subject}{problem}" if problem else None
                if reason:
                    break
                added[needed] = why
            if reason:
                self.left_out[part_id] = reason
            else:
                self.included.update(added)

    def include_unavoidable(self) -> None:
        """Kernel parts without a working switch are in the image, asked for or not."""
        for part in self.registry.parts.values():
            if part.always_built and part.id not in self.included and not self.misfit(part):
                shown = self.proven_by(part)
                self.included[part.id] = ("in every image" if shown
                                          else "in every image, but no boot test shows it here")
                self.left_out.pop(part.id, None)

    def check_dependencies(self) -> None:
        """Looks at the finished choice again: everything that a part needs must be there."""
        for part_id in self.included:
            for needed in self.registry.parts[part_id].requires:
                if needed not in self.included and needed not in self.excluded:
                    self.refuse(f"{part_id}: needs {needed}, which the image does not have "
                                f"({self.included[part_id]})")
                elif needed in self.excluded and not self.registry.parts[needed].always_on:
                    self.refuse(f"{needed}: excluded by the pack, but required by {part_id}")

    def check_acceptance(self) -> None:
        """Each application needs a test of its own: that it starts says little about it."""
        tests = self.pack["validation"].get("acceptance", {})
        for name in sorted(tests):
            if name not in self.included and name not in self.left_out:
                self.refuse(f"validation: acceptance names {name}, which the image does not have")
        for part_id in self.included:
            if self.registry.parts[part_id].section == "applications" and part_id not in tests:
                self.block(f"{part_id}: the pack has no acceptance test for it", NO_EVIDENCE)

    # Limits

    def programs(self) -> list:
        return [part_id for part_id in self.included if self.registry.parts[part_id].is_program]

    def check_hardware(self) -> list:
        available = self.registry.boards[self.board]["hardware"]
        needed = set(self.pack.get("hardware", {}).get("required", []))
        for name in sorted(needed):
            if name not in available:
                self.refuse(f"hardware: {self.board} has no {name}", UNSUPPORTED)
        for part_id in self.included:
            needed.update(self.registry.parts[part_id].hardware)
        return sorted(needed)

    def check_grants(self) -> None:
        given = self.pack["grants"]
        programs = self.programs()
        for program in sorted(given):
            for kind in given[program]:
                if kind not in self.registry.capability_kinds:
                    self.refuse(f"grants: the kernel has no capability kind {kind} ({program})")
            if program not in programs and program not in self.left_out:
                self.refuse(f"grants: {program} is not a program of this image")
        for program in programs:
            needed = self.registry.parts[program].grants
            if needed is None:
                if not self.unfinished(self.registry.parts[program]):
                    self.block(f"{program}: the capabilities that it needs are not listed yet")
                continue
            missing = sorted(set(needed) - set(given.get(program, [])))
            extra = sorted(set(given.get(program, [])) - set(needed))
            if missing:
                self.refuse(f"grants: {program} needs {', '.join(missing)}")
            if extra:
                self.refuse(f"grants: {program} does not need {', '.join(extra)}")

    def check_budgets(self) -> dict:
        policy = self.pack["resource_policy"]
        least = dict(ROOT_PROGRAM)
        for program in self.programs():
            for name, number in self.registry.parts[program].uses.items():
                least[name] += number
        for name, number in least.items():
            if policy[f"max_{name}"] < number:
                self.refuse(f"resource_policy: max_{name} is {policy[f'max_{name}']}, "
                            f"but the programs need at least {number}")
        if "size_budget" in self.pack["validation"]["require"]:
            for name in ("kernel_file_kib", "kernel_ram_kib"):
                if name not in policy:
                    self.refuse(f"validation: size_budget needs {name} in resource_policy")
        if policy.get("kernel_ram_kib", 0) > policy["ram_kib"]:
            self.refuse("resource_policy: kernel_ram_kib is more than ram_kib")
        footprint = self.pack["profiles"].get("footprint")
        if footprint:
            self.check_footprint(footprint, policy["ram_kib"])
        return least

    def check_footprint(self, name: str, ram_kib: int) -> None:
        row = self.footprints.get(name)
        if row is None:
            self.refuse(f"footprint: unknown profile {name}")
            return
        if row["arch"] != self.architecture:
            self.refuse(f"footprint: {name} is for {row['arch']}")
        if FOOTPRINT_MODELS[row["protection_model"]] != self.memory:
            self.refuse(f"footprint: {name} is for {FOOTPRINT_MODELS[row['protection_model']]}")
        if ram_kib < int(row["boot_min_ram_kb"]):
            self.refuse(f"footprint: {name} needs {row['boot_min_ram_kb']} KiB of RAM, "
                        f"the pack allows {ram_kib}")

    # The answer

    def switches(self) -> dict:
        """Every working switch of the list: what no one asked for is OFF. And the CPUs."""
        parts = {part.switch: "ON" if part.id in self.included else "OFF"
                 for part in self.registry.parts.values() if part.switch and part.switch_works}
        return {**parts, "BHARAT_MAX_CORES": str(self.pack["target"]["cpus"])}

    def describe(self, part_id: str) -> dict:
        part = self.registry.parts[part_id]
        described = {"section": part.section, "because": self.included[part_id],
                     "needs": sorted(part.requires), "shown_by": self.proven_by(part)}
        if part.maturity:
            described["maturity"] = part.maturity
        return described

    def run(self) -> dict:
        hardware, least = [], {}
        if self.check_target():
            self.read_choices()
            self.include_required()
            self.include_optional()
            self.include_unavoidable()
            self.check_dependencies()
            self.check_acceptance()
            hardware = self.check_hardware()
            self.check_grants()
            least = self.check_budgets()
        outcome = REFUSED if self.refusals else BLOCKED if self.blockers else RESOLVED
        answer = {"result": outcome, "refused_because": sorted(self.refusals),
                  "blocked_because": sorted(self.blockers),
                  "problems": {kind: sorted(reasons) for kind, reasons in self.problems.items()}}
        if outcome == REFUSED:
            return answer
        programs = set(self.programs())
        answer.update({
            "target": self.pack["target"],
            "profiles": self.pack["profiles"],
            "simulated_board": self.registry.boards[self.board]["simulated"],
            "included_components": {name: self.describe(name) for name in sorted(self.included)},
            "optional_left_out": self.left_out,
            "excluded_components": sorted(self.excluded),
            "not_included_components": sorted(set(self.registry.parts) - set(self.included)),
            "required_hardware": hardware,
            "capability_grants": {name: sorted(kinds) for name, kinds in self.pack["grants"].items()
                                  if name in programs},
            "resource_budgets": {"allowed": self.pack["resource_policy"], "least_use": least},
            "validation": {name: "NOT_RUN" for name in self.pack["validation"]["require"]},
            "acceptance": {name: lines for name, lines
                           in self.pack["validation"].get("acceptance", {}).items()
                           if name in self.included},
        })
        if outcome == RESOLVED:
            answer["build"] = {
                "switches": self.switches(),
                "services": sorted(name for name in programs
                                   if self.registry.parts[name].runtimes is not None),
            }
        return answer


def resolve_pack(pack, registry: Registry, repo_root: Path, expected_id: str | None = None) -> dict:
    """The answer for one pack, as plain data. The same inputs give the same answer."""
    answer = {"result_version": RESULT_VERSION, "product": None, "requested_pack": expected_id,
              "qualification": "NOT_RUN"}
    errors = schema_errors(pack, facts.load_yaml(repo_root / PACK_SCHEMA), "pack")
    footprints = _read_footprints(repo_root)
    if errors:
        answer.update({"result": REFUSED, "refused_because": errors, "blocked_because": [],
                       "problems": {**{kind: [] for kind in PROBLEM_KINDS}, WRONG_PACK: errors}})
    else:
        answer["product"] = pack["product"]["name"]
        answer["requested_pack"] = pack["product"]["pack"]
        resolution = _Resolution(pack, registry, footprints)
        if expected_id is not None and pack["product"]["pack"] != expected_id:
            resolution.refuse(f"product: pack must be {expected_id}, like the path of the file")
        answer.update(resolution.run())
    answer["inputs_sha256"] = _checksum([pack, registry.inputs, footprints])
    answer["result_sha256"] = _checksum(answer)
    return answer


def pack_files(repo_root: Path) -> list:
    return sorted((repo_root / PACKS).glob("*/*.yaml"))


def load_pack(path: Path):
    return facts.load_yaml(path)
