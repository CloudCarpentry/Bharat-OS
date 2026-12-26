"""What the repository itself says: boot tests, build switches and kinds of capabilities.

The resolver compares the packs and the component list with these facts, so that neither can
claim something that the code does not have.
"""

import re
from pathlib import Path

import yaml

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


def load_yaml(path: Path):
    return yaml.safe_load(path.read_text(encoding="utf-8"))


def is_on(value) -> bool:
    return str(value).upper() in ("ON", "TRUE", "1", "YES")


def target_memory_model(raw_target: dict) -> str:
    """The memory model that the build gives this target (the rules of CMakeLists.txt)."""
    defs = raw_target.get("build", {}).get("cmake_defs", {})
    is_32_bit = raw_target["arch"] in ARCHITECTURES_32_BIT
    if raw_target.get("device_profile") in SMALL_DEVICE_PROFILES:
        return "MPU_ONLY" if is_32_bit else "MMU_LITE"
    for switch, model in MEMORY_SWITCHES.items():
        if is_on(defs.get(switch, "OFF")):
            return model
    return "MMU_LITE" if is_32_bit else "MMU_FULL"


def configuration_of(raw_target: dict) -> tuple:
    """What decides whether a boot test of one target says something about a pack."""
    return (raw_target["arch"], raw_target["board"], target_memory_model(raw_target),
            raw_target.get("userspace", {}).get("runtime_model", "full"))


def _required_lines(contract_targets: dict, name: str) -> set:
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
                          _required_lines(contract_targets, raw["name"])))
    return tests


def capability_kinds(repo_root: Path) -> set:
    text = (repo_root / CAPABILITY_HEADER).read_text(encoding="utf-8")
    names = re.findall(r"^\s*CAP_TYPE_([A-Z_]+)\s*=\s*\d+", text, re.MULTILINE)
    return {name.lower() for name in names} - {"none"}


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
