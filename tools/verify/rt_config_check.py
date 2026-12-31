#!/usr/bin/env python3
"""Offline RT CPU reservation and product configuration validator.

BH-RT-ADMISSION-001E (parent issue #1326).  This tool reads target YAML files
through the existing build and product authorities.  It does not run CMake,
compile code, or start an emulator.  It checks only static configuration against
the current kernel and CMake rules; it does not prove real-time schedulability
or product qualification.

Exit codes:
  0  report written / printed, no violation (or no --strict)
  1  --strict and at least one confirmed violation
  2  command line or input error
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import re
import sys
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Set, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

try:
    from tools.build.switches import is_on
    from tools.build.target_resolver import resolve_yaml_target
    from tools.pack_resolver import facts
    from tools.product.target_selector import TARGETS_ROOT, TARGET_SUBDIRS, discover_target_yamls
except ModuleNotFoundError as exc:  # pragma: no cover - dependency error at CLI entry
    sys.stderr.write(
        "rt_config_check.py needs PyYAML and jsonschema. "
        f"Missing Python module: {exc.name}\n"
    )
    raise SystemExit(2)


TOOL_NAME = "rt_config_check.py"
TOOL_ID = "BH-RT-ADMISSION-001E"
SCHEMA_VERSION = 1
REPORT_SCHEMA = "bharat-os.rt-config-check.v1"

STATUS_VALID = "VALID"
STATUS_INVALID = "INVALID"
STATUS_UNRESOLVED = "UNRESOLVED"

SEVERITY_VIOLATION = "VIOLATION"
SEVERITY_ADVISORY = "ADVISORY"
SEVERITY_UNSUPPORTED = "UNSUPPORTED"
SEVERITY_ORDER = {
    SEVERITY_VIOLATION: 0,
    SEVERITY_ADVISORY: 1,
    SEVERITY_UNSUPPORTED: 2,
}

ARCHITECTURES = ("arm64", "arm32", "riscv64", "riscv32", "x86_64")
EXECUTION_PROFILES = ("GP", "RT", "MIX")
MEMORY_MODELS = ("MMU_FULL", "MMU_LITE", "MPU_ONLY")
MEMORY_MODEL_GROUPS = {
    "MMU_FULL": "MMU_FULL",
    "MMU_LITE": "MMU_LITE",
    "MPU_ONLY": "MPU",
}
KNOWN_PERSONALITIES = ("native", "linux", "android", "windows", "mac")

# CMakeLists.txt: kernel execution profile resolution from BHARAT_DEVICE_PROFILE.
DEVICE_PROFILE_TO_EXECUTION = {
    "RTOS": "RT",
    "DRONE": "RT",
    "ROBOT": "RT",
    "AUTOMOTIVE_ECU": "RT",
    "EDGE": "MIX",
    "MOBILE": "MIX",
    "AUTOMOTIVE_INFOTAINMENT": "MIX",
}
DEFAULT_DEVICE_PROFILE = "DESKTOP"

# CMakeLists.txt and core/kernel/include/sched/sched.h.
DEFAULT_SYSTEM_PERIOD_US = 10000
MIN_SYSTEM_PERIOD_US = 4000
MAX_SYSTEM_PERIOD_US = 10000000
DEFAULT_SYSTEM_BUDGET_US = "0"
DEFAULT_LOCK_BUDGET_US = "0"
DEFAULT_SYSTEM_MODULES = "services/namesvc;services/process_manager"
DEFAULT_STRICT_BUDGET_REQUIRED = False

# core/kernel/CMakeLists.txt fallback when BHARAT_MAX_CORES is not set.
DEFAULT_MAX_CORES = 8
# BHARAT_MAX_CPU_PARTITIONS / _Static_assert in cpu_limits.h.
MAX_SUPPORTED_CPUS = 32

# CPU partition rules from core/kernel/src/sched/cpu_partition.c.
GP_SCHED_CLASSES = ("SYSTEM", "FIFO_RT", "FAIR")
ALL_SINGLE_CORE_CLASSES = ("SYSTEM", "FIFO_RT", "DEADLINE_RT", "FAIR")
RT_CLASSES = ("FIFO_RT", "DEADLINE_RT")
SYSTEM_CLASSES = ("SYSTEM",)
FAIR_CLASSES = ("FAIR",)
NO_CLASSES: Tuple[str, ...] = ()

INIT_MANIFEST = Path("core/services/core/init/init_manifest.c")

DISCLAIMER = (
    "Offline static configuration preflight only. It does not prove real-time "
    "schedulability, worst-case timing, or production qualification. Unreserved "
    "capacity is the configured period minus the configured system and lock "
    "reservations; "
    "it is not guaranteed real-time application execution time. The tool does "
    "not invent application demand, deadlines, interrupt interference, or "
    "schedulability results."
)
UNRESERVED_CAPACITY_NOTE = (
    "Unreserved capacity is a configured remainder, not guaranteed real-time "
    "application execution time. Applications must still receive budgets and "
    "must still be checked for their own timing."
)
HOME_CPU_BUDGET_NOTE = (
    "A real-time program needs a time budget on its home CPU for its system "
    "calls, and on each other CPU where it may compute and which takes "
    "real-time programs. This tool does not assess application budgets or "
    "demand."
)


# ---------------------------------------------------------------------------
# Small deterministic helpers
# ---------------------------------------------------------------------------


def _source_value(
    value: Any,
    source: str,
    *,
    raw: Any = None,
    valid: bool = True,
    detail: Optional[str] = None,
) -> Dict[str, Any]:
    out: Dict[str, Any] = {"value": value, "source": source, "valid": valid}
    if raw is not None:
        out["raw"] = raw
    if detail:
        out["detail"] = detail
    return out


def _text(value: Any) -> str:
    if isinstance(value, bool):
        return "TRUE" if value else "FALSE"
    return str(value)


def _mapping(value: Any) -> Dict[str, Any]:
    return value if isinstance(value, dict) else {}


def _norm_upper(value: Any) -> str:
    return _text(value).strip().upper() if value is not None else ""


def _load_raw_target(path: Path) -> Tuple[Optional[Dict[str, Any]], Optional[str]]:
    try:
        raw = facts.load_yaml(path)
    except Exception as exc:  # malformed YAML, duplicate key, missing file
        return None, f"{type(exc).__name__}: {exc}"
    if not isinstance(raw, dict):
        return None, "target YAML root is not a mapping"
    return raw, None


def discover_known_boot_modules(repo_root: Path = REPO_ROOT) -> Set[str]:
    """Boot module names from core/services/core/init/init_manifest.c."""
    path = repo_root / INIT_MANIFEST
    if not path.is_file():
        return set(DEFAULT_SYSTEM_MODULES.split(";"))
    text = path.read_text(encoding="utf-8", errors="replace")
    names = set(re.findall(r'module_name\s*=\s*"([^"]+)"', text))
    return names or set(DEFAULT_SYSTEM_MODULES.split(";"))


def discover_repository_target_paths(repo_root: Path = REPO_ROOT) -> List[str]:
    """Discover target YAML paths through the existing product target discovery.

    ``discover_target_yamls`` gives the existing qemu/renode scan, and
    ``TARGETS_ROOT``/``TARGET_SUBDIRS`` are that same authority's directory
    layout.  The recursive pass also covers cloud targets below subdirectories
    and malformed files that the discovery helper skips after a parse error.
    """
    rels: Set[str] = set()
    try:
        for rel, _raw in discover_target_yamls(repo_root):
            rels.add(rel.replace("\\", "/"))
    except Exception:
        pass
    for subdir in TARGET_SUBDIRS:
        base = repo_root / TARGETS_ROOT / subdir
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*.yaml")):
            if not path.is_file():
                continue
            try:
                rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
            except ValueError:
                rel = path.as_posix()
            rels.add(rel)
    return sorted(rels)


def _resolve_file(path: Path) -> Tuple[Any, Optional[str]]:
    """Use the existing target resolver without leaking its console messages."""
    out = io.StringIO()
    err = io.StringIO()
    try:
        with redirect_stdout(out), redirect_stderr(err):
            resolved = resolve_yaml_target(path)
        return resolved, None
    except SystemExit as exc:
        message = (out.getvalue() + err.getvalue()).strip()
        if not message:
            message = f"target_resolver exited with status {exc.code}"
        return None, message
    except Exception as exc:
        message = (out.getvalue() + err.getvalue()).strip()
        if message:
            return None, f"{message} ({type(exc).__name__}: {exc})"
        return None, f"{type(exc).__name__}: {exc}"


# ---------------------------------------------------------------------------
# Effective RT configuration extraction and validation
# ---------------------------------------------------------------------------


class Findings:
    def __init__(self) -> None:
        self.items: List[Dict[str, Any]] = []

    def add(
        self,
        code: str,
        severity: str,
        message: str,
        *,
        field: Optional[str] = None,
        cpu_ids: Optional[Sequence[int]] = None,
        details: Optional[Dict[str, Any]] = None,
    ) -> None:
        item: Dict[str, Any] = {"code": code, "severity": severity, "message": message}
        if field:
            item["field"] = field
        if cpu_ids is not None:
            item["cpu_ids"] = sorted(set(int(c) for c in cpu_ids))
        if details:
            item["details"] = details
        self.items.append(item)

    def violation(self, code: str, message: str, **kw: Any) -> None:
        self.add(code, SEVERITY_VIOLATION, message, **kw)

    def advisory(self, code: str, message: str, **kw: Any) -> None:
        self.add(code, SEVERITY_ADVISORY, message, **kw)

    def unsupported(self, code: str, message: str, **kw: Any) -> None:
        self.add(code, SEVERITY_UNSUPPORTED, message, **kw)

    def sorted(self) -> List[Dict[str, Any]]:
        return sorted(
            self.items,
            key=lambda f: (
                SEVERITY_ORDER.get(f["severity"], 9),
                f["code"],
                f.get("field", ""),
                f["message"],
            ),
        )


def _execution_profile_for_device(device_profile: str) -> str:
    return DEVICE_PROFILE_TO_EXECUTION.get(device_profile.upper(), "GP")


def _parse_bool_cmake(
    value: Any, name: str = "BHARAT_SCHED_BUDGET_REQUIRED"
) -> Tuple[Optional[bool], Optional[str]]:
    try:
        return is_on(value, name), None
    except (ValueError, TypeError) as exc:
        return None, str(exc)


def _parse_positive_cmake_int(value: Any, *, allow_zero: bool = False) -> Tuple[Optional[int], Optional[str]]:
    if isinstance(value, bool) or value is None:
        return None, f"'{value}' is not an integer"
    if isinstance(value, int):
        number = value
    elif isinstance(value, str) and re.fullmatch(r"[0-9]+", value.strip()) and value.strip() == value:
        number = int(value)
    else:
        return None, f"'{value}' is not a non-negative integer"
    if number < 0 or (number == 0 and not allow_zero):
        return None, f"'{value}' must be positive"
    return number, None


def _parse_system_period(value: Any) -> Tuple[Optional[int], Optional[str]]:
    if isinstance(value, bool) or value is None:
        return None, f"'{value}' is not an integer"
    if isinstance(value, int):
        number = value
    elif isinstance(value, str) and re.fullmatch(r"[1-9][0-9]*", value):
        number = int(value)
    else:
        return None, f"'{value}' is not a positive integer without leading zeros"
    return number, None


def _parse_reservation_list(value: Any) -> Dict[str, Any]:
    """Parse BHARAT_SCHED_{SYSTEM,LOCK}_BUDGET_US like the CMake list loop."""
    if isinstance(value, (list, dict)):
        return {
            "raw": _text(value),
            "entries_text": [],
            "entries": [],
            "valid": False,
            "errors": [f"expected a semicolon-separated string, got {type(value).__name__}"],
        }
    text = _text(value)
    if text == "":
        return {
            "raw": text,
            "entries_text": [],
            "entries": [],
            "valid": False,
            "errors": ["reservation list is empty"],
        }
    parts = text.split(";")
    errors: List[str] = []
    entries: List[int] = []
    for index, part in enumerate(parts):
        if part == "":
            errors.append(f"entry {index} is empty")
            continue
        if not re.fullmatch(r"[0-9]+", part):
            errors.append(f"entry {index} '{part}' is not a non-negative integer")
            continue
        entries.append(int(part))
    return {
        "raw": text,
        "entries_text": parts,
        "entries": entries,
        "valid": not errors,
        "errors": errors,
    }


def _parse_trusted_modules(value: Any) -> Dict[str, Any]:
    if isinstance(value, (list, dict)):
        return {
            "raw": _text(value),
            "entries": [],
            "valid": False,
            "errors": [f"expected a semicolon-separated string, got {type(value).__name__}"],
        }
    text = _text(value)
    if text == "":
        return {"raw": text, "entries": [], "valid": True, "errors": []}
    parts = text.split(";")
    errors: List[str] = []
    entries: List[str] = []
    for index, part in enumerate(parts):
        if part == "":
            errors.append(f"entry {index} is empty")
            continue
        entries.append(part)
    return {
        "raw": text,
        "entries": entries,
        "valid": not errors,
        "errors": errors,
    }


def _cpu_partitions(cpu_count: int, execution_profile: Optional[str]) -> Tuple[str, List[Dict[str, Any]]]:
    """Per-CPU roles/classes from core/kernel/src/sched/cpu_partition.c."""
    if cpu_count <= 0 or execution_profile not in EXECUTION_PROFILES:
        return "UNKNOWN", []
    rows: List[Dict[str, Any]] = []

    def add(cpu: int, role: str, classes: Sequence[str]) -> None:
        rows.append({
            "cpu_id": cpu,
            "role": role,
            "allowed_sched_classes": list(classes),
        })

    if cpu_count == 1:
        add(0, "SYSTEM", ALL_SINGLE_CORE_CLASSES)
        return "TEMPORAL", rows
    strategy = "SPATIAL"
    if cpu_count == 2:
        if execution_profile == "MIX":
            add(0, "SYSTEM", ("SYSTEM", "FIFO_RT", "DEADLINE_RT"))
            add(1, "BEST_EFFORT", FAIR_CLASSES)
        elif execution_profile == "RT":
            add(0, "SYSTEM", ("SYSTEM", "FIFO_RT", "DEADLINE_RT"))
            add(1, "REALTIME", RT_CLASSES)
        else:
            for i in range(2):
                add(i, "SYSTEM", GP_SCHED_CLASSES)
        return strategy, rows
    if cpu_count == 3:
        if execution_profile == "GP":
            for i in range(3):
                add(i, "SYSTEM", GP_SCHED_CLASSES)
        elif execution_profile == "RT":
            add(0, "SYSTEM", SYSTEM_CLASSES)
            add(1, "REALTIME", RT_CLASSES)
            add(2, "SPARE", NO_CLASSES)
        else:
            add(0, "SYSTEM", SYSTEM_CLASSES)
            add(1, "REALTIME", RT_CLASSES)
            add(2, "BEST_EFFORT", FAIR_CLASSES)
        return strategy, rows
    # Four or more CPUs.
    if execution_profile == "MIX":
        add(0, "SYSTEM", SYSTEM_CLASSES)
        add(1, "REALTIME", RT_CLASSES)
        add(2, "REALTIME", RT_CLASSES)
        for i in range(3, cpu_count):
            add(i, "BEST_EFFORT", FAIR_CLASSES)
    elif execution_profile == "GP":
        for i in range(cpu_count):
            add(i, "SYSTEM", GP_SCHED_CLASSES)
    else:
        add(0, "SYSTEM", SYSTEM_CLASSES)
        for i in range(1, cpu_count):
            add(i, "REALTIME", RT_CLASSES)
    return strategy, rows


def _entry_for_cpu(entries: Sequence[int], cpu: int) -> Optional[int]:
    """The kernel rule: the last entry also counts for all later CPUs."""
    return entries[min(cpu, len(entries) - 1)] if entries else None


def _reservation_source(
    list_source: str,
    raw: str,
    index: int,
    total: int,
    cpu: int,
) -> str:
    label = "last" if index == total - 1 else str(index)
    suffix = ""
    if index == total - 1 and cpu > index:
        suffix = " (last entry applies to later CPUs)"
    return f"{list_source}:BHARAT_SCHED_SYSTEM_BUDGET_US[{label}]{suffix}"


def evaluate_target(
    raw: Dict[str, Any],
    *,
    path: str = "<in-memory>",
    resolved: Any = None,
    resolution_error: Optional[str] = None,
    repo_root: Path = REPO_ROOT,
    known_boot_modules: Optional[Set[str]] = None,
) -> Dict[str, Any]:
    """Evaluate one raw target mapping and return a deterministic report dict."""
    findings = Findings()
    missing_evidence: Set[str] = set()
    unknown_fields: Set[str] = set()

    name = str(raw.get("name") or Path(path).stem)
    kind = str(raw.get("kind") or "unknown")
    raw_build = _mapping(raw.get("build"))
    raw_defs = _mapping(raw_build.get("cmake_defs"))
    raw_userspace = _mapping(raw.get("userspace"))
    raw_run = _mapping(raw.get("run"))

    if resolution_error:
        findings.violation(
            "target_resolution_failed",
            f"target_resolver did not accept this target: {resolution_error}",
            field="target",
        )

    if resolved is not None:
        effective_defs = dict(getattr(resolved.build, "cmake_defs", {}) or {})
        resolved_services_graph = _mapping(
            _mapping(getattr(resolved, "source_metadata", {}) or {}).get("resolved_service_graph")
        )
        services = {
            str(k): str(_mapping(v).get("state", "unknown"))
            for k, v in resolved_services_graph.items()
            if k != "_metadata"
        }
        runtime_model = getattr(resolved.userspace, "runtime_model", "full")
        runtime_source = "explicit" if "runtime_model" in raw_userspace else "inherited_default"
        root_component = getattr(resolved.userspace, "root_component", None)
    else:
        effective_defs = dict(raw_defs)
        raw_services = _mapping(raw.get("services"))
        services = {
            str(k): str(_mapping(v).get("state", "unknown"))
            for k, v in raw_services.items()
        }
        runtime_model = str(raw_userspace.get("runtime_model", "full"))
        runtime_source = "explicit" if "runtime_model" in raw_userspace else "inherited_default"
        root_component = raw_userspace.get("root_component")

    def def_source(key: str) -> str:
        if key in raw_defs:
            return "explicit"
        if key in effective_defs:
            return "pack"
        return "inherited_default"

    def has_def(key: str) -> bool:
        return key in effective_defs

    # ------------------------------------------------------------------
    # Architecture, board, profiles, memory model
    # ------------------------------------------------------------------
    arch_raw = raw.get("arch")
    if isinstance(arch_raw, str) and arch_raw.strip():
        arch = arch_raw.strip().lower()
        arch_source = "explicit"
        if arch not in ARCHITECTURES:
            findings.unsupported(
                "unknown_architecture",
                f"architecture '{arch_raw}' is not one of the five primary architectures",
                field="arch",
            )
            missing_evidence.add("architecture")
    else:
        arch = None
        arch_source = "unknown"
        unknown_fields.add("architecture")
        missing_evidence.add("architecture")
        findings.unsupported(
            "unknown_architecture",
            "target does not declare an architecture",
            field="arch",
        )

    board_raw = raw.get("board")
    board = str(board_raw) if board_raw is not None else None
    if board is None:
        unknown_fields.add("board")

    kind_value = str(raw.get("kind")) if raw.get("kind") is not None else None

    device_profile_yaml_raw = raw.get("device_profile")
    device_profile_yaml = _norm_upper(device_profile_yaml_raw) if device_profile_yaml_raw is not None else None
    if device_profile_yaml is None:
        unknown_fields.add("device_profile")

    if has_def("BHARAT_DEVICE_PROFILE"):
        device_profile_effective = _norm_upper(effective_defs.get("BHARAT_DEVICE_PROFILE"))
        device_profile_effective_source = def_source("BHARAT_DEVICE_PROFILE")
    else:
        device_profile_effective = DEFAULT_DEVICE_PROFILE
        device_profile_effective_source = "inherited_default"

    execution_resolved = _execution_profile_for_device(device_profile_effective)
    if (
        device_profile_yaml is not None
        and _execution_profile_for_device(device_profile_yaml) != execution_resolved
    ):
        findings.advisory(
            "device_profile_mismatch",
            "YAML device_profile '{}' maps to execution profile '{}' while effective "
            "BHARAT_DEVICE_PROFILE '{}' maps to '{}'".format(
                device_profile_yaml,
                _execution_profile_for_device(device_profile_yaml),
                device_profile_effective,
                execution_resolved,
            ),
            field="device_profile",
        )
    execution_declared_raw = raw.get("execution_profile")
    if execution_declared_raw is not None and str(execution_declared_raw).strip() != "":
        execution_declared = _norm_upper(execution_declared_raw)
        execution_declared_source = "explicit"
        if execution_declared not in EXECUTION_PROFILES:
            findings.violation(
                "malformed_execution_profile",
                f"execution_profile '{execution_declared_raw}' is not one of GP, RT, MIX",
                field="execution_profile",
            )
    else:
        execution_declared = None
        execution_declared_source = "not_configured"
        unknown_fields.add("declared_execution_profile")

    if (
        execution_declared in EXECUTION_PROFILES
        and execution_declared != execution_resolved
    ):
        findings.violation(
            "execution_profile_mismatch",
            "declared execution_profile '{}' disagrees with the effective kernel profile '{}' "
            "resolved from BHARAT_DEVICE_PROFILE '{}'".format(
                execution_declared, execution_resolved, device_profile_effective
            ),
            field="execution_profile",
            details={
                "declared": execution_declared,
                "resolved": execution_resolved,
                "effective_device_profile": device_profile_effective,
            },
        )

    # Memory model via the existing repository authority (tools.pack_resolver.facts).
    memory_model: Optional[str] = None
    memory_source = "unknown"
    if arch in ARCHITECTURES:
        memory_raw = {
            "name": name,
            "arch": arch,
            "device_profile": device_profile_effective.lower(),
            "build": {"cmake_defs": effective_defs},
        }
        try:
            memory_model = facts.target_memory_model(memory_raw)
        except ValueError as exc:
            message = str(exc)
            if "only one is possible" in message:
                findings.violation(
                    "conflicting_memory_model",
                    f"memory model switches conflict: {message}",
                    field="build.cmake_defs",
                )
            else:
                findings.violation(
                    "malformed_memory_switch",
                    f"memory model switch is malformed: {message}",
                    field="build.cmake_defs",
                )
            missing_evidence.add("memory_model")
        if memory_model is not None:
            if any(facts.MEMORY_SWITCHES[k] == memory_model for k in facts.MEMORY_SWITCHES if k in effective_defs):
                active = next(
                    (k for k, model in facts.MEMORY_SWITCHES.items()
                     if model == memory_model and k in effective_defs),
                    None,
                )
                memory_source = def_source(active) if active else "inherited_default"
            elif device_profile_effective.lower() in facts.SMALL_DEVICE_PROFILES:
                memory_source = "derived_from_device_profile"
            elif arch in facts.ARCHITECTURES_32_BIT:
                memory_source = "inherited_default"
            else:
                memory_source = "inherited_default"
            if arch in facts.ARCHITECTURES_32_BIT and memory_model == "MMU_FULL":
                findings.violation(
                    "unsupported_memory_model_for_arch",
                    f"architecture '{arch}' does not support MMU_FULL",
                    field="build.cmake_defs",
                )
    else:
        missing_evidence.add("memory_model")

    personality_yaml_raw = raw.get("personality_profile")
    personality_yaml = str(personality_yaml_raw).strip().lower() if personality_yaml_raw is not None else None
    if personality_yaml is None:
        unknown_fields.add("personality_profile")
    personality_effective = _norm_upper(effective_defs.get("BHARAT_PERSONALITY_PROFILE")).lower()
    if (
        personality_yaml is not None
        and personality_effective
        and personality_yaml != personality_effective
    ):
        findings.advisory(
            "personality_profile_mismatch",
            "YAML personality_profile '{}' differs from effective BHARAT_PERSONALITY_PROFILE '{}'".format(
                personality_yaml, personality_effective
            ),
            field="personality_profile",
        )
    if personality_yaml is not None and personality_yaml not in KNOWN_PERSONALITIES:
        findings.advisory(
            "unknown_personality_profile",
            f"personality_profile '{personality_yaml}' is outside the documented set",
            field="personality_profile",
        )
    personality_for_group = personality_yaml or personality_effective or "unknown"

    # ------------------------------------------------------------------
    # CPU counts
    # ------------------------------------------------------------------
    # Requested CPU count: run.smp, with runner_qemu.py's documented default of 1.
    if "smp" in raw_run:
        smp_value, smp_error = _parse_positive_cmake_int(raw_run.get("smp"))
        if smp_error:
            findings.violation(
                "invalid_cpu_count",
                f"run.smp is invalid: {smp_error}",
                field="run.smp",
            )
            requested: Optional[int] = None
            requested_source = "explicit"
        elif smp_value is not None and smp_value > MAX_SUPPORTED_CPUS:
            findings.violation(
                "invalid_cpu_count",
                f"run.smp {smp_value} exceeds the kernel limit of {MAX_SUPPORTED_CPUS} CPUs",
                field="run.smp",
            )
            requested = None
            requested_source = "explicit"
        else:
            requested = smp_value
            requested_source = "explicit"
    elif kind == "qemu_target":
        requested = 1
        requested_source = "inherited_default"
    else:
        requested = None
        requested_source = "unknown"
        unknown_fields.add("requested_cpu_count")
        missing_evidence.add("cpu_count")
        findings.unsupported(
            "cpu_count_unknown",
            "target kind '{}' has no run.smp and no documented default CPU count; "
            "the tool does not guess a board CPU count".format(kind),
            field="run.smp",
        )

    if "required_online_cpus" in raw_run:
        required_online, required_error = _parse_positive_cmake_int(raw_run.get("required_online_cpus"))
        if required_error:
            findings.violation(
                "invalid_cpu_count",
                f"run.required_online_cpus is invalid: {required_error}",
                field="run.required_online_cpus",
            )
            required_online = None
            required_source = "explicit"
        else:
            required_source = "explicit"
    else:
        required_online = None
        required_source = "not_configured"

    if has_def("BHARAT_MAX_CORES"):
        max_cores, max_error = _parse_positive_cmake_int(effective_defs.get("BHARAT_MAX_CORES"))
        max_cores_source = def_source("BHARAT_MAX_CORES")
        if max_error:
            findings.violation(
                "invalid_cpu_count",
                f"BHARAT_MAX_CORES is invalid: {max_error}",
                field="build.cmake_defs.BHARAT_MAX_CORES",
            )
            max_cores = None
        elif max_cores is not None and max_cores > MAX_SUPPORTED_CPUS:
            findings.violation(
                "invalid_cpu_count",
                f"BHARAT_MAX_CORES {max_cores} exceeds the kernel limit of {MAX_SUPPORTED_CPUS}",
                field="build.cmake_defs.BHARAT_MAX_CORES",
            )
            max_cores = None
    else:
        max_cores = DEFAULT_MAX_CORES
        max_cores_source = "inherited_default"

    if has_def("BHARAT_LOGICAL_CPU_COUNT"):
        logical_override, logical_error = _parse_positive_cmake_int(
            effective_defs.get("BHARAT_LOGICAL_CPU_COUNT")
        )
        logical_source = def_source("BHARAT_LOGICAL_CPU_COUNT")
        if logical_error:
            findings.violation(
                "invalid_cpu_count",
                f"BHARAT_LOGICAL_CPU_COUNT is invalid: {logical_error}",
                field="build.cmake_defs.BHARAT_LOGICAL_CPU_COUNT",
            )
            logical_override = None
        elif logical_override is not None and logical_override > MAX_SUPPORTED_CPUS:
            findings.violation(
                "invalid_cpu_count",
                f"BHARAT_LOGICAL_CPU_COUNT {logical_override} exceeds the kernel limit of {MAX_SUPPORTED_CPUS}",
                field="build.cmake_defs.BHARAT_LOGICAL_CPU_COUNT",
            )
            logical_override = None
    else:
        logical_override = None
        logical_source = "not_configured"

    if requested is not None and max_cores is not None and requested > max_cores:
        findings.violation(
            "cpu_count_inconsistent",
            f"run.smp {requested} exceeds BHARAT_MAX_CORES {max_cores}",
            field="run.smp",
        )
    if required_online is not None and requested is not None and required_online > requested:
        findings.violation(
            "cpu_count_inconsistent",
            f"run.required_online_cpus {required_online} exceeds run.smp {requested}",
            field="run.required_online_cpus",
        )
    if logical_override is not None and max_cores is not None and logical_override > max_cores:
        findings.violation(
            "cpu_count_inconsistent",
            f"BHARAT_LOGICAL_CPU_COUNT {logical_override} exceeds BHARAT_MAX_CORES {max_cores}",
            field="build.cmake_defs.BHARAT_LOGICAL_CPU_COUNT",
        )
    if (
        logical_override is not None
        and requested is not None
        and logical_override != requested
    ):
        findings.advisory(
            "logical_cpu_count_differs_from_requested",
            f"BHARAT_LOGICAL_CPU_COUNT {logical_override} differs from run.smp {requested}",
            field="build.cmake_defs.BHARAT_LOGICAL_CPU_COUNT",
        )

    effective_cpu_count = requested

    # ------------------------------------------------------------------
    # Strict budget policy, system reservation period/list, trusted modules
    # ------------------------------------------------------------------
    if has_def("BHARAT_SCHED_BUDGET_REQUIRED"):
        strict_raw = effective_defs.get("BHARAT_SCHED_BUDGET_REQUIRED")
        strict_value, strict_error = _parse_bool_cmake(strict_raw)
        strict_source = def_source("BHARAT_SCHED_BUDGET_REQUIRED")
        if strict_error:
            findings.violation(
                "malformed_budget_required",
                f"BHARAT_SCHED_BUDGET_REQUIRED is malformed: {strict_error}",
                field="build.cmake_defs.BHARAT_SCHED_BUDGET_REQUIRED",
            )
        strict_raw_text = _text(strict_raw)
    else:
        strict_raw = None
        strict_raw_text = None
        strict_value = DEFAULT_STRICT_BUDGET_REQUIRED
        strict_source = "inherited_default"

    if strict_value is True and execution_resolved == "GP":
        findings.violation(
            "strict_budget_on_gp",
            "BHARAT_SCHED_BUDGET_REQUIRED is enabled on the GP execution profile, "
            "which has no time-budget support",
            field="build.cmake_defs.BHARAT_SCHED_BUDGET_REQUIRED",
        )

    # System reservation period.
    if has_def("BHARAT_SCHED_SYSTEM_PERIOD_US"):
        period_raw = effective_defs.get("BHARAT_SCHED_SYSTEM_PERIOD_US")
        period_source = def_source("BHARAT_SCHED_SYSTEM_PERIOD_US")
    else:
        period_raw = DEFAULT_SYSTEM_PERIOD_US
        period_source = "inherited_default"
    period_value, period_error = _parse_system_period(period_raw)
    period_valid = period_error is None
    if period_error:
        findings.violation(
            "malformed_system_period",
            f"BHARAT_SCHED_SYSTEM_PERIOD_US is malformed: {period_error}",
            field="build.cmake_defs.BHARAT_SCHED_SYSTEM_PERIOD_US",
        )
    elif period_value is not None and not (
        MIN_SYSTEM_PERIOD_US <= period_value <= MAX_SYSTEM_PERIOD_US
    ):
        findings.violation(
            "system_period_out_of_range",
            f"BHARAT_SCHED_SYSTEM_PERIOD_US {period_value} is outside "
            f"{MIN_SYSTEM_PERIOD_US}..{MAX_SYSTEM_PERIOD_US} microseconds",
            field="build.cmake_defs.BHARAT_SCHED_SYSTEM_PERIOD_US",
        )
        period_valid = False

    # System reservation list.
    if has_def("BHARAT_SCHED_SYSTEM_BUDGET_US"):
        reservation_raw = effective_defs.get("BHARAT_SCHED_SYSTEM_BUDGET_US")
        reservation_source_name = def_source("BHARAT_SCHED_SYSTEM_BUDGET_US")
    else:
        reservation_raw = DEFAULT_SYSTEM_BUDGET_US
        reservation_source_name = "inherited_default"
    reservation = _parse_reservation_list(reservation_raw)
    if not reservation["valid"]:
        findings.violation(
            "malformed_reservation_list",
            "BHARAT_SCHED_SYSTEM_BUDGET_US is malformed: " + "; ".join(reservation["errors"]),
            field="build.cmake_defs.BHARAT_SCHED_SYSTEM_BUDGET_US",
        )
        missing_evidence.add("system_reservation")
    entries: List[int] = reservation["entries"] if reservation["valid"] else []

    if entries:
        if period_valid and period_value is not None:
            too_large = [v for v in entries if v >= period_value]
            if too_large:
                findings.violation(
                    "reservation_not_below_period",
                    f"system reservation value(s) {sorted(set(too_large))} are equal to or "
                    f"above the period {period_value} microseconds",
                    field="build.cmake_defs.BHARAT_SCHED_SYSTEM_BUDGET_US",
                )
        if execution_resolved == "GP" and any(v > 0 for v in entries):
            findings.violation(
                "system_reservation_on_gp",
                "nonzero system reservations are configured on the GP execution profile, "
                "which has no time budgets",
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_BUDGET_US",
            )
        if any(v > 0 for v in entries) and strict_value is False:
            findings.advisory(
                "system_reservation_without_strict_policy",
                "system reservations are enabled without BHARAT_SCHED_BUDGET_REQUIRED; "
                "programs without budgets are not limited",
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_BUDGET_US",
            )
        if execution_resolved in ("RT", "MIX") and strict_value is False:
            findings.advisory(
                "strict_budget_not_enabled",
                f"{execution_resolved} product does not enable BHARAT_SCHED_BUDGET_REQUIRED; "
                "this is a rollout warning, not a kernel-rule violation",
                field="build.cmake_defs.BHARAT_SCHED_BUDGET_REQUIRED",
                cpu_ids=range(effective_cpu_count) if effective_cpu_count else None,
            )
        if effective_cpu_count is not None and len(entries) > effective_cpu_count:
            unused = list(range(effective_cpu_count, len(entries)))
            findings.advisory(
                "unused_reservation_entries",
                f"reservation list has {len(entries)} entries for {effective_cpu_count} CPUs; "
                f"entries at index {unused} are never used",
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_BUDGET_US",
            )
    elif execution_resolved in ("RT", "MIX") and strict_value is False:
        findings.advisory(
            "strict_budget_not_enabled",
            f"{execution_resolved} product does not enable BHARAT_SCHED_BUDGET_REQUIRED; "
            "this is a rollout warning, not a kernel-rule violation",
            field="build.cmake_defs.BHARAT_SCHED_BUDGET_REQUIRED",
            cpu_ids=range(effective_cpu_count) if effective_cpu_count else None,
        )

    # Time kept for threads that hold a lock, in the same period and with the same list rule.
    if has_def("BHARAT_SCHED_LOCK_BUDGET_US"):
        lock_raw = effective_defs.get("BHARAT_SCHED_LOCK_BUDGET_US")
        lock_source_name = def_source("BHARAT_SCHED_LOCK_BUDGET_US")
    else:
        lock_raw = DEFAULT_LOCK_BUDGET_US
        lock_source_name = "inherited_default"
    lock_field = "build.cmake_defs.BHARAT_SCHED_LOCK_BUDGET_US"
    lock_reservation = _parse_reservation_list(lock_raw)
    lock_entries: List[int] = lock_reservation["entries"] if lock_reservation["valid"] else []
    if not lock_reservation["valid"]:
        findings.violation(
            "malformed_lock_reservation_list",
            "BHARAT_SCHED_LOCK_BUDGET_US is malformed: " + "; ".join(lock_reservation["errors"]),
            field=lock_field,
        )
        missing_evidence.add("lock_reservation")
    if any(v > 0 for v in lock_entries) and strict_value is False:
        findings.violation(
            "lock_reservation_without_strict_policy",
            "BHARAT_SCHED_LOCK_BUDGET_US needs BHARAT_SCHED_BUDGET_REQUIRED",
            field=lock_field,
        )
    if lock_entries and period_valid and period_value is not None:
        lock_too_large = [v for v in lock_entries if v >= period_value]
        if lock_too_large:
            findings.violation(
                "lock_reservation_not_below_period",
                f"lock reservation value(s) {sorted(set(lock_too_large))} are equal to or "
                f"above the period {period_value} microseconds",
                field=lock_field,
            )
        elif entries and all(v < period_value for v in entries):
            # As in CMake, for every list entry, whether or not the target has that CPU.
            no_time = [
                cpu for cpu in range(max(len(entries), len(lock_entries)))
                if (_entry_for_cpu(entries, cpu) or 0) + (_entry_for_cpu(lock_entries, cpu) or 0)
                >= period_value
            ]
            if no_time:
                findings.violation(
                    "reservations_leave_no_time",
                    f"system and lock reservations together leave no time for programs at "
                    f"list index {no_time}",
                    field=lock_field,
                )
    if effective_cpu_count is not None and len(lock_entries) > effective_cpu_count:
        findings.advisory(
            "unused_lock_reservation_entries",
            f"lock reservation list has {len(lock_entries)} entries for {effective_cpu_count} CPUs",
            field=lock_field,
        )

    # Trusted system modules.
    if known_boot_modules is None:
        known_boot_modules = discover_known_boot_modules(repo_root)
    if has_def("BHARAT_SCHED_SYSTEM_MODULES"):
        modules_raw = effective_defs.get("BHARAT_SCHED_SYSTEM_MODULES")
        modules_source = def_source("BHARAT_SCHED_SYSTEM_MODULES")
        modules_explicit = True
    else:
        modules_raw = DEFAULT_SYSTEM_MODULES
        modules_source = "inherited_default"
        modules_explicit = False
    modules = _parse_trusted_modules(modules_raw)
    unknown_modules: List[str] = []
    if not modules["valid"]:
        findings.violation(
            "malformed_trusted_modules",
            "BHARAT_SCHED_SYSTEM_MODULES is malformed: " + "; ".join(modules["errors"]),
            field="build.cmake_defs.BHARAT_SCHED_SYSTEM_MODULES",
        )
    else:
        unknown_modules = sorted(m for m in modules["entries"] if m not in known_boot_modules)
        if unknown_modules:
            findings.violation(
                "unknown_trusted_module",
                "BHARAT_SCHED_SYSTEM_MODULES names unknown boot module(s): "
                + ", ".join(unknown_modules),
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_MODULES",
                details={"unknown_modules": unknown_modules},
            )
        if not modules["entries"] and strict_value is True:
            findings.advisory(
                "no_trusted_system_modules",
                "BHARAT_SCHED_SYSTEM_MODULES is empty; no boot module starts with a system priority",
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_MODULES",
            )
        if modules_explicit and strict_value is False:
            findings.advisory(
                "trusted_modules_ignored_without_strict_policy",
                "BHARAT_SCHED_SYSTEM_MODULES is configured but BHARAT_SCHED_BUDGET_REQUIRED is off; "
                "the kernel ignores the list without the option",
                field="build.cmake_defs.BHARAT_SCHED_SYSTEM_MODULES",
            )
        if modules_explicit and services and modules["entries"]:
            absent = sorted(
                m for m in modules["entries"]
                if m.rsplit("/", 1)[-1] not in services
            )
            if absent:
                findings.advisory(
                    "trusted_module_not_in_target_services",
                    "trusted module(s) are not in the resolved service graph of this target: "
                    + ", ".join(absent),
                    field="build.cmake_defs.BHARAT_SCHED_SYSTEM_MODULES",
                    details={"modules": absent},
                )

    # ------------------------------------------------------------------
    # Per-CPU capacity report
    # ------------------------------------------------------------------
    strategy, partition_rows = _cpu_partitions(effective_cpu_count or 0, execution_resolved)
    cpus: List[Dict[str, Any]] = []
    expanded_entries: List[Optional[int]] = []
    expanded_lock_entries: List[Optional[int]] = []
    if effective_cpu_count is not None:
        for cpu in range(effective_cpu_count):
            row = partition_rows[cpu]
            reservation_value: Optional[int] = None
            source_desc = "unknown"
            if entries:
                index = min(cpu, len(entries) - 1)
                reservation_value = entries[index]
                source_desc = _reservation_source(
                    reservation_source_name,
                    reservation["raw"],
                    index,
                    len(entries),
                    cpu,
                )
            elif reservation["valid"]:
                # Valid list with no entries cannot happen (empty is invalid).
                source_desc = f"{reservation_source_name}:BHARAT_SCHED_SYSTEM_BUDGET_US"
            expanded_entries.append(reservation_value)
            lock_value = _entry_for_cpu(lock_entries, cpu)
            expanded_lock_entries.append(lock_value)
            unreserved: Optional[int] = None
            percent: Optional[float] = None
            if (
                reservation_value is not None
                and lock_value is not None
                and period_valid
                and period_value is not None
            ):
                reserved = reservation_value + lock_value
                unreserved = period_value - reserved
                percent = round((reserved * 100.0) / period_value, 4)
            cpu_missing: List[str] = []
            if reservation_value is None:
                cpu_missing.append("system_reservation")
            if lock_value is None:
                cpu_missing.append("lock_reservation")
            if not period_valid:
                cpu_missing.append("system_reservation_period")
            takes_rt = any(c in RT_CLASSES for c in row["allowed_sched_classes"])
            cpus.append({
                "cpu_id": cpu,
                "partition": strategy,
                "role": row["role"],
                "allowed_sched_classes": list(row["allowed_sched_classes"]),
                "takes_real_time_programs": takes_rt,
                "configured_system_reservation_us": reservation_value,
                "configured_lock_reservation_us": lock_value,
                "reservation_source": source_desc,
                "system_reservation_period_us": period_value if period_valid else None,
                "unreserved_capacity_us": unreserved,
                "reservation_percent": percent,
                "unreserved_capacity_note": UNRESERVED_CAPACITY_NOTE,
                "home_cpu_budget_note": HOME_CPU_BUDGET_NOTE,
                "warnings": [],
                "missing_evidence": sorted(set(cpu_missing)),
            })

    # Fill per-CPU warning lists from advisory/unsupported findings applicable to a CPU.
    sorted_findings = findings.sorted()
    for cpu_row in cpus:
        cpu_id = cpu_row["cpu_id"]
        codes = sorted({
            f["code"]
            for f in sorted_findings
            if f["severity"] in (SEVERITY_ADVISORY, SEVERITY_UNSUPPORTED)
            and ("cpu_ids" not in f or cpu_id in f["cpu_ids"])
        })
        cpu_row["warnings"] = codes

    # ------------------------------------------------------------------
    # Status and record
    # ------------------------------------------------------------------
    violation_count = sum(1 for f in sorted_findings if f["severity"] == SEVERITY_VIOLATION)
    advisory_count = sum(1 for f in sorted_findings if f["severity"] == SEVERITY_ADVISORY)
    unsupported_count = sum(1 for f in sorted_findings if f["severity"] == SEVERITY_UNSUPPORTED)

    if violation_count:
        status = STATUS_INVALID
    elif unsupported_count or missing_evidence:
        status = STATUS_UNRESOLVED
    else:
        status = STATUS_VALID

    return {
        "path": path,
        "name": name,
        "kind": kind_value,
        "resolution": {
            "resolved": resolved is not None,
            "error": resolution_error,
        },
        "architecture": _source_value(arch, arch_source, raw=arch_raw,
                                      valid=arch in ARCHITECTURES if arch else False),
        "board": board,
        "device_profile": {
            "yaml": _source_value(device_profile_yaml,
                                  "explicit" if device_profile_yaml is not None else "unknown"),
            "effective": _source_value(device_profile_effective,
                                       device_profile_effective_source),
        },
        "execution_profile": {
            "declared": _source_value(execution_declared, execution_declared_source,
                                      raw=execution_declared_raw,
                                      valid=execution_declared in EXECUTION_PROFILES
                                      or execution_declared is None),
            "resolved": _source_value(
                execution_resolved,
                "derived_from_device_profile",
                detail="CMakeLists.txt rule from BHARAT_DEVICE_PROFILE",
            ),
        },
        "memory_model": _source_value(
            memory_model,
            memory_source if memory_model is not None else "unknown",
            valid=memory_model is not None,
        ),
        "personality_profile": {
            "yaml": _source_value(
                personality_yaml,
                "explicit" if personality_yaml is not None else "unknown",
                valid=(personality_yaml in KNOWN_PERSONALITIES)
                if personality_yaml is not None else False,
            ),
            "effective": _source_value(
                personality_effective or None,
                def_source("BHARAT_PERSONALITY_PROFILE")
                if has_def("BHARAT_PERSONALITY_PROFILE") else "unknown",
            ),
        },
        "runtime_model": {
            "value": runtime_model,
            "source": runtime_source,
            "root_component": root_component,
        },
        "configured_services": [
            {"name": svc, "state": services[svc]} for svc in sorted(services)
        ],
        "cpu": {
            "requested": _source_value(requested, requested_source,
                                       raw=raw_run.get("smp") if "smp" in raw_run else None,
                                       valid=requested is not None or requested_source != "explicit"),
            "required_online": _source_value(required_online, required_source,
                                             raw=raw_run.get("required_online_cpus")
                                             if "required_online_cpus" in raw_run else None,
                                             valid=required_online is not None
                                             or required_source != "explicit"),
            "max_supported": _source_value(max_cores, max_cores_source),
            "logical_override": _source_value(logical_override, logical_source),
            "effective": _source_value(effective_cpu_count, requested_source),
            "scale": (
                "UNKNOWN" if effective_cpu_count is None
                else ("SINGLE_CORE" if effective_cpu_count == 1 else "SMP")
            ),
        },
        "strict_budget_enforcement": _source_value(
            strict_value,
            strict_source,
            raw=strict_raw_text,
            valid=strict_value is not None,
        ),
        "system_reservation_period_us": _source_value(
            period_value,
            period_source,
            raw=period_raw,
            valid=period_valid,
        ),
        "system_reservations_us": {
            "entries": entries if reservation["valid"] else [],
            "raw": reservation["raw"],
            "source": reservation_source_name,
            "valid": reservation["valid"],
            "errors": reservation["errors"],
            "expanded": expanded_entries,
        },
        "lock_reservations_us": {
            "entries": lock_entries,
            "raw": lock_reservation["raw"],
            "source": lock_source_name,
            "valid": lock_reservation["valid"],
            "errors": lock_reservation["errors"],
            "expanded": expanded_lock_entries,
        },
        "trusted_system_modules": {
            "entries": modules["entries"] if modules["valid"] else [],
            "raw": modules["raw"],
            "source": modules_source,
            "valid": modules["valid"],
            "errors": modules["errors"],
            "unknown_entries": unknown_modules,
        },
        "partition": {
            "strategy": strategy,
            "cpus": cpus,
            "unreserved_capacity_note": UNRESERVED_CAPACITY_NOTE,
            "home_cpu_budget_note": HOME_CPU_BUDGET_NOTE,
        },
        "status": status,
        "violation_count": violation_count,
        "advisory_count": advisory_count,
        "unsupported_count": unsupported_count,
        "findings": sorted_findings,
        "missing_evidence": sorted(missing_evidence),
        "unknown_fields": sorted(unknown_fields),
    }


def evaluate_target_file(
    path: Path,
    *,
    repo_root: Path = REPO_ROOT,
    rel_path: Optional[str] = None,
    known_boot_modules: Optional[Set[str]] = None,
) -> Dict[str, Any]:
    if rel_path is None:
        try:
            rel_path = path.resolve().relative_to(repo_root.resolve()).as_posix()
        except ValueError:
            rel_path = path.as_posix()
    raw, load_error = _load_raw_target(path)
    if raw is None:
        findings = Findings()
        findings.violation(
            "malformed_yaml",
            f"target YAML could not be parsed: {load_error}",
            field="target",
        )
        items = findings.sorted()
        return {
            "path": rel_path,
            "name": Path(rel_path).stem,
            "kind": None,
            "resolution": {"resolved": False, "error": load_error},
            "architecture": _source_value(None, "unknown", valid=False),
            "board": None,
            "device_profile": {
                "yaml": _source_value(None, "unknown", valid=False),
                "effective": _source_value(None, "unknown", valid=False),
            },
            "execution_profile": {
                "declared": _source_value(None, "unknown", valid=False),
                "resolved": _source_value(None, "unknown", valid=False),
            },
            "memory_model": _source_value(None, "unknown", valid=False),
            "personality_profile": {
                "yaml": _source_value(None, "unknown", valid=False),
                "effective": _source_value(None, "unknown", valid=False),
            },
            "runtime_model": {"value": None, "source": "unknown", "root_component": None},
            "configured_services": [],
            "cpu": {
                "requested": _source_value(None, "unknown", valid=False),
                "required_online": _source_value(None, "unknown", valid=False),
                "max_supported": _source_value(None, "unknown", valid=False),
                "logical_override": _source_value(None, "unknown", valid=False),
                "effective": _source_value(None, "unknown", valid=False),
                "scale": "UNKNOWN",
            },
            "strict_budget_enforcement": _source_value(None, "unknown", valid=False),
            "system_reservation_period_us": _source_value(None, "unknown", valid=False),
            "system_reservations_us": {
                "entries": [], "raw": None, "source": "unknown", "valid": False,
                "errors": ["target YAML could not be parsed"], "expanded": [],
            },
            "lock_reservations_us": {
                "entries": [], "raw": None, "source": "unknown", "valid": False,
                "errors": ["target YAML could not be parsed"], "expanded": [],
            },
            "trusted_system_modules": {
                "entries": [], "raw": None, "source": "unknown", "valid": False,
                "errors": ["target YAML could not be parsed"], "unknown_entries": [],
            },
            "partition": {
                "strategy": "UNKNOWN",
                "cpus": [],
                "unreserved_capacity_note": UNRESERVED_CAPACITY_NOTE,
                "home_cpu_budget_note": HOME_CPU_BUDGET_NOTE,
            },
            "status": STATUS_INVALID,
            "violation_count": 1,
            "advisory_count": 0,
            "unsupported_count": 0,
            "findings": items,
            "missing_evidence": ["architecture", "cpu_count", "memory_model"],
            "unknown_fields": ["target"],
        }

    resolved, resolution_error = _resolve_file(path)
    return evaluate_target(
        raw,
        path=rel_path,
        resolved=resolved,
        resolution_error=resolution_error,
        repo_root=repo_root,
        known_boot_modules=known_boot_modules,
    )


# ---------------------------------------------------------------------------
# Repository audit and report serialization
# ---------------------------------------------------------------------------


def _target_status_counts(targets: Sequence[Dict[str, Any]]) -> Dict[str, int]:
    counts = {STATUS_VALID: 0, STATUS_INVALID: 0, STATUS_UNRESOLVED: 0}
    for target in targets:
        counts[target["status"]] = counts.get(target["status"], 0) + 1
    return counts


def _count_group(values: Iterable[Any]) -> Dict[str, int]:
    counts: Dict[str, int] = {}
    for value in values:
        key = str(value) if value is not None else "UNKNOWN"
        counts[key] = counts.get(key, 0) + 1
    return {k: counts[k] for k in sorted(counts)}


def build_report(
    targets: Sequence[Dict[str, Any]],
    *,
    selection: str,
    selected_paths: Sequence[str],
) -> Dict[str, Any]:
    ordered = sorted(targets, key=lambda t: (t.get("path") or "", t.get("name") or ""))
    severity_counts = {SEVERITY_VIOLATION: 0, SEVERITY_ADVISORY: 0, SEVERITY_UNSUPPORTED: 0}
    for target in ordered:
        for finding in target.get("findings", []):
            severity_counts[finding["severity"]] = severity_counts.get(finding["severity"], 0) + 1

    architecture = _count_group(
        (t.get("architecture", {}).get("value") or "UNKNOWN") for t in ordered
    )
    execution_profile = _count_group(
        (t.get("execution_profile", {}).get("resolved", {}).get("value") or "UNKNOWN")
        for t in ordered
    )
    memory_model = _count_group(
        MEMORY_MODEL_GROUPS.get(
            t.get("memory_model", {}).get("value"), t.get("memory_model", {}).get("value") or "UNKNOWN"
        )
        for t in ordered
    )
    cpu_scale = _count_group(t.get("cpu", {}).get("scale", "UNKNOWN") for t in ordered)
    personality = _count_group(
        t.get("personality_profile", {}).get("yaml", {}).get("value") or "UNKNOWN"
        for t in ordered
    )
    native_linux = {"native": 0, "linux": 0, "other": 0}
    for target in ordered:
        value = (
            target.get("personality_profile", {}).get("yaml", {}).get("value")
            or "UNKNOWN"
        )
        if value in ("native", "linux"):
            native_linux[value] += 1
        else:
            native_linux["other"] += 1

    migration_candidates = sorted(
        t["name"] for t in ordered
        if t.get("execution_profile", {}).get("resolved", {}).get("value") in ("RT", "MIX")
        and t.get("strict_budget_enforcement", {}).get("value") is False
    )
    invalid_targets = sorted(t["name"] for t in ordered if t["status"] == STATUS_INVALID)
    unresolved_targets = sorted(
        t["name"] for t in ordered
        if t["status"] == STATUS_UNRESOLVED
    )
    strict_enabled = sorted(
        t["name"] for t in ordered
        if t.get("strict_budget_enforcement", {}).get("value") is True
    )
    reservations_enabled = sorted(
        t["name"] for t in ordered
        if any((v or 0) > 0 for v in (t.get("system_reservations_us", {}).get("entries") or []))
    )

    return {
        "schema": REPORT_SCHEMA,
        "tool": TOOL_ID,
        "generator": TOOL_NAME,
        "schema_version": SCHEMA_VERSION,
        "disclaimer": DISCLAIMER,
        "scope": {"selection": selection, "targets": sorted(selected_paths)},
        "summary": {
            "total_targets": len(ordered),
            "status_counts": _target_status_counts(ordered),
            "severity_counts": severity_counts,
            "targets_with_violations": sum(1 for t in ordered if t["violation_count"]),
            "targets_with_advisories": sum(1 for t in ordered if t["advisory_count"]),
            "targets_with_unsupported_evidence": sum(
                1 for t in ordered if t["unsupported_count"] or t.get("missing_evidence")
            ),
            "strict_budget_enabled_count": len(strict_enabled),
            "system_reservation_enabled_count": len(reservations_enabled),
            "migration_candidates_count": len(migration_candidates),
            "groups": {
                "architecture": architecture,
                "execution_profile": execution_profile,
                "memory_model": memory_model,
                "cpu_scale": cpu_scale,
                "personality": personality,
                "native_linux": native_linux,
            },
        },
        "strict_budget_enabled_targets": strict_enabled,
        "system_reservation_enabled_targets": reservations_enabled,
        "product_migration_candidates": migration_candidates,
        "invalid_targets": invalid_targets,
        "unresolved_targets": unresolved_targets,
        "targets": ordered,
    }


def audit_repository(repo_root: Path = REPO_ROOT) -> Dict[str, Any]:
    known_modules = discover_known_boot_modules(repo_root)
    paths = discover_repository_target_paths(repo_root)
    targets = [
        evaluate_target_file(
            repo_root / rel,
            repo_root=repo_root,
            rel_path=rel,
            known_boot_modules=known_modules,
        )
        for rel in paths
    ]
    return build_report(targets, selection="all", selected_paths=paths)


def check_targets(
    repo_root: Path,
    target_paths: Sequence[str],
) -> Dict[str, Any]:
    known_modules = discover_known_boot_modules(repo_root)
    targets: List[Dict[str, Any]] = []
    rels: List[str] = []
    for item in target_paths:
        path = Path(item)
        if not path.is_absolute():
            path = repo_root / path
        try:
            rel = path.resolve().relative_to(repo_root.resolve()).as_posix()
        except ValueError:
            rel = path.as_posix()
        rels.append(rel)
        targets.append(
            evaluate_target_file(
                path,
                repo_root=repo_root,
                rel_path=rel,
                known_boot_modules=known_modules,
            )
        )
    return build_report(targets, selection="explicit", selected_paths=rels)


def render_json(report: Dict[str, Any]) -> str:
    return json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def _target_summary_row(target: Dict[str, Any]) -> Dict[str, str]:
    entries = target.get("system_reservations_us", {}).get("entries", [])
    expanded = target.get("system_reservations_us", {}).get("expanded", [])
    cpu_rows = target.get("partition", {}).get("cpus", [])
    reservation_expansion = ";".join(
        f"cpu{row['cpu_id']}:{row['configured_system_reservation_us']}"
        for row in cpu_rows
        if row.get("configured_system_reservation_us") is not None
    )
    finding_codes = {
        severity: ";".join(
            sorted(f["code"] for f in target.get("findings", []) if f["severity"] == severity)
        )
        for severity in (SEVERITY_VIOLATION, SEVERITY_ADVISORY, SEVERITY_UNSUPPORTED)
    }
    return {
        "path": target.get("path", ""),
        "target": target.get("name", ""),
        "kind": target.get("kind") or "",
        "arch": str((target.get("architecture") or {}).get("value") or ""),
        "board": target.get("board") or "",
        "device_profile_yaml": str(
            target.get("device_profile", {}).get("yaml", {}).get("value") or ""
        ),
        "device_profile_effective": str(
            target.get("device_profile", {}).get("effective", {}).get("value") or ""
        ),
        "execution_profile_declared": str(
            target.get("execution_profile", {}).get("declared", {}).get("value") or ""
        ),
        "execution_profile_resolved": str(
            target.get("execution_profile", {}).get("resolved", {}).get("value") or ""
        ),
        "memory_model": str((target.get("memory_model") or {}).get("value") or ""),
        "memory_model_source": str((target.get("memory_model") or {}).get("source") or ""),
        "personality_profile": str(
            target.get("personality_profile", {}).get("yaml", {}).get("value") or ""
        ),
        "runtime_model": str(target.get("runtime_model", {}).get("value") or ""),
        "requested_cpu_count": str(
            target.get("cpu", {}).get("requested", {}).get("value")
            if target.get("cpu", {}).get("requested", {}).get("value") is not None
            else ""
        ),
        "cpu_count_source": str(
            target.get("cpu", {}).get("effective", {}).get("source") or ""
        ),
        "required_online_cpus": str(
            target.get("cpu", {}).get("required_online", {}).get("value")
            if target.get("cpu", {}).get("required_online", {}).get("value") is not None
            else ""
        ),
        "max_supported_cpus": str(
            target.get("cpu", {}).get("max_supported", {}).get("value")
            if target.get("cpu", {}).get("max_supported", {}).get("value") is not None
            else ""
        ),
        "strict_budget_enforcement": str(
            target.get("strict_budget_enforcement", {}).get("value")
        ).lower() if target.get("strict_budget_enforcement", {}).get("value") is not None else "",
        "strict_policy_source": str(
            target.get("strict_budget_enforcement", {}).get("source") or ""
        ),
        "system_reservation_period_us": str(
            target.get("system_reservation_period_us", {}).get("value")
            if target.get("system_reservation_period_us", {}).get("value") is not None
            else ""
        ),
        "reservation_entries": ";".join(str(v) for v in entries),
        "reservation_expansion": reservation_expansion,
        "trusted_system_modules": ";".join(
            target.get("trusted_system_modules", {}).get("entries", [])
        ),
        "trusted_modules_source": str(
            target.get("trusted_system_modules", {}).get("source") or ""
        ),
        "configured_services_count": str(len(target.get("configured_services", []))),
        "status": target.get("status", ""),
        "violation_count": str(target.get("violation_count", 0)),
        "advisory_count": str(target.get("advisory_count", 0)),
        "unsupported_count": str(target.get("unsupported_count", 0)),
        "violation_codes": finding_codes[SEVERITY_VIOLATION],
        "advisory_codes": finding_codes[SEVERITY_ADVISORY],
        "unsupported_codes": finding_codes[SEVERITY_UNSUPPORTED],
        "missing_evidence": ";".join(target.get("missing_evidence", [])),
    }


TARGET_CSV_COLUMNS = [
    "path", "target", "kind", "arch", "board",
    "device_profile_yaml", "device_profile_effective",
    "execution_profile_declared", "execution_profile_resolved",
    "memory_model", "memory_model_source", "personality_profile", "runtime_model",
    "requested_cpu_count", "cpu_count_source", "required_online_cpus",
    "max_supported_cpus", "strict_budget_enforcement", "strict_policy_source",
    "system_reservation_period_us", "reservation_entries", "reservation_expansion",
    "trusted_system_modules", "trusted_modules_source", "configured_services_count",
    "status", "violation_count", "advisory_count", "unsupported_count",
    "violation_codes", "advisory_codes", "unsupported_codes", "missing_evidence",
]

CPU_CSV_COLUMNS = [
    "path", "target", "cpu_id", "partition", "role", "allowed_sched_classes",
    "takes_real_time_programs", "configured_system_reservation_us",
    "configured_lock_reservation_us", "reservation_source", "system_reservation_period_us",
    "unreserved_capacity_us", "reservation_percent", "warnings", "missing_evidence",
]


def render_target_csv(report: Dict[str, Any]) -> str:
    buf = io.StringIO()
    writer = csv.DictWriter(buf, fieldnames=TARGET_CSV_COLUMNS, lineterminator="\n")
    writer.writeheader()
    for target in report.get("targets", []):
        writer.writerow(_target_summary_row(target))
    return buf.getvalue()


def render_cpu_csv(report: Dict[str, Any]) -> str:
    buf = io.StringIO()
    writer = csv.DictWriter(buf, fieldnames=CPU_CSV_COLUMNS, lineterminator="\n")
    writer.writeheader()
    for target in report.get("targets", []):
        for row in target.get("partition", {}).get("cpus", []):
            percent = row.get("reservation_percent")
            writer.writerow({
                "path": target.get("path", ""),
                "target": target.get("name", ""),
                "cpu_id": row["cpu_id"],
                "partition": row.get("partition", ""),
                "role": row.get("role", ""),
                "allowed_sched_classes": ";".join(row.get("allowed_sched_classes", [])),
                "takes_real_time_programs": str(row.get("takes_real_time_programs", False)).lower(),
                "configured_system_reservation_us": "" if row.get("configured_system_reservation_us") is None else str(row["configured_system_reservation_us"]),
                "configured_lock_reservation_us": "" if row.get("configured_lock_reservation_us") is None else str(row["configured_lock_reservation_us"]),
                "reservation_source": row.get("reservation_source", ""),
                "system_reservation_period_us": "" if row.get("system_reservation_period_us") is None else str(row["system_reservation_period_us"]),
                "unreserved_capacity_us": "" if row.get("unreserved_capacity_us") is None else str(row["unreserved_capacity_us"]),
                "reservation_percent": "" if percent is None else str(percent),
                "warnings": ";".join(row.get("warnings", [])),
                "missing_evidence": ";".join(row.get("missing_evidence", [])),
            })
    return buf.getvalue()


def _md_escape(value: Any) -> str:
    return str(value).replace("|", "\\|").replace("\n", " ")


def _md_table(headers: Sequence[str], rows: Iterable[Sequence[Any]]) -> List[str]:
    lines = [
        "| " + " | ".join(headers) + " |",
        "| " + " | ".join("---" for _ in headers) + " |",
    ]
    for row in rows:
        lines.append("| " + " | ".join(_md_escape(c) if c is not None else "" for c in row) + " |")
    return lines


def _format_group_table(title: str, counts: Dict[str, int], order: Sequence[str] = ()) -> List[str]:
    lines = [f"### {title}", ""]
    keys = [k for k in order if k in counts] + sorted(k for k in counts if k not in order)
    lines.extend(_md_table(["Group", "Targets"], ((k, counts[k]) for k in keys)))
    lines.append("")
    return lines


def render_markdown(report: Dict[str, Any]) -> str:
    summary = report["summary"]
    lines: List[str] = []
    lines.append("# RT CPU reservation and product configuration check")
    lines.append("")
    lines.append(f"- Tool: `{TOOL_NAME}` ({TOOL_ID})")
    lines.append(f"- Schema: `{report['schema']}` version {report['schema_version']}")
    lines.append(f"- Scope: `{report['scope']['selection']}` ({summary['total_targets']} targets)")
    lines.append("")
    lines.append(f"> {DISCLAIMER}")
    lines.append("")

    lines.append("## Summary")
    lines.append("")
    lines.extend(_md_table(
        ["Metric", "Count"],
        [
            ("Total targets", summary["total_targets"]),
            ("VALID", summary["status_counts"].get(STATUS_VALID, 0)),
            ("INVALID", summary["status_counts"].get(STATUS_INVALID, 0)),
            ("UNRESOLVED", summary["status_counts"].get(STATUS_UNRESOLVED, 0)),
            ("Confirmed violations", summary["severity_counts"].get(SEVERITY_VIOLATION, 0)),
            ("Advisory warnings", summary["severity_counts"].get(SEVERITY_ADVISORY, 0)),
            ("Unsupported evidence", summary["severity_counts"].get(SEVERITY_UNSUPPORTED, 0)),
            ("Strict budget enabled targets", summary["strict_budget_enabled_count"]),
            ("System reservation enabled targets", summary["system_reservation_enabled_count"]),
            ("RT/MIX strict-policy migration candidates", summary["migration_candidates_count"]),
        ],
    ))
    lines.append("")

    groups = summary["groups"]
    lines.append("## In repository groupings")
    lines.append("")
    lines.extend(_format_group_table("By architecture", groups["architecture"], ARCHITECTURES))
    lines.extend(_format_group_table("By effective execution profile", groups["execution_profile"], EXECUTION_PROFILES))
    lines.extend(_format_group_table("By memory model", groups["memory_model"], ("MPU", "MMU_LITE", "MMU_FULL")))
    lines.extend(_format_group_table("By CPU scale", groups["cpu_scale"], ("SINGLE_CORE", "SMP", "UNKNOWN")))
    lines.extend(_format_group_table("By personality", groups["personality"], KNOWN_PERSONALITIES))
    lines.append("### By native/Linux personality grouping")
    lines.append("")
    lines.extend(_md_table(
        ["Group", "Targets"],
        [(k, groups["native_linux"][k]) for k in ("native", "linux", "other")],
    ))
    lines.append("")

    lines.append("## Confirmed invalid configuration")
    lines.append("")
    invalid = [t for t in report["targets"] if t["status"] == STATUS_INVALID]
    if not invalid:
        lines.append("No confirmed invalid configuration was found.")
        lines.append("")
    else:
        for target in invalid:
            lines.append(f"### `{target['name']}` ({target['path']})")
            lines.append("")
            for finding in target["findings"]:
                if finding["severity"] == SEVERITY_VIOLATION:
                    lines.append(f"- `{finding['code']}`: {finding['message']}")
            lines.append("")

    lines.append("## Advisory warnings and rollout candidates")
    lines.append("")
    advisory_codes = sorted({
        f["code"]
        for t in report["targets"]
        for f in t["findings"]
        if f["severity"] == SEVERITY_ADVISORY
    })
    if advisory_codes:
        counts = {
            code: sum(
                1 for t in report["targets"] for f in t["findings"]
                if f["severity"] == SEVERITY_ADVISORY and f["code"] == code
            )
            for code in advisory_codes
        }
        lines.extend(_md_table(["Advisory code", "Occurrences"], ((c, counts[c]) for c in advisory_codes)))
        lines.append("")
    else:
        lines.append("No advisory warnings were found.")
        lines.append("")
    candidates = report["product_migration_candidates"]
    lines.append(f"RT/MIX targets without strict budget enforcement ({len(candidates)}):")
    lines.append("")
    if candidates:
        for name in candidates:
            lines.append(f"- `{name}`")
    else:
        lines.append("- None")
    lines.append("")

    lines.append("## Unresolved metadata and unsupported evidence")
    lines.append("")
    unresolved = [t for t in report["targets"] if t["status"] == STATUS_UNRESOLVED or t["missing_evidence"]]
    if not unresolved:
        lines.append("No unresolved metadata was found.")
        lines.append("")
    else:
        rows = []
        for target in unresolved:
            reason_codes = sorted(
                f["code"] for f in target["findings"]
                if f["severity"] == SEVERITY_UNSUPPORTED
            )
            rows.append((
                target["name"],
                target["status"],
                "; ".join(target["missing_evidence"]),
                "; ".join(reason_codes),
            ))
        lines.extend(_md_table(["Target", "Status", "Missing evidence", "Unsupported findings"], rows))
        lines.append("")

    lines.append("## Target summary")
    lines.append("")
    summary_rows = []
    for target in report["targets"]:
        summary_rows.append((
            target["name"],
            str((target.get("architecture") or {}).get("value") or ""),
            str((target.get("execution_profile", {}).get("resolved") or {}).get("value") or ""),
            str((target.get("memory_model") or {}).get("value") or ""),
            (
                "UNKNOWN" if target.get("cpu", {}).get("effective", {}).get("value") is None
                else str(target["cpu"]["effective"]["value"])
            ),
            str(target.get("strict_budget_enforcement", {}).get("value")),
            ";".join(str(v) for v in target.get("system_reservations_us", {}).get("entries", [])),
            target["status"],
            target["violation_count"],
            target["advisory_count"],
            target["unsupported_count"],
        ))
    lines.extend(_md_table(
        ["Target", "Arch", "Exec", "Memory", "CPUs", "Strict", "Reservation list (us)", "Status", "Viol", "Adv", "Unsup"],
        summary_rows,
    ))
    lines.append("")

    lines.append("## Per-CPU capacity report")
    lines.append("")
    lines.append(
        "This table expands the last reservation-list entry over all subsequent CPUs. "
        "Unreserved capacity is a configured remainder, not guaranteed real-time "
        "application execution time."
    )
    lines.append("")
    cpu_rows = []
    for target in report["targets"]:
        for row in target.get("partition", {}).get("cpus", []):
            cpu_rows.append((
                target["name"],
                row["cpu_id"],
                row.get("partition", ""),
                row.get("role", ""),
                ";".join(row.get("allowed_sched_classes", [])),
                "" if row.get("configured_system_reservation_us") is None else row["configured_system_reservation_us"],
                "" if row.get("configured_lock_reservation_us") is None else row["configured_lock_reservation_us"],
                "" if row.get("unreserved_capacity_us") is None else row["unreserved_capacity_us"],
                "" if row.get("reservation_percent") is None else row["reservation_percent"],
                row.get("reservation_source", ""),
                ";".join(row.get("warnings", [])),
                ";".join(row.get("missing_evidence", [])),
            ))
    lines.extend(_md_table(
        ["Target", "CPU", "Partition", "Role", "Allowed classes", "System us", "Lock us",
         "Unreserved us", "Reserved %", "Reservation source", "Warnings", "Missing evidence"],
        cpu_rows,
    ))
    lines.append("")
    lines.append("### Home-CPU budget requirement")
    lines.append("")
    lines.append(HOME_CPU_BUDGET_NOTE)
    lines.append("")

    return "\n".join(lines).rstrip() + "\n"


REPORT_JSON_NAME = "rt_config_report.json"
REPORT_MARKDOWN_NAME = "rt_config_report.md"
REPORT_TARGET_CSV_NAME = "rt_config_summary.csv"
REPORT_CPU_CSV_NAME = "rt_config_cpus.csv"


def write_reports(report: Dict[str, Any], output_dir: Path) -> List[Path]:
    output_dir.mkdir(parents=True, exist_ok=True)
    paths = [
        output_dir / REPORT_JSON_NAME,
        output_dir / REPORT_MARKDOWN_NAME,
        output_dir / REPORT_TARGET_CSV_NAME,
        output_dir / REPORT_CPU_CSV_NAME,
    ]
    paths[0].write_text(render_json(report), encoding="utf-8")
    paths[1].write_text(render_markdown(report), encoding="utf-8")
    paths[2].write_text(render_target_csv(report), encoding="utf-8")
    paths[3].write_text(render_cpu_csv(report), encoding="utf-8")
    return paths


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Offline RT CPU reservation and product configuration validator. "
            "Reads target YAML files only; does not run CMake or an emulator."
        ),
    )
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--all", action="store_true", help="check all discovered target YAML files")
    selection.add_argument(
        "--target-yaml",
        action="append",
        metavar="PATH",
        help="check one target YAML file (may be repeated)",
    )
    parser.add_argument(
        "--repo-root",
        default=str(REPO_ROOT),
        help="repository root (default: repository containing this tool)",
    )
    parser.add_argument(
        "--output-dir",
        metavar="DIR",
        help="write deterministic JSON, CSV and Markdown reports to DIR",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="print JSON to stdout instead of Markdown when --output-dir is not given",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="exit 1 if any confirmed violation is found; advisories and unsupported evidence do not fail",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)
    repo_root = Path(args.repo_root)
    if not repo_root.is_dir():
        sys.stderr.write(f"error: repository root does not exist: {repo_root}\n")
        return 2

    if args.all:
        report = audit_repository(repo_root)
    else:
        for item in args.target_yaml or []:
            path = Path(item)
            if not path.is_absolute():
                path = repo_root / path
            if not path.is_file():
                sys.stderr.write(f"error: target YAML not found: {item}\n")
                return 2
        report = check_targets(repo_root, args.target_yaml or [])

    if args.output_dir:
        paths = write_reports(report, Path(args.output_dir))
        for path in paths:
            print(path.as_posix())
    elif args.json:
        sys.stdout.write(render_json(report))
    else:
        sys.stdout.write(render_markdown(report))

    if args.strict and report["summary"]["severity_counts"].get(SEVERITY_VIOLATION, 0) > 0:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
