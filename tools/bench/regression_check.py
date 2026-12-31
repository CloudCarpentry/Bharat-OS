#!/usr/bin/env python3
"""Offline performance regression and benchmark evidence validation.

This tool reads retained benchmark JSON reports. It does not build, boot or run
anything. It validates evidence provenance and comparability, applies a JSON
acceptance policy and writes deterministic JSON, Markdown and CSV reports.

Supported input formats:
  * arch_comparison.json written by tools/bench/run_arch_comparison.py
    (schema_version 1 or 2; schema_version 2 is the current format)
  * response_bench.json written by tools/bench/run_response_bench.py
    (resource/date evidence is limited; missing provenance is reported)

The tool reuses run_bench_diff.judge for noise-aware comparisons when per-boot
samples are present. It does not create a second benchmark runner.
"""

from __future__ import annotations

import argparse
import csv
import fnmatch
import hashlib
import io
import json
import math
import re
import sys
from pathlib import Path
from typing import Any, Optional

REPO = Path(__file__).resolve().parents[2]
if str(REPO) not in sys.path:
    sys.path.insert(0, str(REPO))

from tools.bench.run_arch_comparison import (  # noqa: E402
    PHASE_FOR_SECTION,
    REQUIRED_STAGES,
    STATUS_CODES,
    _normalize_status,
)
from tools.bench.run_bench_diff import judge  # noqa: E402

ENGINE_NAME = "bh-perf-p1-015a-regression-check"
ENGINE_VERSION = "1"
REPORT_SCHEMA_VERSION = 1
POLICY_SCHEMA_VERSION = 1

PASS = "PASS"
IMPROVED = "IMPROVED"
REGRESSION = "REGRESSION"
INCOMPARABLE = "INCOMPARABLE"
INVALID_EVIDENCE = "INVALID_EVIDENCE"
MISSING_EVIDENCE = "MISSING_EVIDENCE"
NOT_MEASURED = "NOT_MEASURED"
CATEGORIES = (
    PASS, IMPROVED, REGRESSION, INCOMPARABLE,
    INVALID_EVIDENCE, MISSING_EVIDENCE, NOT_MEASURED,
)
BLOCKING_CATEGORIES = {
    REGRESSION, INCOMPARABLE, INVALID_EVIDENCE, MISSING_EVIDENCE,
}
VERDICT_PRIORITY = (
    INVALID_EVIDENCE, REGRESSION, INCOMPARABLE, MISSING_EVIDENCE,
    NOT_MEASURED, PASS,
)
NOT_ASSESSED = "NOT_ASSESSED"

SUPPORTED_ARCH_SCHEMAS = (1, 2)
DEFAULT_DEADLINE_PATTERNS = ("missed", "missed.*", "deadline_misses")
DEFAULT_LIMITATIONS = (
    "This is an offline comparison of retained benchmark JSON files. It does not "
    "build, boot, flash or physically qualify any target.",
    "Aggregate comparisons use median values only and do not claim statistical "
    "confidence. Boot-sample comparisons reuse run_bench_diff.judge and still do "
    "not prove a worst case or a real-time guarantee.",
    "Thresholds are engineering acceptance policy, not proof of performance on "
    "hardware. QEMU and host load can change measurements.",
    "Different Git commits are expected and are not, by themselves, a "
    "comparability failure. Different architectures, memory models, CPU counts, "
    "CPU models, QEMU versions, guest RAM, profiles, workloads or compilers are "
    "reported as incomparable when provenance is available.",
)


class PolicyError(ValueError):
    """Raised when the policy file is missing fields or has invalid values."""


class DuplicateKeyError(ValueError):
    """Raised when a JSON object contains a duplicate key."""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> Optional[str]:
    try:
        return sha256_bytes(path.read_bytes())
    except OSError:
        return None


def _pairs_without_duplicates(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise DuplicateKeyError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def _round(value: Optional[float], digits: int = 6) -> Optional[float]:
    if value is None or not isinstance(value, (int, float)) or isinstance(value, bool):
        return None
    if not math.isfinite(float(value)):
        return None
    return round(float(value), digits)


def _canonical(value: Any) -> str:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def _normal_text(value: Any) -> Optional[str]:
    if isinstance(value, str):
        text = value.strip()
        if text:
            return text
    return None


def _valid_provenance_text(value: Any, *, allow_placeholder: bool = False) -> bool:
    text = _normal_text(value)
    if not text:
        return False
    if not allow_placeholder and (
        "(not found on path)" in text.lower()
        or "(version unknown)" in text.lower()
    ):
        return False
    return True


def _norm_unit(value: str) -> str:
    low = value.strip().lower()
    aliases = {
        "µs": "us", "μs": "us", "us": "us",
        "microsecond": "us", "microseconds": "us",
        "ns": "ns", "nanosecond": "ns", "nanoseconds": "ns",
        "ms": "ms", "millisecond": "ms", "milliseconds": "ms",
        "s": "s", "sec": "s", "second": "s", "seconds": "s",
        "kib": "KiB", "mib": "MiB", "gib": "GiB",
        "byte": "bytes", "bytes": "bytes", "b": "bytes",
        "ops/s": "ops/s", "op/s": "ops/s",
        "count": "count", "counts": "count",
    }
    return aliases.get(low, value.strip())


def _declared_unit(entry: dict, metric: str, kind_key: str, default: str) -> str:
    units = entry.get("units")
    if isinstance(units, dict):
        for key in (metric, kind_key, "default"):
            if key in units and isinstance(units[key], str) and units[key].strip():
                return _norm_unit(units[key])
    return _norm_unit(default)


def _number(value: Any) -> tuple[Optional[float], Optional[str]]:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None, f"measurement is not a number: {type(value).__name__}"
    number = float(value)
    if not math.isfinite(number):
        return None, f"measurement is non-finite: {value!r}"
    if number < 0:
        return None, f"measurement is negative: {value!r}"
    return number, None


def _positive_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and value > 0


def _normalize_arch(value: Any) -> Optional[str]:
    text = _normal_text(value)
    return text.lower() if text else None


def _normalize_profile(value: Any) -> Optional[str]:
    text = _normal_text(value)
    return text.lower() if text else None


def _normalize_memory_model(value: Any) -> Optional[str]:
    text = _normal_text(value)
    return text.lower().replace("_", "-") if text else None


def _normalize_ram(value: Any) -> Optional[str]:
    text = _normal_text(value)
    if not text:
        return None
    return re.sub(r"\s+", "", text).upper()


def load_policy(path: Path) -> dict:
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise PolicyError(f"cannot read policy {path}: {exc}") from exc
    try:
        raw = json.loads(text, object_pairs_hook=_pairs_without_duplicates)
    except DuplicateKeyError as exc:
        raise PolicyError(f"policy has a duplicate key: {exc}") from exc
    except ValueError as exc:
        raise PolicyError(f"policy is not valid JSON: {exc}") from exc
    policy = validate_policy(raw)
    policy["path"] = str(path)
    policy["sha256"] = sha256_bytes(text.encode("utf-8"))
    return policy


def _validate_settings(
    raw: Any,
    where: str,
    *,
    allow_direction: bool = True,
    allow_zero: bool = True,
) -> dict:
    if raw is None:
        return {}
    if not isinstance(raw, dict):
        raise PolicyError(f"{where} must be a JSON object")
    allowed = {
        "direction", "max_regression_pct", "max_absolute_change",
        "max_value", "min_value", "min_boots", "min_samples", "allow_zero",
    }
    if not allow_zero:
        allowed.discard("allow_zero")
    if not allow_direction:
        allowed.discard("direction")
    unknown = sorted(set(raw) - allowed)
    if unknown:
        raise PolicyError(f"{where} has unknown field(s): {', '.join(unknown)}")
    out: dict[str, Any] = {}
    if "direction" in raw:
        if raw["direction"] not in ("lower_is_better", "higher_is_better"):
            raise PolicyError(
                f"{where}.direction must be 'lower_is_better' or 'higher_is_better'"
            )
        out["direction"] = raw["direction"]
    for key in ("max_regression_pct", "max_absolute_change", "max_value", "min_value"):
        if key in raw:
            value = raw[key]
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise PolicyError(f"{where}.{key} must be a number")
            number = float(value)
            if not math.isfinite(number) or number < 0:
                raise PolicyError(f"{where}.{key} must be a finite number >= 0")
            out[key] = number
    for key in ("min_boots", "min_samples"):
        if key in raw:
            value = raw[key]
            if not _positive_int(value):
                raise PolicyError(f"{where}.{key} must be a positive integer")
            out[key] = value
    if "allow_zero" in raw:
        if not isinstance(raw["allow_zero"], bool):
            raise PolicyError(f"{where}.allow_zero must be true or false")
        out["allow_zero"] = raw["allow_zero"]
    return out


def _validate_policy_blocks(raw: Any, where: str) -> dict:
    if raw is None:
        return {}
    if not isinstance(raw, dict):
        raise PolicyError(f"{where} must be a JSON object")
    unknown = sorted(set(raw) - {"default", "metrics", "budgets"})
    if unknown:
        raise PolicyError(f"{where} has unknown field(s): {', '.join(unknown)}")
    out: dict[str, Any] = {}
    if "default" in raw:
        out["default"] = _validate_settings(raw["default"], f"{where}.default")
    for key in ("metrics", "budgets"):
        if key in raw:
            mapping = raw[key]
            if not isinstance(mapping, dict):
                raise PolicyError(f"{where}.{key} must be a JSON object")
            out[key] = {}
            for name, settings in mapping.items():
                if not isinstance(name, str) or not name.strip():
                    raise PolicyError(f"{where}.{key} has an invalid metric name")
                value = dict(settings) if isinstance(settings, dict) else settings
                if isinstance(value, dict) and "max" in value:
                    value = dict(value)
                    value["max_value"] = value.pop("max")
                out[key][name] = _validate_settings(value, f"{where}.{key}[{name!r}]")
    return out


def _validate_deadline_blocks(raw: Any, where: str) -> list[dict]:
    if raw is None:
        return []
    blocks = raw if isinstance(raw, list) else [raw]
    out: list[dict] = []
    for index, block in enumerate(blocks):
        label = f"{where}[{index}]"
        if not isinstance(block, dict):
            raise PolicyError(f"{label} must be a JSON object")
        allowed = {
            "required", "metric", "metrics", "max_regression_pct",
            "max_absolute_change", "max_value", "min_boots", "min_samples",
        }
        unknown = sorted(set(block) - allowed)
        if unknown:
            raise PolicyError(f"{label} has unknown field(s): {', '.join(unknown)}")
        required = block.get("required", False)
        if not isinstance(required, bool):
            raise PolicyError(f"{label}.required must be true or false")
        if "metric" in block and "metrics" in block:
            raise PolicyError(f"{label} must use either 'metric' or 'metrics', not both")
        if "metric" in block:
            patterns = [block["metric"]]
        elif "metrics" in block:
            patterns = block["metrics"]
        else:
            patterns = list(DEFAULT_DEADLINE_PATTERNS)
        if not isinstance(patterns, list) or not patterns or not all(
            isinstance(item, str) and item.strip() for item in patterns
        ):
            raise PolicyError(f"{label}.metrics must be a non-empty list of strings")
        settings_raw = {
            key: value for key, value in block.items()
            if key in ("max_regression_pct", "max_absolute_change", "max_value",
                       "min_boots", "min_samples")
        }
        settings = _validate_settings(settings_raw, label, allow_direction=False)
        settings["direction"] = "lower_is_better"
        settings.setdefault("allow_zero", True)
        out.append({
            "required": required,
            "patterns": [str(item) for item in patterns],
            "settings": settings,
        })
    return out


def validate_policy(raw: Any) -> dict:
    if not isinstance(raw, dict):
        raise PolicyError("policy must be a JSON object")
    schema = raw.get("schema_version")
    if schema != POLICY_SCHEMA_VERSION or isinstance(schema, bool):
        raise PolicyError(
            f"unsupported policy schema_version {schema!r}; expected {POLICY_SCHEMA_VERSION}"
        )
    allowed_top = {
        "schema_version", "name", "description", "default", "metrics",
        "targets", "required_operations", "budgets", "deadline_misses",
    }
    unknown = sorted(set(raw) - allowed_top)
    if unknown:
        raise PolicyError(f"policy has unknown field(s): {', '.join(unknown)}")
    name = _normal_text(raw.get("name"))
    if not name:
        raise PolicyError("policy.name is required")
    description = raw.get("description", "")
    if not isinstance(description, str):
        raise PolicyError("policy.description must be a string")
    out = {
        "schema_version": POLICY_SCHEMA_VERSION,
        "name": name,
        "description": description,
        "default": _validate_settings(raw.get("default"), "default"),
        "metrics": {},
        "targets": {},
        "required_operations": [],
        "budgets": {},
        "deadline_misses": [],
    }
    metrics = raw.get("metrics")
    if metrics is not None:
        if not isinstance(metrics, dict):
            raise PolicyError("metrics must be a JSON object")
        for metric, settings in metrics.items():
            if not isinstance(metric, str) or not metric.strip():
                raise PolicyError("metrics has an invalid metric name")
            value = dict(settings) if isinstance(settings, dict) else settings
            if isinstance(value, dict) and "max" in value:
                value = dict(value)
                value["max_value"] = value.pop("max")
            out["metrics"][metric] = _validate_settings(
                value, f"metrics[{metric!r}]"
            )
    budgets = raw.get("budgets")
    if budgets is not None:
        if not isinstance(budgets, dict):
            raise PolicyError("budgets must be a JSON object")
        for metric, settings in budgets.items():
            if not isinstance(metric, str) or not metric.strip():
                raise PolicyError("budgets has an invalid metric name")
            value = dict(settings) if isinstance(settings, dict) else settings
            if isinstance(value, dict) and "max" in value:
                value = dict(value)
                value["max_value"] = value.pop("max")
            out["budgets"][metric] = _validate_settings(
                value, f"budgets[{metric!r}]"
            )
    targets = raw.get("targets")
    if targets is not None:
        if not isinstance(targets, dict):
            raise PolicyError("targets must be a JSON object")
        for target, block in targets.items():
            if not isinstance(target, str) or not target.strip():
                raise PolicyError("targets has an invalid target name")
            out["targets"][target] = _validate_policy_blocks(
                block, f"targets[{target!r}]"
            )
    required = raw.get("required_operations")
    if required is not None:
        if not isinstance(required, list):
            raise PolicyError("required_operations must be a list")
        for index, item in enumerate(required):
            label = f"required_operations[{index}]"
            if isinstance(item, str):
                item = {"metric": item}
            if not isinstance(item, dict):
                raise PolicyError(f"{label} must be a string or object")
            unknown = sorted(set(item) - {
                "target", "phase", "metric", "min_boots", "min_samples",
            })
            if unknown:
                raise PolicyError(f"{label} has unknown field(s): {', '.join(unknown)}")
            metric = item.get("metric")
            if not isinstance(metric, str) or not metric.strip():
                raise PolicyError(f"{label}.metric is required")
            target = item.get("target", "*")
            phase = item.get("phase", "*")
            if not isinstance(target, str) or not target.strip():
                raise PolicyError(f"{label}.target must be a non-empty string")
            if not isinstance(phase, str) or not phase.strip():
                raise PolicyError(f"{label}.phase must be a non-empty string")
            rule = {
                "target": target,
                "phase": phase,
                "metric": metric,
                "min_boots": None,
                "min_samples": None,
            }
            for key in ("min_boots", "min_samples"):
                if key in item:
                    if not _positive_int(item[key]):
                        raise PolicyError(f"{label}.{key} must be a positive integer")
                    rule[key] = item[key]
            out["required_operations"].append(rule)
    out["deadline_misses"] = _validate_deadline_blocks(
        raw.get("deadline_misses"), "deadline_misses"
    )
    return out


def _parse_report_file(path: Path, label: str) -> dict:
    parsed: dict[str, Any] = {
        "label": label,
        "path": str(path),
        "sha256": None,
        "format": None,
        "valid": False,
        "errors": [],
        "error_kind": None,
        "commit": None,
        "qemu": None,
        "host": None,
        "provenance_missing": [],
        "scopes": {},
    }
    try:
        data = path.read_bytes()
    except OSError as exc:
        parsed["error_kind"] = "io_error"
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "input_unreadable",
            "message": f"cannot read {label} report {path}: {exc}",
        })
        return parsed
    parsed["sha256"] = sha256_bytes(data)
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "invalid_encoding",
            "message": f"{label} report is not UTF-8: {exc}",
        })
        return parsed
    try:
        raw = json.loads(text, object_pairs_hook=_pairs_without_duplicates)
    except DuplicateKeyError as exc:
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "duplicate_operation_id",
            "message": f"{label} report has a duplicate key: {exc}",
        })
        return parsed
    except ValueError as exc:
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "invalid_json",
            "message": f"{label} report is not valid JSON: {exc}",
        })
        return parsed
    if not isinstance(raw, dict):
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "unsupported_schema",
            "message": f"{label} report root must be a JSON object",
        })
        return parsed

    has_arch_sections = any(section in raw for section in PHASE_FOR_SECTION)
    if has_arch_sections:
        schema = raw.get("schema_version")
        if (
            isinstance(schema, bool)
            or not isinstance(schema, int)
            or schema not in SUPPORTED_ARCH_SCHEMAS
        ):
            parsed["errors"].append({
                "category": INVALID_EVIDENCE,
                "code": "unsupported_schema",
                "message": (
                    f"{label} report has unsupported schema_version {schema!r}; "
                    f"supported: {', '.join(map(str, SUPPORTED_ARCH_SCHEMAS))}"
                ),
            })
            return parsed
        parsed["format"] = "arch_comparison"
        _parse_arch_report(parsed, raw)
    elif (
        isinstance(raw.get("results"), list)
        and isinstance(raw.get("scope"), str)
        and "commit" in raw
    ):
        schema = raw.get("schema_version")
        if schema is not None and (
            isinstance(schema, bool) or not isinstance(schema, int) or schema != 1
        ):
            parsed["errors"].append({
                "category": INVALID_EVIDENCE,
                "code": "unsupported_schema",
                "message": f"{label} response report has unsupported schema_version {schema!r}",
            })
            return parsed
        parsed["format"] = "response_bench"
        _parse_response_report(parsed, raw)
    else:
        parsed["errors"].append({
            "category": INVALID_EVIDENCE,
            "code": "unsupported_schema",
            "message": f"{label} report is not a supported benchmark report format",
        })
        return parsed

    missing = parsed["provenance_missing"]
    parsed["valid"] = not parsed["errors"] and not missing
    return parsed


def _top_level_provenance(parsed: dict, raw: dict, *, response: bool = False) -> None:
    commit = _normal_text(raw.get("commit"))
    qemu = _normal_text(raw.get("qemu"))
    host = _normal_text(raw.get("host"))
    missing = set(parsed["provenance_missing"])
    if not commit:
        missing.add("commit")
    if not host:
        missing.add("host")
    if response:
        if not _valid_provenance_text(raw.get("cpu_model")):
            missing.add("cpu_model")
        for field in ("qemu_version", "memory_model", "guest_ram"):
            missing.add(field)
    elif not _valid_provenance_text(qemu):
        missing.add("qemu_version")
    parsed["commit"] = commit
    parsed["qemu"] = qemu
    parsed["host"] = host
    parsed["provenance_missing"] = sorted(missing)


def _new_scope(target: str, phase: str) -> dict:
    return {
        "target": target,
        "phase": phase,
        "status": None,
        "raw_status": None,
        "arch": None,
        "memory_model": None,
        "execution_profile": None,
        "cpus": None,
        "observed_cpus": None,
        "guest_ram": None,
        "cpu_model": None,
        "qemu_version": None,
        "qemu_machine": None,
        "host": None,
        "compiler": None,
        "workload": None,
        "runtime_workload": {},
        "rtos_kind": None,
        "boots": None,
        "kernel_image_bytes": None,
        "os_release": None,
        "metrics": {},
        "extract_issues": [],
        "provenance_missing": [],
        "invalid_metadata": [],
        "stage_issue": None,
    }


def _parse_arch_report(parsed: dict, raw: dict) -> None:
    _top_level_provenance(parsed, raw)
    for section, phase in PHASE_FOR_SECTION.items():
        if section not in raw:
            continue
        entries = raw.get(section)
        if entries is None:
            continue
        if not isinstance(entries, dict):
            parsed["errors"].append({
                "category": INVALID_EVIDENCE,
                "code": "invalid_section",
                "message": f"{parsed['label']} report section {section!r} must be an object",
            })
            continue
        for target in sorted(entries):
            entry = entries[target]
            if not isinstance(entry, dict):
                scope = _new_scope(str(target), phase)
                scope["invalid_metadata"].append(
                    f"entry for {target!r} in {section!r} must be an object"
                )
                parsed["scopes"][(str(target), phase)] = scope
                continue
            scope = _extract_arch_scope(parsed, raw, str(target), phase, section, entry)
            parsed["scopes"][(str(target), phase)] = scope


def _extract_arch_scope(
    parsed: dict,
    raw: dict,
    target: str,
    phase: str,
    section: str,
    entry: dict,
) -> dict:
    label = parsed["label"]
    scope = _new_scope(target, phase)
    scope["host"] = parsed["host"]
    missing: set[str] = set()
    invalid: list[str] = []
    source_root = f"{label}:{section}[{target!r}]"

    raw_status = entry.get("status")
    scope["raw_status"] = raw_status
    if not isinstance(raw_status, str) or not raw_status.strip():
        invalid.append("missing entry status")
    else:
        status = _normalize_status(entry)
        if status not in STATUS_CODES and status != "UNSUPPORTED":
            invalid.append(f"unknown benchmark status {status!r}")
        scope["status"] = status

    boots = entry.get("boots")
    if boots is not None:
        if not _positive_int(boots):
            invalid.append(f"entry boots must be a positive integer, got {boots!r}")
        else:
            scope["boots"] = boots
            required_boots = entry.get("boots_required")
            if required_boots is not None and (
                not _positive_int(required_boots) or required_boots != boots
            ):
                invalid.append(
                    f"entry boots {boots} does not equal boots_required {required_boots!r}"
                )

    units = entry.get("units")
    if units is not None:
        if not isinstance(units, dict):
            invalid.append("entry units must be an object")
        else:
            for key, value in units.items():
                if not isinstance(key, str) or not isinstance(value, str) or not value.strip():
                    invalid.append(f"entry units[{key!r}] must be a non-empty string")
                    break

    if scope["status"] == PASS:
        stages = entry.get("stages")
        if not isinstance(stages, dict):
            scope["stage_issue"] = "PASS entry is missing stage evidence"
        else:
            for required_stage in REQUIRED_STAGES[phase]:
                stage = stages.get(required_stage)
                if not isinstance(stage, dict) or stage.get("status") != PASS:
                    reported = stage.get("status") if isinstance(stage, dict) else None
                    scope["stage_issue"] = (
                        f"required {required_stage} stage is {reported!r}, expected PASS"
                    )
                    break

    metadata = entry.get("metadata")
    md = metadata if isinstance(metadata, dict) else None
    if md is None:
        missing.add("metadata")
        md = {}

    phase_meta = md.get("phase")
    if phase_meta is not None and str(phase_meta) != phase:
        invalid.append(f"metadata.phase {phase_meta!r} does not match section phase {phase!r}")

    entry_arch = _normalize_arch(entry.get("arch"))
    meta_arch = _normalize_arch(md.get("architecture"))
    if entry_arch and meta_arch and entry_arch != meta_arch:
        invalid.append(f"entry arch {entry_arch!r} contradicts metadata {meta_arch!r}")
    arch = meta_arch or entry_arch
    if not arch:
        missing.add("architecture")
    scope["arch"] = arch

    entry_model = _normalize_memory_model(entry.get("memory_model"))
    meta_model_raw = md.get("memory_model")
    if isinstance(meta_model_raw, dict):
        meta_model = _normalize_memory_model(meta_model_raw.get("bharat"))
    else:
        meta_model = _normalize_memory_model(meta_model_raw)
    if entry_model and meta_model and entry_model != meta_model:
        invalid.append(
            f"entry memory_model {entry_model!r} contradicts metadata {meta_model!r}"
        )
    model = meta_model or entry_model
    if not model:
        missing.add("memory_model")
    scope["memory_model"] = model

    profile_raw = md.get("execution_profile")
    profile = _normalize_profile(profile_raw)
    if not profile:
        missing.add("execution_profile")
    elif profile not in ("gp", "rt", "mix"):
        invalid.append(f"execution_profile {profile_raw!r} is not GP, RT or MIX")
    scope["execution_profile"] = profile

    entry_cpus = entry.get("cpus")
    meta_cpus = md.get("cpus_requested")
    if entry_cpus is not None and not _positive_int(entry_cpus):
        invalid.append(f"entry cpus must be a positive integer, got {entry_cpus!r}")
    if meta_cpus is not None and not _positive_int(meta_cpus):
        invalid.append(f"metadata cpus_requested must be a positive integer, got {meta_cpus!r}")
    if _positive_int(entry_cpus) and _positive_int(meta_cpus) and entry_cpus != meta_cpus:
        invalid.append(f"entry cpus {entry_cpus} contradicts metadata cpus_requested {meta_cpus}")
    cpus = meta_cpus if _positive_int(meta_cpus) else (entry_cpus if _positive_int(entry_cpus) else None)
    if cpus is None:
        missing.add("cpus")
    scope["cpus"] = cpus

    observed_cpus = md.get("cpus_observed")
    runtime = entry.get("runtime")
    if observed_cpus is None and isinstance(runtime, dict):
        observed_cpus = runtime.get("cpus_online")
    if observed_cpus is not None:
        if not _positive_int(observed_cpus):
            invalid.append(f"observed CPU count must be a positive integer, got {observed_cpus!r}")
        else:
            scope["observed_cpus"] = observed_cpus
            if cpus is not None and observed_cpus != cpus:
                invalid.append(
                    f"observed CPU count {observed_cpus} contradicts requested CPU count {cpus}"
                )
    if isinstance(runtime, dict) and runtime.get("cpus_online") is not None:
        if not _positive_int(runtime.get("cpus_online")):
            invalid.append(f"runtime cpus_online must be a positive integer")
        elif cpus is not None and runtime.get("cpus_online") != cpus:
            invalid.append(
                f"runtime cpus_online {runtime.get('cpus_online')} contradicts requested CPU count {cpus}"
            )
    elif phase in ("bharat-linux", "actual-linux") and scope["status"] == PASS:
        missing.add("runtime")

    guest_ram = _normal_text(md.get("guest_ram"))
    if not guest_ram:
        missing.add("guest_ram")
    scope["guest_ram"] = guest_ram

    cpu_model = _normal_text(md.get("cpu_model"))
    if not cpu_model:
        missing.add("cpu_model")
    scope["cpu_model"] = cpu_model

    qemu_machine = _normal_text(md.get("qemu_machine"))
    if not qemu_machine:
        missing.add("qemu_machine")
    scope["qemu_machine"] = qemu_machine

    qemu_version = md.get("qemu_version")
    if not _valid_provenance_text(qemu_version):
        missing.add("qemu_version")
    else:
        scope["qemu_version"] = _normal_text(qemu_version)

    compiler = md.get("compiler")
    if "compiler" not in md:
        missing.add("compiler")
    elif phase in ("native", "bharat-linux", "actual-linux"):
        if not isinstance(compiler, dict) or not _normal_text(compiler.get("name")):
            missing.add("compiler")
        elif phase in ("bharat-linux", "actual-linux") and not _normal_text(
            compiler.get("version")
        ):
            missing.add("compiler")
    elif phase == "rtos" and compiler is not None:
        if not isinstance(compiler, dict) or not _normal_text(compiler.get("name")):
            invalid.append("metadata.compiler must be null or an object with a name")
    scope["compiler"] = compiler if isinstance(compiler, dict) else None

    workload = md.get("workload")
    if not isinstance(workload, dict) or not workload:
        missing.add("workload")
    else:
        scope["workload"] = workload
    if isinstance(runtime, dict):
        rw = {
            key: runtime[key]
            for key in ("batches", "singles", "slow_batch_ops")
            if runtime.get(key) is not None
        }
        scope["runtime_workload"] = rw

    scope["os_release"] = _normal_text(md.get("os_release"))
    if phase == "rtos":
        rtos_kind = entry.get("rtos_kind")
        if not _normal_text(rtos_kind) and isinstance(runtime, dict):
            rtos_kind = runtime.get("rtos_kind")
        if not _normal_text(rtos_kind) and scope["status"] == PASS:
            missing.add("rtos_kind")
        scope["rtos_kind"] = _normal_text(rtos_kind)

    kernel_size = entry.get("kernel_image_bytes", entry.get("kernel_size_bytes"))
    if kernel_size is not None:
        size, error = _number(kernel_size)
        if error:
            invalid.append(f"kernel_image_bytes is invalid: {error}")
        else:
            scope["kernel_image_bytes"] = size

    if scope["status"] == PASS:
        _extract_arch_metrics(scope, entry, source_root, label)
        # Re-check kernel image metric extraction for custom fields.
        if scope["kernel_image_bytes"] is not None:
            scope["metrics"]["kernel_image_bytes"] = {
                "value": scope["kernel_image_bytes"],
                "unit": _declared_unit(entry, "kernel_image_bytes", "sizes", "bytes"),
                "source": f"{source_root}.kernel_image_bytes",
                "kind": "size",
                "per_boot": None,
                "samples": None,
                "boots": None,
                "invalid_reason": None,
            }

    scope["provenance_missing"] = sorted(missing)
    scope["invalid_metadata"] = invalid
    return scope


def _add_measurement(
    metrics: dict,
    name: str,
    value: Any,
    unit: str,
    source: str,
    kind: str,
    *,
    per_boot: Optional[list] = None,
    samples: Any = None,
    boots: Any = None,
    invalid_reason: Optional[str] = None,
) -> None:
    number, error = _number(value)
    reason = invalid_reason or error
    sample_count = samples if _positive_int(samples) else None
    boot_count = boots if _positive_int(boots) else None
    per_boot_values: Optional[list[Optional[float]]] = None
    if per_boot is not None:
        if not isinstance(per_boot, list) or not per_boot:
            reason = reason or "per-boot samples must be a non-empty list"
        else:
            values: list[Optional[float]] = []
            for item in per_boot:
                item_value, item_error = _number(item)
                if item_error:
                    reason = reason or f"invalid per-boot sample: {item_error}"
                    values.append(None)
                else:
                    values.append(item_value)
            per_boot_values = values
            if boot_count is None:
                boot_count = len(per_boot)
    metrics[name] = {
        "value": number,
        "unit": unit,
        "source": source,
        "kind": kind,
        "per_boot": per_boot_values,
        "samples": sample_count,
        "boots": boot_count,
        "invalid_reason": reason,
    }


def _check_tails(
    scope: dict,
    entry: dict,
    source_root: str,
    *,
    suffix: str,
    default_unit: str,
) -> None:
    tails = entry.get("tails")
    if tails is None:
        return
    metrics = scope["metrics"]
    issues = scope["extract_issues"]
    if not isinstance(tails, dict):
        issues.append({
            "metric": "tails", "category": INVALID_EVIDENCE,
            "code": "invalid_tails", "message": "tails must be an object",
        })
        return
    for op in sorted(tails):
        tail = tails[op]
        source = f"{source_root}.tails[{op!r}]"
        unit = _declared_unit(entry, f"tail.{op}", "tails", default_unit)
        invalid_reason = None
        samples = None
        percentiles: dict[str, tuple[Any, Optional[str]]] = {}
        if not isinstance(tail, dict):
            invalid_reason = "tail record must be an object"
        else:
            samples = tail.get("samples")
            if not _positive_int(samples):
                invalid_reason = f"tail samples must be a positive integer, got {samples!r}"
            for name, key in (("p50", f"p50{suffix}"), ("p95", f"p95{suffix}"),
                              ("p99", f"p99{suffix}")):
                if key not in tail:
                    percentiles[name] = (None, f"missing {key}")
                else:
                    percentiles[name] = _number(tail.get(key))
        if not invalid_reason:
            for name, (value, error) in percentiles.items():
                if error:
                    invalid_reason = f"{name}: {error}"
                    break
            if not invalid_reason:
                p50 = percentiles["p50"][0]
                p95 = percentiles["p95"][0]
                p99 = percentiles["p99"][0]
                if not (p50 <= p95 <= p99):
                    invalid_reason = (
                        f"contradictory percentile ordering: p50={p50}, p95={p95}, p99={p99}"
                    )
        if invalid_reason:
            issues.append({
                "metric": f"tail.{op}", "category": INVALID_EVIDENCE,
                "code": "invalid_percentiles", "message": invalid_reason,
            })
        for name, key in (("p50", f"p50{suffix}"), ("p95", f"p95{suffix}"),
                          ("p99", f"p99{suffix}")):
            raw_value = tail.get(key) if isinstance(tail, dict) else None
            _add_measurement(
                metrics,
                f"tail.{name}.{op}",
                raw_value,
                unit,
                f"{source}.{key}",
                "latency",
                samples=samples,
                invalid_reason=invalid_reason,
            )


def _extract_operations(
    scope: dict,
    entry: dict,
    source_root: str,
    *,
    field: str,
    default_unit: str,
    unit_key: str,
    phase: str,
) -> None:
    operations = entry.get(field)
    if operations is None:
        if scope["status"] == PASS:
            scope["extract_issues"].append({
                "metric": field, "category": INVALID_EVIDENCE,
                "code": "missing_operations",
                "message": f"PASS entry has no {field} object",
            })
        return
    if not isinstance(operations, dict):
        scope["extract_issues"].append({
            "metric": field, "category": INVALID_EVIDENCE,
            "code": "invalid_operations",
            "message": f"{field} must be an object",
        })
        return
    tails = entry.get("tails") if isinstance(entry.get("tails"), dict) else {}
    entry_boots = scope["boots"]
    for op in sorted(operations):
        data = operations[op]
        source = f"{source_root}.{field}[{op!r}]"
        unit = _declared_unit(entry, op, unit_key, default_unit)
        per_boot = None
        samples = None
        boots = None
        invalid_reason = None
        if isinstance(data, dict) and "median_ns" in data:
            value = data.get("median_ns")
            source = f"{source}.median_ns"
            per_boot = data.get("median_of_boots_ns")
            min_value, min_error = (
                _number(data.get("min_ns")) if "min_ns" in data else (None, None)
            )
            max_value, max_error = (
                _number(data.get("max_ns")) if "max_ns" in data else (None, None)
            )
            median_value, median_error = _number(value)
            if min_error:
                invalid_reason = f"min_ns: {min_error}"
            elif max_error:
                invalid_reason = f"max_ns: {max_error}"
            elif median_error:
                invalid_reason = f"median_ns: {median_error}"
            elif min_value is not None and max_value is not None and not (
                min_value <= median_value <= max_value
            ):
                invalid_reason = (
                    f"contradictory operation stats: min={min_value}, "
                    f"median={median_value}, max={max_value}"
                )
            if isinstance(per_boot, list):
                boots = len(per_boot)
                if entry_boots is not None and boots < entry_boots:
                    invalid_reason = invalid_reason or (
                        f"operation present in only {boots} of {entry_boots} boots"
                    )
        else:
            value = data
            source = f"{source}.value"
        tail = tails.get(op)
        if isinstance(tail, dict) and _positive_int(tail.get("samples")):
            samples = tail.get("samples")
        _add_measurement(
            scope["metrics"], op, value, unit, source, "latency",
            per_boot=per_boot, samples=samples, boots=boots,
            invalid_reason=invalid_reason,
        )


def _extract_flat_metrics(scope: dict, entry: dict, source_root: str) -> None:
    metrics = entry.get("metrics")
    if metrics is None:
        if scope["status"] == PASS:
            scope["extract_issues"].append({
                "metric": "metrics", "category": INVALID_EVIDENCE,
                "code": "missing_metrics",
                "message": "PASS entry has no metrics object",
            })
        return
    if not isinstance(metrics, dict):
        scope["extract_issues"].append({
            "metric": "metrics", "category": INVALID_EVIDENCE,
            "code": "invalid_metrics",
            "message": "metrics must be an object",
        })
        return
    stats_map = entry.get("metric_stats") if isinstance(entry.get("metric_stats"), dict) else {}
    tails = entry.get("tails") if isinstance(entry.get("tails"), dict) else {}
    entry_boots = scope["boots"]
    for op in sorted(metrics):
        value = metrics[op]
        source = f"{source_root}.metrics[{op!r}]"
        unit = _declared_unit(entry, op, "metrics", "us")
        per_boot = None
        boots = None
        samples = None
        invalid_reason = None
        stats = stats_map.get(op)
        if stats is not None:
            if not isinstance(stats, dict):
                invalid_reason = "metric_stats entry must be an object"
            else:
                boots_raw = stats.get("boots")
                if boots_raw is not None:
                    if not _positive_int(boots_raw):
                        invalid_reason = f"metric_stats boots must be a positive integer, got {boots_raw!r}"
                    else:
                        boots = boots_raw
                        if entry_boots is not None and boots < entry_boots:
                            invalid_reason = (
                                f"operation present in only {boots} of {entry_boots} boots"
                            )
                ordered = []
                for key in ("min", "median", "p95", "p99", "max"):
                    if key in stats:
                        parsed_value, error = _number(stats.get(key))
                        if error:
                            invalid_reason = invalid_reason or f"metric_stats {key}: {error}"
                        else:
                            ordered.append((key, parsed_value))
                for (left_key, left_value), (right_key, right_value) in zip(
                    ordered, ordered[1:]
                ):
                    if left_value > right_value:
                        invalid_reason = invalid_reason or (
                            f"contradictory metric_stats ordering: {left_key}={left_value} "
                            f"> {right_key}={right_value}"
                        )
                        break
                if "per_boot" in stats:
                    per_boot_raw = stats.get("per_boot")
                    if not isinstance(per_boot_raw, list) or not per_boot_raw:
                        invalid_reason = invalid_reason or "metric_stats per_boot must be a non-empty list"
                    else:
                        per_boot = per_boot_raw
                        if boots is not None and len(per_boot) != boots:
                            invalid_reason = invalid_reason or (
                                f"metric_stats per_boot has {len(per_boot)} values but boots={boots}"
                            )
        tail = tails.get(op)
        if isinstance(tail, dict) and _positive_int(tail.get("samples")):
            samples = tail.get("samples")
        kind = "throughput" if "throughput" in op.lower() else "latency"
        _add_measurement(
            scope["metrics"], op, value, unit, source, kind,
            per_boot=per_boot, samples=samples, boots=boots,
            invalid_reason=invalid_reason,
        )


def _extract_arch_metrics(scope: dict, entry: dict, source_root: str, label: str) -> None:
    phase = scope["phase"]
    if phase == "native":
        _extract_operations(
            scope, entry, source_root, field="operations",
            default_unit="ns", unit_key="operations", phase=phase,
        )
        _check_tails(scope, entry, source_root, suffix="_ns", default_unit="ns")
    else:
        _extract_flat_metrics(scope, entry, source_root)
        _check_tails(scope, entry, source_root, suffix="", default_unit="us")

    # Shared optional measurements.
    metrics = scope["metrics"]
    if scope["phase"] != "native":
        if "most_memory_kib" in entry:
            _add_measurement(
                metrics, "most_memory_kib", entry.get("most_memory_kib"),
                _declared_unit(entry, "most_memory_kib", "memory", "KiB"),
                f"{source_root}.most_memory_kib", "memory",
            )
        else:
            # Keep the metric visible as not measured for policies that require it.
            pass
    sizes = entry.get("sizes")
    if sizes is not None:
        if not isinstance(sizes, dict):
            scope["extract_issues"].append({
                "metric": "sizes", "category": INVALID_EVIDENCE,
                "code": "invalid_sizes", "message": "sizes must be an object",
            })
        else:
            for key in sorted(sizes):
                _add_measurement(
                    metrics, f"size.{key}", sizes.get(key),
                    _declared_unit(entry, f"size.{key}", "sizes", "bytes"),
                    f"{source_root}.sizes[{key!r}]", "size",
                )
    _extract_missed_metrics(scope, entry, source_root)


def _extract_missed_metrics(scope: dict, entry: dict, source_root: str) -> None:
    metrics = scope["metrics"]
    for field in ("missed", "deadline_misses"):
        if field not in entry:
            continue
        raw = entry.get(field)
        unit = _declared_unit(entry, field, "counts", "count")
        if isinstance(raw, dict):
            for key in sorted(raw):
                _add_measurement(
                    metrics, f"{field}.{key}", raw.get(key), unit,
                    f"{source_root}.{field}[{key!r}]", "count",
                )
        else:
            _add_measurement(
                metrics, field, raw, unit, f"{source_root}.{field}", "count",
            )


def _parse_response_report(parsed: dict, raw: dict) -> None:
    _top_level_provenance(parsed, raw, response=True)
    base_missing = set(parsed["provenance_missing"])
    for index, result in enumerate(raw.get("results", [])):
        if not isinstance(result, dict):
            parsed["errors"].append({
                "category": INVALID_EVIDENCE,
                "code": "invalid_result",
                "message": f"{parsed['label']} response result {index} must be an object",
            })
            continue
        target = _normal_text(result.get("target"))
        if not target:
            parsed["errors"].append({
                "category": INVALID_EVIDENCE,
                "code": "missing_target",
                "message": f"{parsed['label']} response result {index} has no target",
            })
            continue
        scope = _new_scope(target, "response")
        scope["host"] = parsed["host"]
        scope["status"] = PASS
        scope["raw_status"] = PASS
        missing = set(base_missing)
        missing.update({
            "architecture", "memory_model", "compiler", "qemu_machine",
        })
        profile = _normalize_profile(result.get("profile"))
        if not profile:
            missing.add("execution_profile")
        elif profile not in ("gp", "rt", "mix"):
            scope["invalid_metadata"].append(
                f"response profile {result.get('profile')!r} is not GP, RT or MIX"
            )
        scope["execution_profile"] = profile
        cpus = result.get("cpus")
        if not _positive_int(cpus):
            missing.add("cpus")
        else:
            scope["cpus"] = cpus
        boots = result.get("boots")
        if boots is not None:
            if _positive_int(boots):
                scope["boots"] = boots
            else:
                scope["invalid_metadata"].append(
                    f"response boots must be a positive integer, got {boots!r}"
                )
        cpu_model = _normal_text(raw.get("cpu_model"))
        if _valid_provenance_text(cpu_model):
            scope["cpu_model"] = cpu_model
        else:
            missing.add("cpu_model")
        scope["workload"] = {"scope": raw.get("scope"), "profile": profile}
        source_root = f"{parsed['label']}:results[{target!r}]"
        _extract_operations(
            scope, result, source_root, field="operations",
            default_unit="ns", unit_key="operations", phase="response",
        )
        _check_tails(scope, result, source_root, suffix="_ns", default_unit="ns")
        _extract_missed_metrics(scope, result, source_root)
        scope["provenance_missing"] = sorted(missing)
        parsed["scopes"][(target, "response")] = scope


def _matching_entries(mapping: dict, name: str) -> list[tuple[str, dict]]:
    wildcard: list[tuple[str, dict]] = []
    for pattern in sorted(mapping):
        if pattern == name:
            continue
        if ("*" in pattern or "?" in pattern or "[" in pattern) and fnmatch.fnmatchcase(
            name, pattern
        ):
            wildcard.append((pattern, mapping[pattern]))
    wildcard.sort(key=lambda item: (-len(item[0]), item[0]))
    result = wildcard
    if name in mapping:
        result.append((name, mapping[name]))
    return result


def _matching_targets(policy: dict, target: str) -> list[dict]:
    wildcard: list[tuple[int, str, dict]] = []
    exact = None
    for pattern, block in policy.get("targets", {}).items():
        if pattern == target:
            exact = block
        elif ("*" in pattern or "?" in pattern or "[" in pattern) and fnmatch.fnmatchcase(
            target, pattern
        ):
            wildcard.append((-len(pattern), pattern, block))
    blocks = [item[2] for item in sorted(wildcard, key=lambda item: (item[0], item[1]))]
    if exact is not None:
        blocks.append(exact)
    return blocks


def _apply_settings(cfg: dict, override: dict) -> None:
    for key, value in override.items():
        cfg[key] = value


def _resolve_metric_config(
    policy: dict,
    target: str,
    metric: str,
) -> dict:
    cfg: dict[str, Any] = {
        "direction": "lower_is_better",
        "max_regression_pct": 0.0,
        "max_absolute_change": None,
        "max_value": None,
        "min_value": None,
        "min_boots": None,
        "min_samples": None,
        "allow_zero": None,
    }
    _apply_settings(cfg, policy.get("default", {}))
    targets = _matching_targets(policy, target)
    for block in targets:
        _apply_settings(cfg, block.get("default", {}))
    metric_keys = [metric]
    if metric.startswith("tail."):
        parts = metric.split(".", 2)
        if len(parts) == 3 and parts[2]:
            # Tail metrics inherit the base operation policy unless a more
            # specific tail.* key overrides it.
            metric_keys.insert(0, parts[2])
    for name in metric_keys:
        for _, override in _matching_entries(policy.get("metrics", {}), name):
            _apply_settings(cfg, override)
        for _, override in _matching_entries(policy.get("budgets", {}), name):
            _apply_settings(cfg, override)
    for block in targets:
        for name in metric_keys:
            for _, override in _matching_entries(block.get("metrics", {}), name):
                _apply_settings(cfg, override)
            for _, override in _matching_entries(block.get("budgets", {}), name):
                _apply_settings(cfg, override)
    for block in policy.get("deadline_misses", []):
        if any(
            fnmatch.fnmatchcase(name, pattern)
            for pattern in block["patterns"]
            for name in metric_keys
        ):
            _apply_settings(cfg, block["settings"])
    return cfg


def _rule_matches(rule: dict, target: str, phase: str) -> bool:
    return fnmatch.fnmatchcase(target, rule["target"]) and fnmatch.fnmatchcase(
        phase, rule["phase"]
    )


def _rules_for_metric(policy: dict, target: str, phase: str, metric: str) -> list[dict]:
    return [
        rule for rule in policy.get("required_operations", [])
        if _rule_matches(rule, target, phase) and rule["metric"] == metric
    ]


def _metric_required(policy: dict, target: str, phase: str, metric: str) -> bool:
    if _rules_for_metric(policy, target, phase, metric):
        return True
    return any(
        block["required"]
        and any(fnmatch.fnmatchcase(metric, pattern) for pattern in block["patterns"])
        for block in policy.get("deadline_misses", [])
    )


def _is_count_metric(metric: str, kind: str) -> bool:
    low = metric.lower()
    return kind == "count" or low.startswith("missed") or low == "deadline_misses"


def _scope_issues_for_pair(
    base_parsed: dict,
    cand_parsed: dict,
    base_scope: Optional[dict],
    cand_scope: Optional[dict],
) -> tuple[list[dict], dict]:
    issues: list[dict] = []
    differences: list[dict] = []

    def add(category: str, code: str, message: str) -> None:
        issues.append({"category": category, "code": code, "message": message})
        differences.append({"code": code, "message": message})

    if base_scope is None or cand_scope is None:
        return issues, {
            "environment_match": NOT_MEASURED,
            "differences": differences,
        }

    base_status = base_scope.get("status")
    cand_status = cand_scope.get("status")
    if base_status == "UNSUPPORTED" and cand_status == "UNSUPPORTED":
        issues.append({
            "category": NOT_MEASURED,
            "code": "unsupported",
            "message": "both reports mark this target/phase UNSUPPORTED",
        })
        return issues, {"environment_match": NOT_MEASURED, "differences": differences}
    if base_status != PASS or cand_status != PASS:
        if "UNSUPPORTED" in (base_status, cand_status) and PASS in (base_status, cand_status):
            add(
                INCOMPARABLE, "status_mismatch",
                f"one report is UNSUPPORTED and the other is PASS "
                f"(baseline={base_status}, candidate={cand_status})",
            )
        else:
            add(
                INVALID_EVIDENCE, "benchmark_status",
                f"benchmark run is not PASS (baseline={base_status}, candidate={cand_status}); "
                f"failed, partial, blocked, timeout, not-run or unknown runs are not evidence",
            )
        return issues, {"environment_match": NOT_ASSESSED, "differences": differences}

    # Scope-level structural issues from extraction.
    for scope_label, scope in (("baseline", base_scope), ("candidate", cand_scope)):
        if scope.get("stage_issue"):
            add(
                INVALID_EVIDENCE, "stage_status",
                f"{scope_label}: {scope['stage_issue']}",
            )
        for reason in scope.get("invalid_metadata", []):
            add(INVALID_EVIDENCE, "invalid_metadata", f"{scope_label}: {reason}")

    # Missing provenance at report and scope level.
    report_missing = sorted(
        set(base_parsed.get("provenance_missing", []))
        | set(cand_parsed.get("provenance_missing", []))
    )
    if report_missing:
        add(
            INCOMPARABLE, "missing_provenance",
            f"report provenance is missing required field(s): {', '.join(report_missing)}",
        )
    scope_missing = sorted(
        set(base_scope.get("provenance_missing", []))
        | set(cand_scope.get("provenance_missing", []))
    )
    if scope_missing:
        add(
            INCOMPARABLE, "missing_provenance",
            f"scope provenance is missing required field(s): {', '.join(scope_missing)}",
        )

    def compare(field: str, code: str, base_value: Any, cand_value: Any) -> None:
        if base_value is None or cand_value is None:
            return
        if base_value != cand_value:
            add(
                INCOMPARABLE, code,
                f"{field} differs: baseline={base_value!r}, candidate={cand_value!r}",
            )

    compare("architecture", "architecture_mismatch", base_scope["arch"], cand_scope["arch"])
    compare(
        "memory_model", "memory_model_mismatch",
        base_scope["memory_model"], cand_scope["memory_model"],
    )
    compare(
        "execution_profile", "execution_profile_mismatch",
        base_scope["execution_profile"], cand_scope["execution_profile"],
    )
    compare("cpu_count", "cpu_count_mismatch", base_scope["cpus"], cand_scope["cpus"])
    if base_scope["observed_cpus"] is not None or cand_scope["observed_cpus"] is not None:
        if base_scope["observed_cpus"] != cand_scope["observed_cpus"]:
            add(
                INCOMPARABLE, "cpu_count_mismatch",
                f"observed CPU count differs: baseline={base_scope['observed_cpus']!r}, "
                f"candidate={cand_scope['observed_cpus']!r}",
            )
    compare(
        "guest_ram", "guest_ram_mismatch",
        _normalize_ram(base_scope["guest_ram"]), _normalize_ram(cand_scope["guest_ram"]),
    )
    compare(
        "cpu_model", "cpu_model_mismatch",
        (base_scope["cpu_model"] or "").lower() or None,
        (cand_scope["cpu_model"] or "").lower() or None,
    )
    compare(
        "qemu_version", "qemu_version_mismatch",
        base_scope["qemu_version"], cand_scope["qemu_version"],
    )
    compare(
        "report qemu_version", "qemu_version_mismatch",
        base_parsed.get("qemu"), cand_parsed.get("qemu"),
    )
    compare(
        "qemu_machine", "qemu_machine_mismatch",
        (base_scope["qemu_machine"] or "").lower() or None,
        (cand_scope["qemu_machine"] or "").lower() or None,
    )
    compare(
        "host", "host_mismatch",
        (base_parsed.get("host") or "").lower() or None,
        (cand_parsed.get("host") or "").lower() or None,
    )
    base_workload = _canonical(base_scope["workload"]) if base_scope["workload"] else None
    cand_workload = _canonical(cand_scope["workload"]) if cand_scope["workload"] else None
    compare("workload", "workload_mismatch", base_workload, cand_workload)
    base_runtime_workload = (
        _canonical(base_scope["runtime_workload"]) if base_scope["runtime_workload"] else None
    )
    cand_runtime_workload = (
        _canonical(cand_scope["runtime_workload"]) if cand_scope["runtime_workload"] else None
    )
    compare(
        "runtime workload", "workload_mismatch",
        base_runtime_workload, cand_runtime_workload,
    )
    compare(
        "RTOS peer", "peer_os_mismatch",
        base_scope["rtos_kind"], cand_scope["rtos_kind"],
    )

    def compiler_identity(scope: dict) -> Optional[dict]:
        compiler = scope.get("compiler")
        if not isinstance(compiler, dict):
            return None
        return {
            "name": compiler.get("name"),
            "version": compiler.get("version"),
        }

    compare(
        "compiler", "compiler_mismatch",
        _canonical(compiler_identity(base_scope)) if compiler_identity(base_scope) else None,
        _canonical(compiler_identity(cand_scope)) if compiler_identity(cand_scope) else None,
    )

    blocking = [issue for issue in issues if issue["category"] != NOT_MEASURED]
    if any(issue["category"] == INVALID_EVIDENCE for issue in blocking):
        match = "INVALID"
    elif blocking:
        match = INCOMPARABLE
    else:
        match = "EXACT"
    return issues, {"environment_match": match, "differences": differences}


def _issue_category(issues: list[dict]) -> Optional[str]:
    for category in (INVALID_EVIDENCE, INCOMPARABLE, NOT_MEASURED):
        if any(issue["category"] == category for issue in issues):
            return category
    return None


def _false_pass_reason(issues: list[dict], category: str) -> str:
    relevant = [issue for issue in issues if issue["category"] == category]
    return "; ".join(dict.fromkeys(issue["message"] for issue in relevant)) or category


def _measurement_invalid_reason(
    measurement: dict,
    cfg: dict,
    label: str,
) -> Optional[str]:
    if measurement.get("invalid_reason"):
        return f"{label}: {measurement['invalid_reason']}"
    value = measurement.get("value")
    if value is None or not math.isfinite(value):
        return f"{label}: measurement is missing or non-finite"
    if value == 0:
        allow_zero = cfg.get("allow_zero")
        if allow_zero is None:
            allow_zero = _is_count_metric("", measurement.get("kind", ""))
        if not allow_zero:
            return f"{label}: zero measurement is invalid (zero denominator or unmeasured value)"
    min_boots = cfg.get("min_boots")
    if min_boots is not None:
        boots = measurement.get("boots")
        if boots is not None and boots < min_boots:
            return f"{label}: insufficient boots ({boots} < required {min_boots})"
    min_samples = cfg.get("min_samples")
    if min_samples is not None:
        samples = measurement.get("samples")
        if samples is not None and samples < min_samples:
            return f"{label}: insufficient samples ({samples} < required {min_samples})"
    per_boot = measurement.get("per_boot")
    if per_boot:
        for item in per_boot:
            if item is None or not math.isfinite(item) or item < 0:
                return f"{label}: invalid per-boot sample {item!r}"
    return None


def _metric_record(
    *,
    target: str,
    phase: str,
    metric: str,
    baseline: Optional[dict],
    candidate: Optional[dict],
    cfg: dict,
    verdict: str,
    reason: str,
    comparison_mode: str,
    required: bool,
    absolute_change: Optional[float] = None,
    percentage_change: Optional[float] = None,
    scope_issues: Optional[list[dict]] = None,
) -> dict:
    base_value = baseline.get("value") if baseline else None
    cand_value = candidate.get("value") if candidate else None
    unit = (baseline or candidate or {}).get("unit")
    return {
        "target": target,
        "phase": phase,
        "metric": metric,
        "unit": unit,
        "direction": cfg.get("direction", "lower_is_better"),
        "baseline": {
            "value": _round(base_value),
            "unit": (baseline or {}).get("unit"),
            "source": (baseline or {}).get("source"),
        },
        "candidate": {
            "value": _round(cand_value),
            "unit": (candidate or {}).get("unit"),
            "source": (candidate or {}).get("source"),
        },
        "absolute_change": _round(absolute_change),
        "percentage_change": _round(percentage_change),
        "threshold": {
            "max_regression_pct": cfg.get("max_regression_pct"),
            "max_absolute_change": cfg.get("max_absolute_change"),
            "max_value": cfg.get("max_value"),
            "min_value": cfg.get("min_value"),
            "min_boots": cfg.get("min_boots"),
            "min_samples": cfg.get("min_samples"),
        },
        "comparison_mode": comparison_mode,
        "statistical_confidence_claimed": False,
        "required": required,
        "verdict": verdict,
        "reason": reason,
        "evidence_source": {
            "baseline": (baseline or {}).get("source"),
            "candidate": (candidate or {}).get("source"),
        },
    }


def _evaluate_common_metric(
    *,
    target: str,
    phase: str,
    metric: str,
    baseline: dict,
    candidate: dict,
    cfg: dict,
    required: bool,
    scope_issues: list[dict],
    scope_boots: tuple[Optional[int], Optional[int]],
) -> dict:
    base_value = baseline.get("value")
    cand_value = candidate.get("value")
    absolute = None
    percentage = None
    mode = "aggregate"
    if (
        base_value is not None and cand_value is not None
        and baseline.get("unit") == candidate.get("unit")
        and math.isfinite(base_value) and math.isfinite(cand_value)
    ):
        absolute = cand_value - base_value
        percentage = (absolute / base_value * 100.0) if base_value > 0 else None

    def blocked_scope_verdict() -> Optional[tuple[str, str]]:
        category = _issue_category(scope_issues)
        if category in (INVALID_EVIDENCE, INCOMPARABLE, NOT_MEASURED):
            return category, _false_pass_reason(scope_issues, category)
        return None

    base_invalid = _measurement_invalid_reason(baseline, cfg, "baseline")
    cand_invalid = _measurement_invalid_reason(candidate, cfg, "candidate")
    if base_invalid or cand_invalid:
        return _metric_record(
            target=target, phase=phase, metric=metric,
            baseline=baseline, candidate=candidate, cfg=cfg,
            verdict=INVALID_EVIDENCE,
            reason="; ".join(item for item in (base_invalid, cand_invalid) if item),
            comparison_mode=mode, required=required,
            absolute_change=absolute, percentage_change=percentage,
        )

    # Operations missing from some boots is incomplete evidence even when stats exist.
    for label, measurement, total_boots in (
        ("baseline", baseline, scope_boots[0]),
        ("candidate", candidate, scope_boots[1]),
    ):
        boots = measurement.get("boots")
        if boots is not None and total_boots is not None and boots < total_boots:
            return _metric_record(
                target=target, phase=phase, metric=metric,
                baseline=baseline, candidate=candidate, cfg=cfg,
                verdict=INVALID_EVIDENCE,
                reason=(
                    f"{label}: operation present in only {boots} of {total_boots} boots "
                    "(incomplete evidence; omitted operations cannot pass)"
                ),
                comparison_mode=mode, required=required,
                absolute_change=absolute, percentage_change=percentage,
            )

    if base_value == 0 and not _is_count_metric(metric, baseline.get("kind", "")):
        return _metric_record(
            target=target, phase=phase, metric=metric,
            baseline=baseline, candidate=candidate, cfg=cfg,
            verdict=INVALID_EVIDENCE,
            reason="baseline value is zero; a ratio (zero denominator) is not meaningful",
            comparison_mode=mode, required=required,
            absolute_change=absolute, percentage_change=percentage,
        )

    blocked = blocked_scope_verdict()
    if blocked is not None:
        verdict, reason = blocked
        return _metric_record(
            target=target, phase=phase, metric=metric,
            baseline=baseline, candidate=candidate, cfg=cfg,
            verdict=verdict, reason=reason,
            comparison_mode=mode, required=required,
            absolute_change=absolute, percentage_change=percentage,
        )

    if baseline.get("unit") != candidate.get("unit"):
        return _metric_record(
            target=target, phase=phase, metric=metric,
            baseline=baseline, candidate=candidate, cfg=cfg,
            verdict=INCOMPARABLE,
            reason=(
                f"measurement units differ: baseline={baseline.get('unit')!r}, "
                f"candidate={candidate.get('unit')!r}; no conversion is attempted"
            ),
            comparison_mode=mode, required=required,
            absolute_change=None, percentage_change=None,
        )

    assert base_value is not None and cand_value is not None
    direction = cfg.get("direction", "lower_is_better")
    pct_limit = float(cfg.get("max_regression_pct") or 0.0)
    abs_limit = cfg.get("max_absolute_change")
    max_value = cfg.get("max_value")
    min_value = cfg.get("min_value")

    if direction == "lower_is_better":
        worse_delta = cand_value - base_value
        better_delta = base_value - cand_value
    else:
        worse_delta = base_value - cand_value
        better_delta = cand_value - base_value
    worse_pct = (worse_delta / base_value * 100.0) if base_value > 0 else None
    better_pct = (better_delta / base_value * 100.0) if base_value > 0 else None

    reasons: list[str] = []
    verdict = PASS

    # Budgets and absolute thresholds are hard acceptance limits.
    if max_value is not None and cand_value > max_value:
        verdict = REGRESSION
        reasons.append(
            f"candidate {cand_value:g} exceeds max_value budget {max_value:g}"
        )
    if min_value is not None and cand_value < min_value:
        verdict = REGRESSION
        reasons.append(
            f"candidate {cand_value:g} is below min_value floor {min_value:g}"
        )
    if abs_limit is not None and worse_delta > 0 and worse_delta >= abs_limit:
        verdict = REGRESSION
        reasons.append(
            f"absolute worsening {worse_delta:g} is at or above threshold {abs_limit:g}"
        )

    base_per_boot = baseline.get("per_boot")
    cand_per_boot = candidate.get("per_boot")
    noise_aware = bool(base_per_boot and cand_per_boot)
    if noise_aware:
        mode = "boot_samples_noise_aware"
        limit_ratio = 1.0 + pct_limit / 100.0
        judgement = judge(base_per_boot, cand_per_boot, limit_ratio)
        if direction == "lower_is_better":
            noise_regression = judgement == "slower"
            noise_improved = judgement == "faster"
        else:
            noise_regression = judgement == "faster"
            noise_improved = judgement == "slower"
        if noise_regression and verdict != REGRESSION:
            verdict = REGRESSION
            reasons.append(
                f"per-boot samples show regression beyond ratio limit {limit_ratio:g} "
                "(run_bench_diff.judge semantics: full boot separation required)"
            )
        elif noise_improved and verdict == PASS:
            verdict = IMPROVED
            reasons.append(
                f"per-boot samples show improvement beyond ratio limit {limit_ratio:g}"
            )
        if verdict == PASS:
            reasons.append(
                f"per-boot samples show no threshold-separated change "
                f"(ratio threshold {pct_limit:g}%)"
            )
    else:
        if worse_pct is not None and worse_pct > 0 and worse_pct >= pct_limit:
            verdict = REGRESSION
            reasons.append(
                f"candidate is {worse_pct:.4g}% worse than baseline "
                f"(threshold {pct_limit:g}%, at or above triggers)"
            )
        elif better_pct is not None and better_pct > 0 and better_pct >= pct_limit and verdict == PASS:
            verdict = IMPROVED
            reasons.append(
                f"candidate is {better_pct:.4g}% better than baseline "
                f"(threshold {pct_limit:g}%)"
            )
        if verdict == PASS:
            reasons.append(
                f"candidate change is within aggregate threshold ({pct_limit:g}%)"
            )

    if mode == "aggregate":
        reasons.append("aggregate comparison only; no statistical confidence claimed")
    else:
        reasons.append("boot-sample noise-aware comparison; no formal confidence claimed")

    return _metric_record(
        target=target, phase=phase, metric=metric,
        baseline=baseline, candidate=candidate, cfg=cfg,
        verdict=verdict, reason="; ".join(reasons),
        comparison_mode=mode, required=required,
        absolute_change=absolute, percentage_change=percentage,
    )


def _scope_finding(
    target: str, phase: str, category: str, code: str, reason: str, *,
    required: bool = False,
) -> dict:
    return {
        "target": target,
        "phase": phase,
        "metric": None,
        "category": category,
        "code": code,
        "reason": reason,
        "required": required,
        "verdict": category,
    }


def compare_reports(
    baseline_parsed: dict,
    candidate_parsed: dict,
    policy: dict,
) -> dict:
    metrics_out: list[dict] = []
    scope_findings: list[dict] = []
    added_metrics: list[dict] = []
    removed_metrics: list[dict] = []
    comparability: list[dict] = []
    required_metrics_by_scope: list[dict] = []

    # Report-level failures stop value comparison; they are never converted into PASS.
    for parsed in (baseline_parsed, candidate_parsed):
        for error in parsed.get("errors", []):
            finding = _scope_finding(
                "*", "*", error["category"], error["code"], error["message"]
            )
            scope_findings.append(finding)
    if baseline_parsed.get("error_kind") == "io_error" or candidate_parsed.get("error_kind") == "io_error":
        return _empty_report(baseline_parsed, candidate_parsed, policy, scope_findings)

    format_ok = (
        baseline_parsed.get("format") is not None
        and candidate_parsed.get("format") is not None
        and baseline_parsed.get("format") == candidate_parsed.get("format")
    )
    if baseline_parsed.get("format") and candidate_parsed.get("format") and not format_ok:
        scope_findings.append(_scope_finding(
            "*", "*", INVALID_EVIDENCE, "format_mismatch",
            f"baseline format {baseline_parsed.get('format')!r} differs from "
            f"candidate format {candidate_parsed.get('format')!r}",
        ))
        return _empty_report(baseline_parsed, candidate_parsed, policy, scope_findings)

    if not baseline_parsed.get("scopes") and baseline_parsed.get("format"):
        scope_findings.append(_scope_finding(
            "*", "*", MISSING_EVIDENCE, "no_evidence",
            "baseline report contains no benchmark entries", required=True,
        ))
    if not candidate_parsed.get("scopes") and candidate_parsed.get("format"):
        scope_findings.append(_scope_finding(
            "*", "*", MISSING_EVIDENCE, "no_evidence",
            "candidate report contains no benchmark entries", required=True,
        ))
    if not format_ok or not baseline_parsed.get("scopes") or not candidate_parsed.get("scopes"):
        return _empty_report(baseline_parsed, candidate_parsed, policy, scope_findings)

    all_scope_keys = sorted(
        set(baseline_parsed["scopes"]) | set(candidate_parsed["scopes"]),
        key=lambda key: (key[0], key[1]),
    )
    for target, phase in all_scope_keys:
        base_scope = baseline_parsed["scopes"].get((target, phase))
        cand_scope = candidate_parsed["scopes"].get((target, phase))
        matching_rules = [
            rule for rule in policy.get("required_operations", [])
            if _rule_matches(rule, target, phase)
        ]
        required_metrics = sorted({rule["metric"] for rule in matching_rules})

        if base_scope is None or cand_scope is None:
            present = base_scope or cand_scope
            assert present is not None
            status = present.get("status")
            side_missing = "baseline" if base_scope is None else "candidate"
            present_side = "candidate" if base_scope is None else "baseline"
            if status == "UNSUPPORTED":
                scope_findings.append(_scope_finding(
                    target, phase, NOT_MEASURED, "unsupported",
                    f"{present_side} marks this scope UNSUPPORTED; no comparison",
                ))
                comparability.append({
                    "target": target, "phase": phase,
                    "environment_match": NOT_MEASURED,
                    "differences": [],
                })
                continue
            if status != PASS:
                scope_findings.append(_scope_finding(
                    target, phase, INVALID_EVIDENCE, "benchmark_status",
                    f"{present_side} scope status is {status!r}; no usable evidence",
                ))
            if required_metrics:
                scope_findings.append(_scope_finding(
                    target, phase, MISSING_EVIDENCE, "missing_scope",
                    f"{side_missing} report is missing this scope required by policy "
                    f"({', '.join(required_metrics)})",
                    required=True,
                ))
            elif status == PASS:
                scope_findings.append(_scope_finding(
                    target, phase, NOT_MEASURED, "missing_scope",
                    f"{side_missing} report has no entry for this scope "
                    f"({present_side} status={status!r})",
                ))
            else:
                scope_findings.append(_scope_finding(
                    target, phase, NOT_MEASURED, "missing_scope",
                    f"{side_missing} report has no entry for this scope "
                    f"({present_side} status={status!r})",
                ))
            comparability.append({
                "target": target, "phase": phase,
                "environment_match": NOT_MEASURED,
                "differences": [{
                    "code": "missing_scope",
                    "message": f"{side_missing} report has no entry for this scope",
                }],
            })
            # Explicitly report metrics that exist on the present side as added/removed.
            present_metrics = present.get("metrics", {})
            for metric in sorted(present_metrics):
                measurement = present_metrics[metric]
                required = metric in required_metrics
                verdict = MISSING_EVIDENCE if required else NOT_MEASURED
                cfg = _resolve_metric_config(policy, target, metric)
                for rule in matching_rules:
                    if rule["metric"] == metric:
                        if rule.get("min_boots") is not None:
                            cfg["min_boots"] = rule["min_boots"]
                        if rule.get("min_samples") is not None:
                            cfg["min_samples"] = rule["min_samples"]
                record = _metric_record(
                    target=target, phase=phase, metric=metric,
                    baseline=measurement if base_scope is not None else None,
                    candidate=measurement if cand_scope is not None else None,
                    cfg=cfg, verdict=verdict,
                    reason=(
                        f"{side_missing} report has no entry for this scope; "
                        + ("required operation has no baseline/candidate pair" if required
                           else "no comparison possible")
                    ),
                    comparison_mode="aggregate", required=required,
                )
                metrics_out.append(record)
                entry = {
                    "target": target, "phase": phase, "metric": metric,
                    "unit": measurement.get("unit"),
                    "baseline_value": record["baseline"]["value"],
                    "candidate_value": record["candidate"]["value"],
                    "verdict": verdict,
                    "reason": record["reason"],
                }
                if base_scope is None:
                    added_metrics.append(entry)
                else:
                    removed_metrics.append(entry)
            # Required metrics absent from the present side too.
            for metric in required_metrics:
                if metric not in present_metrics:
                    cfg = _resolve_metric_config(policy, target, metric)
                    record = _metric_record(
                        target=target, phase=phase, metric=metric,
                        baseline=None, candidate=None, cfg=cfg,
                        verdict=MISSING_EVIDENCE,
                        reason=f"required operation {metric!r} is missing from the "
                               f"{present_side} report and baseline/candidate pair is unavailable",
                        comparison_mode="aggregate", required=True,
                    )
                    metrics_out.append(record)
            # Optional deadline-miss requirement with no measurement.
            for block in policy.get("deadline_misses", []):
                if not block["required"]:
                    continue
                if any(
                    any(fnmatch.fnmatchcase(metric, pattern) for pattern in block["patterns"])
                    for metric in present_metrics
                ):
                    continue
                metric = block["patterns"][0]
                if any(
                    item["target"] == target and item["phase"] == phase
                    and item["metric"] == metric and item["verdict"] == MISSING_EVIDENCE
                    for item in metrics_out
                ):
                    continue
                cfg = _resolve_metric_config(policy, target, metric)
                metrics_out.append(_metric_record(
                    target=target, phase=phase, metric=metric,
                    baseline=None, candidate=None, cfg=cfg,
                    verdict=MISSING_EVIDENCE,
                    reason="policy requires deadline-miss measurements but none are present",
                    comparison_mode="aggregate", required=True,
                ))
            continue

        issues, comparability_entry = _scope_issues_for_pair(
            baseline_parsed, candidate_parsed, base_scope, cand_scope
        )
        comparability.append({
            "target": target, "phase": phase,
            **comparability_entry,
            "baseline_status": base_scope.get("status"),
            "candidate_status": cand_scope.get("status"),
        })
        for issue in issues:
            if issue["category"] == NOT_MEASURED:
                scope_findings.append(_scope_finding(
                    target, phase, NOT_MEASURED, issue["code"], issue["message"],
                ))
            else:
                scope_findings.append(_scope_finding(
                    target, phase, issue["category"], issue["code"], issue["message"],
                ))

        # Extraction issues are scope-level invalid evidence.
        seen_extract: set[tuple[str, str]] = set()
        for label, scope in (("baseline", base_scope), ("candidate", cand_scope)):
            for issue in scope.get("extract_issues", []):
                key = (issue["code"], issue["message"])
                if key in seen_extract:
                    continue
                seen_extract.add(key)
                finding = _scope_finding(
                    target, phase, issue["category"], issue["code"],
                    f"{label}: {issue['message']}",
                )
                scope_findings.append(finding)

        base_metrics = base_scope.get("metrics", {})
        cand_metrics = cand_scope.get("metrics", {})
        union_metrics = sorted(set(base_metrics) | set(cand_metrics))
        scope_category = _issue_category(issues)

        # Determine required operations for this scope; skip unsupported pairs.
        supported_pair = not (
            base_scope.get("status") == "UNSUPPORTED"
            and cand_scope.get("status") == "UNSUPPORTED"
        )
        if supported_pair:
            for rule in matching_rules:
                if rule["metric"] not in union_metrics:
                    cfg = _resolve_metric_config(policy, target, rule["metric"])
                    if rule.get("min_boots") is not None:
                        cfg["min_boots"] = rule["min_boots"]
                    if rule.get("min_samples") is not None:
                        cfg["min_samples"] = rule["min_samples"]
                    if scope_category in (INVALID_EVIDENCE, INCOMPARABLE):
                        verdict = scope_category
                        reason = _false_pass_reason(issues, scope_category)
                    else:
                        verdict = MISSING_EVIDENCE
                        reason = (
                            f"required operation {rule['metric']!r} is missing from both "
                            "baseline and candidate reports; deleting it cannot produce PASS"
                        )
                    record = _metric_record(
                        target=target, phase=phase, metric=rule["metric"],
                        baseline=None, candidate=None, cfg=cfg,
                        verdict=verdict, reason=reason,
                        comparison_mode="aggregate", required=True,
                    )
                    metrics_out.append(record)
            for block in policy.get("deadline_misses", []):
                if not block["required"]:
                    continue
                if any(
                    any(fnmatch.fnmatchcase(metric, pattern) for pattern in block["patterns"])
                    for metric in union_metrics
                ):
                    continue
                metric = block["patterns"][0]
                cfg = _resolve_metric_config(policy, target, metric)
                metrics_out.append(_metric_record(
                    target=target, phase=phase, metric=metric,
                    baseline=None, candidate=None, cfg=cfg,
                    verdict=MISSING_EVIDENCE,
                    reason="policy requires deadline-miss measurements but none are present",
                    comparison_mode="aggregate", required=True,
                ))

        for metric in union_metrics:
            base_measurement = base_metrics.get(metric)
            cand_measurement = cand_metrics.get(metric)
            cfg = _resolve_metric_config(policy, target, metric)
            rules = _rules_for_metric(policy, target, phase, metric)
            for rule in rules:
                if rule.get("min_boots") is not None:
                    cfg["min_boots"] = max(cfg.get("min_boots") or 0, rule["min_boots"])
                if rule.get("min_samples") is not None:
                    cfg["min_samples"] = max(
                        cfg.get("min_samples") or 0, rule["min_samples"]
                    )
            required = bool(rules) or _metric_required(policy, target, phase, metric)

            if base_measurement is None:
                # Added only in candidate.
                if scope_category in (INVALID_EVIDENCE, INCOMPARABLE):
                    verdict = scope_category
                    reason = _false_pass_reason(issues, scope_category)
                elif required:
                    verdict = MISSING_EVIDENCE
                    reason = (
                        "operation is present only in candidate and has no baseline "
                        "measurement (required operation)"
                    )
                else:
                    verdict = NOT_MEASURED
                    reason = "operation is present only in candidate and has no baseline measurement"
                record = _metric_record(
                    target=target, phase=phase, metric=metric,
                    baseline=None, candidate=cand_measurement, cfg=cfg,
                    verdict=verdict, reason=reason,
                    comparison_mode="aggregate", required=required,
                )
                metrics_out.append(record)
                added_metrics.append({
                    "target": target, "phase": phase, "metric": metric,
                    "unit": cand_measurement.get("unit"),
                    "baseline_value": None,
                    "candidate_value": record["candidate"]["value"],
                    "verdict": verdict,
                    "reason": record["reason"],
                })
                continue
            if cand_measurement is None:
                # Removed from candidate.
                if scope_category in (INVALID_EVIDENCE, INCOMPARABLE):
                    verdict = scope_category
                    reason = _false_pass_reason(issues, scope_category)
                elif required:
                    verdict = MISSING_EVIDENCE
                    reason = (
                        "operation is present only in baseline; candidate measurement "
                        "is missing (required operation)"
                    )
                else:
                    verdict = NOT_MEASURED
                    reason = (
                        "operation is present only in baseline; candidate measurement is missing"
                    )
                record = _metric_record(
                    target=target, phase=phase, metric=metric,
                    baseline=base_measurement, candidate=None, cfg=cfg,
                    verdict=verdict, reason=reason,
                    comparison_mode="aggregate", required=required,
                )
                metrics_out.append(record)
                removed_metrics.append({
                    "target": target, "phase": phase, "metric": metric,
                    "unit": base_measurement.get("unit"),
                    "baseline_value": record["baseline"]["value"],
                    "candidate_value": None,
                    "verdict": verdict,
                    "reason": record["reason"],
                })
                continue

            record = _evaluate_common_metric(
                target=target, phase=phase, metric=metric,
                baseline=base_measurement, candidate=cand_measurement,
                cfg=cfg, required=required, scope_issues=issues,
                scope_boots=(base_scope.get("boots"), cand_scope.get("boots")),
            )
            metrics_out.append(record)

    _deduplicate_findings(scope_findings)
    return _build_report(
        baseline_parsed, candidate_parsed, policy,
        metrics_out, scope_findings, added_metrics, removed_metrics, comparability,
    )


def _deduplicate_findings(findings: list[dict]) -> None:
    seen: set[tuple] = set()
    unique: list[dict] = []
    for finding in findings:
        key = (
            finding.get("target"), finding.get("phase"),
            finding.get("category"), finding.get("code"), finding.get("reason"),
        )
        if key in seen:
            continue
        seen.add(key)
        unique.append(finding)
    findings[:] = unique


def _empty_report(
    baseline_parsed: dict,
    candidate_parsed: dict,
    policy: dict,
    scope_findings: list[dict],
) -> dict:
    return _build_report(
        baseline_parsed, candidate_parsed, policy,
        [], scope_findings, [], [], [],
    )


def _overall_verdict(records: list[dict], findings: list[dict]) -> str:
    categories = {item["verdict"] for item in records}
    categories |= {item["category"] for item in findings}
    for category in (INVALID_EVIDENCE, REGRESSION, INCOMPARABLE, MISSING_EVIDENCE):
        if category in categories:
            return category
    if not categories:
        return NOT_MEASURED
    if categories == {NOT_MEASURED}:
        return NOT_MEASURED
    return PASS


def _build_report(
    baseline_parsed: dict,
    candidate_parsed: dict,
    policy: dict,
    metrics: list[dict],
    scope_findings: list[dict],
    added: list[dict],
    removed: list[dict],
    comparability: list[dict],
) -> dict:
    metrics_sorted = sorted(
        metrics, key=lambda item: (item["target"], item["phase"], item["metric"])
    )
    findings_sorted = sorted(
        scope_findings,
        key=lambda item: (
            str(item.get("target")), str(item.get("phase")),
            str(item.get("category")), str(item.get("code")), str(item.get("reason")),
        ),
    )
    added_sorted = sorted(
        added, key=lambda item: (item["target"], item["phase"], item["metric"])
    )
    removed_sorted = sorted(
        removed, key=lambda item: (item["target"], item["phase"], item["metric"])
    )
    comparability_sorted = sorted(
        comparability, key=lambda item: (item["target"], item["phase"])
    )

    counts = {category: 0 for category in CATEGORIES}
    blocking = 0
    for record in metrics_sorted:
        counts[record["verdict"]] = counts.get(record["verdict"], 0) + 1
        if record["verdict"] in BLOCKING_CATEGORIES:
            blocking += 1
    finding_counts = {category: 0 for category in CATEGORIES}
    for finding in findings_sorted:
        category = finding["category"]
        counts[category] = counts.get(category, 0) + 1
        finding_counts[category] = finding_counts.get(category, 0) + 1
        if category in BLOCKING_CATEGORIES:
            blocking += 1

    modes = {"aggregate": 0, "boot_samples_noise_aware": 0}
    for record in metrics_sorted:
        mode = record.get("comparison_mode", "aggregate")
        modes[mode] = modes.get(mode, 0) + 1

    overall = _overall_verdict(metrics_sorted, findings_sorted)
    baseline_rev = baseline_parsed.get("commit")
    candidate_rev = candidate_parsed.get("commit")
    report = {
        "schema_version": REPORT_SCHEMA_VERSION,
        "engine": {"name": ENGINE_NAME, "version": ENGINE_VERSION},
        "policy": {
            "name": policy.get("name"),
            "description": policy.get("description"),
            "sha256": policy.get("sha256"),
            "path": policy.get("path"),
        },
        "inputs": {
            "baseline": {
                "path": baseline_parsed.get("path"),
                "sha256": baseline_parsed.get("sha256"),
                "format": baseline_parsed.get("format"),
                "commit": baseline_rev,
                "qemu": baseline_parsed.get("qemu"),
                "host": baseline_parsed.get("host"),
            },
            "candidate": {
                "path": candidate_parsed.get("path"),
                "sha256": candidate_parsed.get("sha256"),
                "format": candidate_parsed.get("format"),
                "commit": candidate_rev,
                "qemu": candidate_parsed.get("qemu"),
                "host": candidate_parsed.get("host"),
            },
        },
        "summary": {
            "overall_verdict": overall,
            "counts": counts,
            "finding_counts": finding_counts,
            "strict_blocking_findings": blocking,
            "changed_commits": (
                baseline_rev is not None and candidate_rev is not None
                and baseline_rev != candidate_rev
            ),
            "compared_scopes": len(comparability_sorted),
            "comparison_modes": modes,
            "metrics_compared": len(metrics_sorted),
            "added_metrics": len(added_sorted),
            "removed_metrics": len(removed_sorted),
            "provenance_affects_comparability": any(
                item.get("environment_match") in (INCOMPARABLE, "INVALID")
                for item in comparability_sorted
            ),
        },
        "comparability": comparability_sorted,
        "metrics": metrics_sorted,
        "added_metrics": added_sorted,
        "removed_metrics": removed_sorted,
        "scope_findings": findings_sorted,
        "limitations": list(DEFAULT_LIMITATIONS),
    }
    return report


def render_json(report: dict) -> str:
    return json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def _md_escape(value: Any) -> str:
    text = "" if value is None else str(value)
    return text.replace("|", "\\|").replace("\n", " ").replace("\r", " ")


CSV_COLUMNS = (
    "target", "phase", "metric", "unit", "comparison_mode", "required",
    "baseline_value", "candidate_value", "absolute_change", "percentage_change",
    "max_regression_pct", "max_absolute_change", "max_value", "min_value",
    "verdict", "reason", "baseline_source", "candidate_source",
)


def render_csv(report: dict) -> str:
    stream = io.StringIO()
    writer = csv.DictWriter(stream, fieldnames=CSV_COLUMNS, lineterminator="\n")
    writer.writeheader()
    for record in report.get("metrics", []):
        threshold = record.get("threshold", {})
        row = {
            "target": record.get("target"),
            "phase": record.get("phase"),
            "metric": record.get("metric"),
            "unit": record.get("unit"),
            "comparison_mode": record.get("comparison_mode"),
            "required": str(bool(record.get("required"))).lower(),
            "baseline_value": "" if record["baseline"].get("value") is None
            else record["baseline"]["value"],
            "candidate_value": "" if record["candidate"].get("value") is None
            else record["candidate"]["value"],
            "absolute_change": "" if record.get("absolute_change") is None
            else record["absolute_change"],
            "percentage_change": "" if record.get("percentage_change") is None
            else record["percentage_change"],
            "max_regression_pct": threshold.get("max_regression_pct"),
            "max_absolute_change": "" if threshold.get("max_absolute_change") is None
            else threshold["max_absolute_change"],
            "max_value": "" if threshold.get("max_value") is None
            else threshold["max_value"],
            "min_value": "" if threshold.get("min_value") is None
            else threshold["min_value"],
            "verdict": record.get("verdict"),
            "reason": record.get("reason", "").replace("\n", " ").replace("\r", " "),
            "baseline_source": record["baseline"].get("source") or "",
            "candidate_source": record["candidate"].get("source") or "",
        }
        writer.writerow(row)
    return stream.getvalue()


def render_markdown(report: dict) -> str:
    summary = report["summary"]
    lines = [
        "# Bharat-OS Performance Regression Report",
        "",
        "> Offline comparison of supplied evidence only. This report does not build, "
        "boot, qualify hardware or prove real-time guarantees.",
        "",
        "## Inputs and policy",
        "",
        f"- Policy: `{_md_escape(report['policy'].get('name'))}` "
        f"(sha256 `{_md_escape(report['policy'].get('sha256'))}`)",
        f"- Baseline: `{_md_escape(report['inputs']['baseline'].get('path'))}` "
        f"(commit `{_md_escape(report['inputs']['baseline'].get('commit'))}`, "
        f"sha256 `{_md_escape(report['inputs']['baseline'].get('sha256'))}`)",
        f"- Candidate: `{_md_escape(report['inputs']['candidate'].get('path'))}` "
        f"(commit `{_md_escape(report['inputs']['candidate'].get('commit'))}`, "
        f"sha256 `{_md_escape(report['inputs']['candidate'].get('sha256'))}`)",
        f"- Changed commits (expected and allowed): "
        f"`{str(summary.get('changed_commits')).lower()}`",
        "",
        "## Summary",
        "",
        f"- Overall verdict: **{summary['overall_verdict']}**",
        f"- Strict-blocking findings: **{summary['strict_blocking_findings']}**",
        f"- Metrics compared: {summary['metrics_compared']} "
        f"(aggregate: {summary['comparison_modes'].get('aggregate', 0)}, "
        f"boot-sample noise-aware: "
        f"{summary['comparison_modes'].get('boot_samples_noise_aware', 0)})",
        f"- Added metrics: {summary['added_metrics']}; removed metrics: "
        f"{summary['removed_metrics']}",
        "- Counts: " + ", ".join(
            f"{category}={summary['counts'].get(category, 0)}"
            for category in CATEGORIES
        ),
        "",
    ]
    if report.get("comparability"):
        lines += [
            "## Environment comparability", "",
            "`EXACT` means the available provenance fields matched. `INCOMPARABLE` "
            "or `INVALID` means equivalent environmental conditions were not established.",
            "",
            "| Target | Phase | Environment | Differences |",
            "|---|---|---|---|",
        ]
        for item in report["comparability"]:
            differences = "; ".join(
                diff.get("message", "") for diff in item.get("differences", [])
            ) or "-"
            lines.append(
                f"| `{_md_escape(item.get('target'))}` | "
                f"`{_md_escape(item.get('phase'))}` | "
                f"{_md_escape(item.get('environment_match'))} | "
                f"{_md_escape(differences)} |"
            )
        lines.append("")
    lines += [
        "## Metric results", "",
        "| Target | Phase | Metric | Unit | Baseline | Candidate | Abs change | "
        "Pct change | Threshold | Mode | Verdict | Reason |",
        "|---|---|---|---|---:|---:|---:|---:|---|---|---|---|",
    ]
    for record in report.get("metrics", []):
        threshold = record["threshold"]
        threshold_text = (
            f"pct>={threshold.get('max_regression_pct')}"
            + (
                f", abs>={threshold['max_absolute_change']}"
                if threshold.get("max_absolute_change") is not None else ""
            )
            + (
                f", max={threshold['max_value']}"
                if threshold.get("max_value") is not None else ""
            )
            + (
                f", min={threshold['min_value']}"
                if threshold.get("min_value") is not None else ""
            )
        )
        lines.append(
            "| `{target}` | `{phase}` | `{metric}` | {unit} | {base} | {cand} | "
            "{change} | {pct} | {threshold} | {mode} | **{verdict}** | {reason} |".format(
                target=_md_escape(record.get("target")),
                phase=_md_escape(record.get("phase")),
                metric=_md_escape(record.get("metric")),
                unit=_md_escape(record.get("unit")),
                base="" if record["baseline"].get("value") is None
                else record["baseline"]["value"],
                cand="" if record["candidate"].get("value") is None
                else record["candidate"]["value"],
                change="" if record.get("absolute_change") is None
                else record["absolute_change"],
                pct="" if record.get("percentage_change") is None
                else record["percentage_change"],
                threshold=_md_escape(threshold_text),
                mode=_md_escape(record.get("comparison_mode")),
                verdict=_md_escape(record.get("verdict")),
                reason=_md_escape(record.get("reason")),
            )
        )
    lines.append("")

    for title, key in (
        ("Added metrics (candidate only)", "added_metrics"),
        ("Removed metrics (baseline only)", "removed_metrics"),
    ):
        items = report.get(key, [])
        lines += [f"## {title}", ""]
        if not items:
            lines.append("- None")
        else:
            for item in items:
                lines.append(
                    f"- `{_md_escape(item['target'])}` / `{_md_escape(item['phase'])}` / "
                    f"`{_md_escape(item['metric'])}`: **{_md_escape(item['verdict'])}** - "
                    f"{_md_escape(item['reason'])}"
                )
        lines.append("")

    lines += ["## Scope findings", ""]
    if not report.get("scope_findings"):
        lines.append("- None")
    else:
        for finding in report["scope_findings"]:
            lines.append(
                f"- `{_md_escape(finding['target'])}` / "
                f"`{_md_escape(finding['phase'])}` "
                f"[{_md_escape(finding['category'])} / "
                f"`{_md_escape(finding['code'])}`]: {_md_escape(finding['reason'])}"
            )
    lines += ["", "## Limitations", ""]
    for note in report.get("limitations", []):
        lines.append(f"- {note}")
    lines.append("")
    return "\n".join(lines)


def run_check(
    baseline_path: Path,
    candidate_path: Path,
    policy_path: Path,
    *,
    policy: Optional[dict] = None,
) -> tuple[dict, int]:
    """Run the check and return (report, exit_code_without_cli_io_handling)."""
    if policy is None:
        policy = load_policy(policy_path)
    baseline_parsed = _parse_report_file(baseline_path, "baseline")
    candidate_parsed = _parse_report_file(candidate_path, "candidate")
    report = compare_reports(baseline_parsed, candidate_parsed, policy)
    if baseline_parsed.get("error_kind") == "io_error" or candidate_parsed.get("error_kind") == "io_error":
        return report, 2
    return report, 1 if report["summary"]["strict_blocking_findings"] else 0


def write_reports(report: dict, output: Path) -> None:
    output.mkdir(parents=True, exist_ok=True)
    (output / "regression_report.json").write_text(render_json(report), encoding="utf-8")
    (output / "regression_report.md").write_text(render_markdown(report), encoding="utf-8")
    (output / "regression_report.csv").write_text(render_csv(report), encoding="utf-8")


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--baseline", type=Path, required=True,
                        help="baseline benchmark JSON report")
    parser.add_argument("--candidate", type=Path, required=True,
                        help="candidate benchmark JSON report")
    parser.add_argument("--policy", type=Path, required=True,
                        help="regression policy JSON file")
    parser.add_argument("--output", type=Path, default=Path("build/performance-regression"),
                        help="output directory for regression_report.{json,md,csv}")
    parser.add_argument("--strict", action="store_true",
                        help="return non-zero when required regressions, invalid evidence, or "
                             "incomparable/missing required evidence are found")
    args = parser.parse_args(argv)
    try:
        policy = load_policy(args.policy)
    except PolicyError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    baseline_parsed = _parse_report_file(args.baseline, "baseline")
    candidate_parsed = _parse_report_file(args.candidate, "candidate")
    if (
        baseline_parsed.get("error_kind") == "io_error"
        or candidate_parsed.get("error_kind") == "io_error"
    ):
        for parsed in (baseline_parsed, candidate_parsed):
            for error in parsed.get("errors", []):
                print(f"ERROR: {error['message']}", file=sys.stderr)
        return 2
    report = compare_reports(baseline_parsed, candidate_parsed, policy)
    try:
        write_reports(report, args.output)
    except OSError as exc:
        print(f"ERROR: cannot write reports: {exc}", file=sys.stderr)
        return 2
    summary = report["summary"]
    print(
        f"Performance regression check: {summary['overall_verdict']} "
        f"({summary['strict_blocking_findings']} strict-blocking finding(s)). "
        f"Reports: {args.output}"
    )
    code = 1 if summary["strict_blocking_findings"] else 0
    return code if args.strict else 0


if __name__ == "__main__":
    raise SystemExit(main())
