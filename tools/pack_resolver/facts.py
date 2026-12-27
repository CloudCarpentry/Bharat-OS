"""What the repository itself says: boot tests, build switches and kinds of capabilities.

The resolver compares the packs and the component list with these facts, so that neither can
claim something that the code does not have.
"""

import re
from pathlib import Path

import yaml

from tools.build.switches import target_switch

BOOT_CONTRACT = Path("quality/contracts/boot/headless_boot_contract.yaml")
CI_TARGET_LISTS = Path("quality/ci")
CAPABILITY_HEADER = Path("core/kernel/include/capability.h")
CONFIG_TEMPLATE = "bharat_config.h.in"

MEMORY_SWITCHES = {
    "BHARAT_PROFILE_MMU_FULL": "MMU_FULL",
    "BHARAT_PROFILE_MMU_LITE": "MMU_LITE",
    "BHARAT_PROFILE_MPU_ONLY": "MPU_ONLY",
}
# CMakeLists.txt gives these profiles the small memory model, whatever else is set.
SMALL_DEVICE_PROFILES = ("rtos", "drone", "robot")
ARCHITECTURES_32_BIT = ("arm32", "riscv32")


class _StrictLoader(yaml.SafeLoader):
    """Refuses a key that is there twice, where YAML would silently keep the last one."""

    def construct_mapping(self, node, deep=False):
        seen = set()
        for key_node, _ in node.value:
            if key_node.tag == "tag:yaml.org,2002:merge":
                continue
            key = self.construct_object(key_node, deep=True)
            if key in seen:
                raise yaml.constructor.ConstructorError(
                    None, None, f"the key {key} is there twice", key_node.start_mark)
            seen.add(key)
        return super().construct_mapping(node, deep)


def load_yaml(path: Path):
    return yaml.load(path.read_text(encoding="utf-8"), Loader=_StrictLoader)


def target_memory_model(raw_target: dict) -> str:
    """The memory model that the build gives this target (the rules of CMakeLists.txt)."""
    chosen = [model for switch, model in MEMORY_SWITCHES.items() if target_switch(raw_target, switch)]
    if len(chosen) > 1:
        raise ValueError(f"{raw_target['name']}: has {' and '.join(chosen)}, but only one is possible")
    is_32_bit = raw_target["arch"] in ARCHITECTURES_32_BIT
    if raw_target.get("device_profile") in SMALL_DEVICE_PROFILES:
        return "MPU_ONLY" if is_32_bit else "MMU_LITE"
    if chosen:
        return chosen[0]
    return "MMU_LITE" if is_32_bit else "MMU_FULL"


def configuration_of(raw_target: dict) -> tuple:
    """What decides whether a boot test of one target says something about a pack."""
    return (raw_target["arch"], raw_target["board"], target_memory_model(raw_target),
            raw_target.get("userspace", {}).get("runtime_model", "full"))


def required_lines(contract_targets: dict, name: str) -> set:
    config = contract_targets[name]
    lines = list(config.get("required", [])) + list(config.get("also_required", []))
    if "alias_of" in config:
        lines += contract_targets[config["alias_of"]].get("required", [])
    return {line.strip() for line in lines if isinstance(line, str)}


def load_boot_tests(repo_root: Path) -> list:
    """The boot tests that CI runs: [(target name, configuration, lines that they demand)].

    A target that is built from a pack does not count: a pack must not prove its own parts.
    """
    contract_targets = load_yaml(repo_root / BOOT_CONTRACT)["targets"]
    paths = set()
    for ci_list in sorted((repo_root / CI_TARGET_LISTS).glob("*.yaml")):
        paths.update(load_yaml(ci_list)["targets"])
    tests = []
    for path in sorted(paths):
        raw = load_yaml(repo_root / path)
        if raw["name"] in contract_targets and "pack" not in raw:
            tests.append((raw["name"], configuration_of(raw),
                          required_lines(contract_targets, raw["name"])))
    return tests


def capability_kinds(repo_root: Path) -> set:
    text = (repo_root / CAPABILITY_HEADER).read_text(encoding="utf-8")
    names = re.findall(r"^\s*CAP_TYPE_([A-Z_]+)\s*=\s*\d+", text, re.MULTILINE)
    return {name.lower() for name in names} - {"none"}


def stack_sizes(repo_root: Path) -> dict:
    """The stacks that the kernel gives a program and a CPU, in bytes."""
    found = {}
    for name, path, constant in (
            ("user", "core/kernel/src/process/user_image_loader.c", "BH_USER_STACK_DEFAULT_SIZE"),
            ("kernel", "core/kernel/src/sched/sched_internal.h", "KERNEL_STACK_SIZE")):
        text = (repo_root / path).read_text(encoding="utf-8")
        value = re.search(rf"^#define {constant} \(?(\d+)U?(?: \* (\d+)U?)?\)?\s*$", text, re.MULTILINE)
        if not value:
            raise ValueError(f"{path}: cannot read {constant}")
        found[name] = int(value.group(1)) * int(value.group(2) or 1)
    return {**found, "cpu_symbol": "g_per_core_stacks"}


_C_COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.DOTALL)
_C_TEST = re.compile(r"^\s*#\s*(?:if|ifdef|ifndef|elif)\b(?:[^\n\\]|\\\n)*", re.MULTILINE)
_CMAKE_TEST = re.compile(r"\b(?:if|elseif)\s*\((?:[^()]|\([^()]*\))*\)|\$<[^\n]*")
_CMAKE_COMMENT = re.compile(r"#[^\n]*")
_NAME = re.compile(r"\bBHARAT_[A-Z0-9_]+\b")


def switches_with_effect(repo_root: Path) -> set:
    """Options that decide something: a C or CMake condition reads them.

    An option that is only defined, printed or copied into bharat_config.h changes nothing.
    """
    found = set()
    c_files, cmake_files = [], [repo_root / "CMakeLists.txt"]
    for top in ("core", "interface"):  # not experience/: demo programs are no parts
        for path in (repo_root / top).rglob("*"):
            if path.suffix in (".c", ".h", ".S"):
                c_files.append(path)
            elif path.name == "CMakeLists.txt" or path.suffix == ".cmake":
                cmake_files.append(path)
    for path in c_files:
        text = path.read_text(encoding="utf-8", errors="replace")
        if "BHARAT_" in text:
            for test in _C_TEST.findall(_C_COMMENT.sub(" ", text)):
                found.update(_NAME.findall(test))
    for path in cmake_files:
        text = path.read_text(encoding="utf-8", errors="replace")
        for test in _CMAKE_TEST.findall(_CMAKE_COMMENT.sub("", text)):
            found.update(_NAME.findall(test))
    return found
