#!/usr/bin/env python3
"""Compare two Bharat-OS pack resolver image reports (pack-report.json).

This analyzer is standalone and read-only. It consumes existing pack resolver
image reports produced by ``tools/pack_resolver/image.py`` without duplicating
linker map or ELF parsing, and reports component-level binary and static memory
footprint differences.

All memory figures in pack-report.json are static image measurements and lower
bounds. They are not total runtime RAM consumption, and unmeasured runtime
allocations (such as DMA or heap allocations) are never estimated or coerced to
zero.
"""

import argparse
import json
import sys
from pathlib import Path


SPECIAL_PART_CATEGORIES = {
    "core_kernel": "core_kernel",
    "linker": "linker",
}

TOTAL_MEMORY_KEYS = (
    "kernel_image_bytes",
    "kernel_ram_bytes",
    "cpu_stacks_bytes",
    "programs_started_once_bytes",
    "least_ram_bytes",
)

PROGRAM_METRIC_KEYS = (
    "file_bytes",
    "ram_bytes",
    "user_stack_bytes",
    "kernel_stack_bytes",
    "started_once_ram_bytes",
)

LIMITATIONS = (
    "least_ram_bytes is a static lower-bound estimate (kernel static RAM plus "
    "one instance of each boot program and its configured stacks), not total "
    "actual runtime RAM consumption.",
    "cpu_stacks_bytes is already included in kernel_ram_bytes and is never "
    "added a second time to total RAM.",
    "Runtime heap, DMA buffers, page tables, kernel objects and dynamic "
    "program allocations are not measured here and are never estimated or "
    "treated as zero.",
    "Parsing image reports does not verify a system build, hardware "
    "qualification or safety certification.",
)


class ImageReportError(ValueError):
    """Controlled error for invalid, missing or incomplete image reports."""


def _is_non_negative_int(value):
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def _require_mapping(container, key, context):
    if key not in container:
        raise ImageReportError(f"{context}: missing required field '{key}'")
    value = container[key]
    if not isinstance(value, dict):
        raise ImageReportError(
            f"{context}: field '{key}' must be an object, got {type(value).__name__}"
        )
    return value


def _require_non_empty_str(container, key, context):
    if key not in container:
        raise ImageReportError(f"{context}: missing required field '{key}'")
    value = container[key]
    if not isinstance(value, str) or not value.strip():
        raise ImageReportError(
            f"{context}: field '{key}' must be a non-empty string"
        )
    return value


def _require_non_negative_int(container, key, context):
    if key not in container:
        raise ImageReportError(
            f"{context}: missing required measurement '{key}'"
        )
    value = container[key]
    if value is None:
        raise ImageReportError(
            f"{context}: measurement '{key}' is missing (null)"
        )
    if not _is_non_negative_int(value):
        raise ImageReportError(
            f"{context}: measurement '{key}' must be a non-negative integer, "
            f"got {value!r}"
        )
    return value


def _optional_str(container, key, context):
    if key not in container or container[key] is None:
        return None
    value = container[key]
    if not isinstance(value, str):
        raise ImageReportError(
            f"{context}: field '{key}' must be a string, got {type(value).__name__}"
        )
    return value


def _optional_bool(container, key, context):
    if key not in container or container[key] is None:
        return None
    value = container[key]
    if not isinstance(value, bool):
        raise ImageReportError(
            f"{context}: field '{key}' must be a boolean, got {type(value).__name__}"
        )
    return value


def _optional_non_negative_int(container, key, context):
    if key not in container or container[key] is None:
        return None
    value = container[key]
    if not _is_non_negative_int(value):
        raise ImageReportError(
            f"{context}: field '{key}' must be a non-negative integer, "
            f"got {value!r}"
        )
    return value


def _require_list_of_strings(container, key, context):
    if key not in container:
        raise ImageReportError(f"{context}: missing required field '{key}'")
    value = container[key]
    if not isinstance(value, list) or not all(isinstance(item, str) for item in value):
        raise ImageReportError(
            f"{context}: field '{key}' must be a list of strings"
        )
    return list(value)


def validate_report(raw, label="report"):
    """Validate one parsed pack-report.json dictionary without mutating it."""
    if not isinstance(raw, dict):
        raise ImageReportError(
            f"{label}: top-level JSON value must be an object, got {type(raw).__name__}"
        )

    target = _require_non_empty_str(raw, "target", label)
    pack = _require_non_empty_str(raw, "pack", label)
    product = _require_non_empty_str(raw, "product", label)
    pack_result_sha256 = _require_non_empty_str(raw, "pack_result_sha256", label)

    machine_raw = _require_mapping(raw, "machine", label)
    architecture = _require_non_empty_str(machine_raw, "architecture", f"{label}.machine")
    memory_model = _require_non_empty_str(machine_raw, "memory_model", f"{label}.machine")
    board = _optional_str(machine_raw, "board", f"{label}.machine")
    cpus = _optional_non_negative_int(machine_raw, "cpus", f"{label}.machine")

    simulated_board = _optional_bool(raw, "simulated_board", label)

    inventory_raw = _require_mapping(raw, "inventory", label)
    inventory = {}
    for section, items in sorted(inventory_raw.items()):
        if not isinstance(section, str):
            raise ImageReportError(f"{label}.inventory: section key must be a string")
        if not isinstance(items, list) or not all(isinstance(x, str) for x in items):
            raise ImageReportError(
                f"{label}.inventory.{section}: must be a list of strings"
            )
        inventory[section] = list(items)

    sizes_raw = _require_mapping(raw, "sizes", label)
    sizes = {
        "kernel_file_bytes": _require_non_negative_int(
            sizes_raw, "kernel_file_bytes", f"{label}.sizes"
        ),
        "kernel_ram_bytes": _require_non_negative_int(
            sizes_raw, "kernel_ram_bytes", f"{label}.sizes"
        ),
    }

    part_sizes_raw = _require_mapping(raw, "part_sizes", label)
    if not part_sizes_raw:
        raise ImageReportError(f"{label}.part_sizes: must not be empty")
    part_sizes = {}
    for name, entry in sorted(part_sizes_raw.items()):
        if not isinstance(name, str) or not name.strip():
            raise ImageReportError(f"{label}.part_sizes: component name must be a non-empty string")
        if not isinstance(entry, dict):
            raise ImageReportError(
                f"{label}.part_sizes.{name}: must be an object"
            )
        part_sizes[name] = {
            "file_bytes": _require_non_negative_int(
                entry, "file_bytes", f"{label}.part_sizes.{name}"
            ),
            "ram_bytes": _require_non_negative_int(
                entry, "ram_bytes", f"{label}.part_sizes.{name}"
            ),
        }

    memory_raw = _require_mapping(raw, "memory", label)
    memory_totals = {
        key: _require_non_negative_int(memory_raw, key, f"{label}.memory")
        for key in TOTAL_MEMORY_KEYS
    }

    programs_raw = _require_mapping(memory_raw, "programs", f"{label}.memory")
    programs = {}
    for prog_name, prog_entry in sorted(programs_raw.items()):
        if not isinstance(prog_name, str) or not prog_name.strip():
            raise ImageReportError(
                f"{label}.memory.programs: program name must be a non-empty string"
            )
        if not isinstance(prog_entry, dict):
            raise ImageReportError(
                f"{label}.memory.programs.{prog_name}: must be an object"
            )
        file_bytes = _require_non_negative_int(
            prog_entry, "file_bytes", f"{label}.memory.programs.{prog_name}"
        )
        ram_bytes = _require_non_negative_int(
            prog_entry, "ram_bytes", f"{label}.memory.programs.{prog_name}"
        )
        user_stack_bytes = _require_non_negative_int(
            prog_entry, "user_stack_bytes", f"{label}.memory.programs.{prog_name}"
        )
        kernel_stack_bytes = _require_non_negative_int(
            prog_entry, "kernel_stack_bytes", f"{label}.memory.programs.{prog_name}"
        )
        programs[prog_name] = {
            "file_bytes": file_bytes,
            "ram_bytes": ram_bytes,
            "user_stack_bytes": user_stack_bytes,
            "kernel_stack_bytes": kernel_stack_bytes,
            "started_once_ram_bytes": (
                ram_bytes + user_stack_bytes + kernel_stack_bytes
            ),
        }

    not_measured = {}
    if "not_measured" in memory_raw and memory_raw["not_measured"] is not None:
        if not isinstance(memory_raw["not_measured"], dict):
            raise ImageReportError(
                f"{label}.memory.not_measured: must be an object"
            )
        for nm_key, nm_reason in sorted(memory_raw["not_measured"].items()):
            if not isinstance(nm_key, str) or not isinstance(nm_reason, str):
                raise ImageReportError(
                    f"{label}.memory.not_measured: keys and reasons must be strings"
                )
            not_measured[nm_key] = nm_reason

    size_budget_raw = _require_mapping(raw, "size_budget", label)
    size_budget = {}
    for budget_key, budget_val in sorted(size_budget_raw.items()):
        if not isinstance(budget_key, str):
            raise ImageReportError(f"{label}.size_budget: keys must be strings")
        if not _is_non_negative_int(budget_val):
            raise ImageReportError(
                f"{label}.size_budget.{budget_key}: must be a non-negative integer, "
                f"got {budget_val!r}"
            )
        size_budget[budget_key] = budget_val

    problems = _require_list_of_strings(raw, "problems", label)
    qualification = _require_non_empty_str(raw, "qualification", label)

    validation = {}
    if "validation" in raw and raw["validation"] is not None:
        if not isinstance(raw["validation"], dict):
            raise ImageReportError(f"{label}.validation: must be an object")
        for v_key, v_state in sorted(raw["validation"].items()):
            if not isinstance(v_key, str) or not isinstance(v_state, str):
                raise ImageReportError(
                    f"{label}.validation: keys and states must be strings"
                )
            validation[v_key] = v_state

    acceptance = {}
    if "acceptance" in raw and raw["acceptance"] is not None:
        if not isinstance(raw["acceptance"], dict):
            raise ImageReportError(f"{label}.acceptance: must be an object")
        for a_key, a_entry in sorted(raw["acceptance"].items()):
            if not isinstance(a_key, str) or not isinstance(a_entry, dict):
                raise ImageReportError(
                    f"{label}.acceptance.{a_key}: must be an object"
                )
            result_state = _require_non_empty_str(
                a_entry, "result", f"{label}.acceptance.{a_key}"
            )
            lines = a_entry.get("lines", [])
            if not isinstance(lines, list) or not all(isinstance(x, str) for x in lines):
                raise ImageReportError(
                    f"{label}.acceptance.{a_key}.lines: must be a list of strings"
                )
            acceptance[a_key] = {"lines": list(lines), "result": result_state}

    simulation_status = _optional_str(raw, "simulation_status", label)
    hardware_status = _optional_str(raw, "hardware_status", label)
    safety_certification = _optional_str(raw, "safety_certification", label)

    return {
        "target": target,
        "pack": pack,
        "product": product,
        "pack_result_sha256": pack_result_sha256,
        "simulated_board": simulated_board,
        "machine": {
            "architecture": architecture,
            "memory_model": memory_model,
            "board": board,
            "cpus": cpus,
        },
        "inventory": inventory,
        "sizes": sizes,
        "part_sizes": part_sizes,
        "memory": {
            **memory_totals,
            "programs": programs,
            "not_measured": not_measured,
        },
        "size_budget": size_budget,
        "problems": problems,
        "qualification": qualification,
        "validation": validation,
        "acceptance": acceptance,
        "simulation_status": simulation_status,
        "hardware_status": hardware_status,
        "safety_certification": safety_certification,
    }


def load_report(path, label="report"):
    """Load and validate a pack-report.json file from disk."""
    path = Path(path)
    if not path.exists():
        raise ImageReportError(f"{label}: file does not exist: {path}")
    if not path.is_file():
        raise ImageReportError(f"{label}: path is not a file: {path}")
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise ImageReportError(f"{label}: cannot read file {path}: {exc}") from exc
    except UnicodeDecodeError as exc:
        raise ImageReportError(
            f"{label}: cannot decode file {path} as UTF-8: {exc}"
        ) from exc

    try:
        raw = json.loads(text)
    except json.JSONDecodeError as exc:
        raise ImageReportError(
            f"{label}: malformed JSON in {path}: {exc}"
        ) from exc

    validated = validate_report(raw, label=label)
    validated["report_path"] = str(path)
    return validated


def _delta_metrics(baseline_val, candidate_val):
    delta = candidate_val - baseline_val
    percent = None
    if baseline_val != 0:
        percent = round(delta * 100.0 / baseline_val, 4)
    return {
        "baseline": baseline_val,
        "candidate": candidate_val,
        "delta_bytes": delta,
        "delta_percent": percent,
        "baseline_zero": baseline_val == 0,
    }


def _optional_delta_metrics(baseline_val, candidate_val):
    if baseline_val is None or candidate_val is None:
        return {
            "baseline": baseline_val,
            "candidate": candidate_val,
            "delta_bytes": None,
            "delta_percent": None,
            "baseline_zero": baseline_val == 0 if baseline_val is not None else False,
        }
    return _delta_metrics(baseline_val, candidate_val)


def _check_report_accounting(report, label):
    """Check internal accounting consistency without mutating the report."""
    sizes = report["sizes"]
    part_sizes = report["part_sizes"]
    memory = report["memory"]

    part_file_sum = sum(entry["file_bytes"] for entry in part_sizes.values())
    part_ram_sum = sum(entry["ram_bytes"] for entry in part_sizes.values())
    programs_ram_sum = sum(
        prog["started_once_ram_bytes"] for prog in memory["programs"].values()
    )
    expected_least_ram = memory["kernel_ram_bytes"] + memory["programs_started_once_bytes"]
    double_counted_least_ram = (
        expected_least_ram + memory["cpu_stacks_bytes"]
    )

    inconsistencies = []
    if part_file_sum != sizes["kernel_file_bytes"]:
        inconsistencies.append(
            f"{label}: sum(part_sizes.*.file_bytes)={part_file_sum} does not equal "
            f"sizes.kernel_file_bytes={sizes['kernel_file_bytes']} "
            f"(difference={part_file_sum - sizes['kernel_file_bytes']})"
        )
    if part_ram_sum != sizes["kernel_ram_bytes"]:
        inconsistencies.append(
            f"{label}: sum(part_sizes.*.ram_bytes)={part_ram_sum} does not equal "
            f"sizes.kernel_ram_bytes={sizes['kernel_ram_bytes']} "
            f"(difference={part_ram_sum - sizes['kernel_ram_bytes']})"
        )
    if memory["kernel_image_bytes"] != sizes["kernel_file_bytes"]:
        inconsistencies.append(
            f"{label}: memory.kernel_image_bytes={memory['kernel_image_bytes']} "
            f"does not equal sizes.kernel_file_bytes={sizes['kernel_file_bytes']}"
        )
    if memory["kernel_ram_bytes"] != sizes["kernel_ram_bytes"]:
        inconsistencies.append(
            f"{label}: memory.kernel_ram_bytes={memory['kernel_ram_bytes']} "
            f"does not equal sizes.kernel_ram_bytes={sizes['kernel_ram_bytes']}"
        )
    if memory["cpu_stacks_bytes"] > memory["kernel_ram_bytes"]:
        inconsistencies.append(
            f"{label}: memory.cpu_stacks_bytes={memory['cpu_stacks_bytes']} "
            f"exceeds memory.kernel_ram_bytes={memory['kernel_ram_bytes']}"
        )
    if programs_ram_sum != memory["programs_started_once_bytes"]:
        inconsistencies.append(
            f"{label}: sum(programs started_once_ram_bytes)={programs_ram_sum} "
            f"does not equal memory.programs_started_once_bytes="
            f"{memory['programs_started_once_bytes']}"
        )

    cpu_stack_double_counted = False
    if memory["least_ram_bytes"] != expected_least_ram:
        if (
            memory["cpu_stacks_bytes"] > 0
            and memory["least_ram_bytes"] == double_counted_least_ram
        ):
            cpu_stack_double_counted = True
            inconsistencies.append(
                f"{label}: memory.least_ram_bytes={memory['least_ram_bytes']} "
                f"appears to double-count cpu_stacks_bytes={memory['cpu_stacks_bytes']} "
                f"(expected kernel_ram_bytes + programs_started_once_bytes = "
                f"{expected_least_ram})"
            )
        else:
            inconsistencies.append(
                f"{label}: memory.least_ram_bytes={memory['least_ram_bytes']} "
                f"does not equal kernel_ram_bytes + programs_started_once_bytes = "
                f"{expected_least_ram}"
            )

    return {
        "consistent": not inconsistencies,
        "part_file_sum_bytes": part_file_sum,
        "reported_kernel_file_bytes": sizes["kernel_file_bytes"],
        "part_ram_sum_bytes": part_ram_sum,
        "reported_kernel_ram_bytes": sizes["kernel_ram_bytes"],
        "programs_started_once_sum_bytes": programs_ram_sum,
        "reported_programs_started_once_bytes": memory["programs_started_once_bytes"],
        "expected_least_ram_bytes": expected_least_ram,
        "reported_least_ram_bytes": memory["least_ram_bytes"],
        "cpu_stacks_included_in_kernel_ram": (
            memory["cpu_stacks_bytes"] <= memory["kernel_ram_bytes"]
            and not cpu_stack_double_counted
        ),
        "cpu_stack_double_counted": cpu_stack_double_counted,
        "inconsistencies": inconsistencies,
    }


def _assess_qualification(report, label):
    """Assess qualification evidence honestly without overclaiming."""
    qual = report["qualification"]
    problems = report["problems"]
    validation = report["validation"]
    acceptance = report["acceptance"]

    non_pass_validation = {
        k: v for k, v in sorted(validation.items()) if v != "PASS"
    }
    non_pass_acceptance = {
        k: v["result"]
        for k, v in sorted(acceptance.items())
        if v["result"] != "PASS"
    }

    evidence_incomplete = (
        qual in ("NOT_RUN", "FAILED")
        or bool(problems)
        or bool(non_pass_validation)
        or bool(non_pass_acceptance)
    )

    warnings = []
    if qual == "NOT_RUN":
        warnings.append(
            f"{label}: qualification is NOT_RUN; image has not passed smoke or "
            "qualification checks"
        )
    elif qual == "FAILED":
        warnings.append(
            f"{label}: qualification is FAILED; image failed pack or smoke checks"
        )
    elif qual == "PASSED_IN_SIMULATION":
        if problems or non_pass_validation or non_pass_acceptance:
            warnings.append(
                f"{label}: qualification reports PASSED_IN_SIMULATION but "
                "problems or non-PASS validation/acceptance checks are present; "
                "cannot treat as qualified"
            )
    elif qual == "PASSED_IN_HARDWARE":
        if problems or non_pass_validation or non_pass_acceptance:
            warnings.append(
                f"{label}: qualification reports PASSED_IN_HARDWARE but "
                "problems or non-PASS validation/acceptance checks are present; "
                "cannot treat as qualified"
            )
    else:
        warnings.append(
            f"{label}: unrecognized qualification state {qual!r}; cannot treat as qualified"
        )

    if problems:
        warnings.append(
            f"{label}: report contains {len(problems)} problem(s)"
        )
    if non_pass_validation:
        warnings.append(
            f"{label}: non-PASS validation checks: "
            + ", ".join(f"{k}={v}" for k, v in non_pass_validation.items())
        )
    if non_pass_acceptance:
        warnings.append(
            f"{label}: non-PASS acceptance checks: "
            + ", ".join(f"{k}={v}" for k, v in non_pass_acceptance.items())
        )

    qualified_in_simulation = (
        qual == "PASSED_IN_SIMULATION" and not evidence_incomplete
    )
    qualified_in_hardware = (
        qual == "PASSED_IN_HARDWARE" and not evidence_incomplete
    )

    return {
        "qualification": qual,
        "simulated_board": report["simulated_board"],
        "simulation_status": report["simulation_status"],
        "hardware_status": report["hardware_status"],
        "safety_certification": report["safety_certification"],
        "problem_count": len(problems),
        "problems": list(problems),
        "validation": dict(validation),
        "acceptance_results": {
            k: v["result"] for k, v in sorted(acceptance.items())
        },
        "non_pass_validation": non_pass_validation,
        "non_pass_acceptance": non_pass_acceptance,
        "qualified_in_simulation": qualified_in_simulation,
        "qualified_in_hardware": qualified_in_hardware,
        "evidence_complete": not evidence_incomplete,
        "warnings": warnings,
    }


def _compare_compatibility(baseline, candidate):
    """Compare identity and machine configuration between two reports."""
    base_m = baseline["machine"]
    cand_m = candidate["machine"]

    checks = {
        "architecture_match": base_m["architecture"] == cand_m["architecture"],
        "target_match": baseline["target"] == candidate["target"],
        "product_match": baseline["product"] == candidate["product"],
        "pack_match": baseline["pack"] == candidate["pack"],
        "memory_model_match": base_m["memory_model"] == cand_m["memory_model"],
        "board_match": base_m["board"] == cand_m["board"],
        "cpus_match": base_m["cpus"] == cand_m["cpus"],
        "simulated_board_match": (
            baseline["simulated_board"] == candidate["simulated_board"]
        ),
    }
    pack_hash_match = (
        baseline["pack_result_sha256"] == candidate["pack_result_sha256"]
    )

    differences = []
    warnings = []
    if not checks["architecture_match"]:
        differences.append(
            f"architecture: {base_m['architecture']} -> {cand_m['architecture']}"
        )
        warnings.append(
            f"architecture mismatch ({base_m['architecture']} vs "
            f"{cand_m['architecture']}): cross-architecture differences are "
            "descriptive only and are not proven optimization improvements"
        )
    if not checks["target_match"]:
        differences.append(
            f"target: {baseline['target']} -> {candidate['target']}"
        )
    if not checks["product_match"]:
        differences.append(
            f"product: {baseline['product']} -> {candidate['product']}"
        )
    if not checks["pack_match"]:
        differences.append(
            f"pack: {baseline['pack']} -> {candidate['pack']}"
        )
    if not checks["memory_model_match"]:
        differences.append(
            f"memory_model: {base_m['memory_model']} -> {cand_m['memory_model']}"
        )
        warnings.append(
            f"memory protection model mismatch ({base_m['memory_model']} vs "
            f"{cand_m['memory_model']}): comparison is descriptive only and "
            "non-equivalent"
        )
    if not checks["board_match"]:
        differences.append(
            f"board: {base_m['board']} -> {cand_m['board']}"
        )
    if not checks["cpus_match"]:
        differences.append(
            f"cpus: {base_m['cpus']} -> {cand_m['cpus']}"
        )
    if not checks["simulated_board_match"]:
        differences.append(
            f"simulated_board: {baseline['simulated_board']} -> "
            f"{candidate['simulated_board']}"
        )

    equivalent = all(checks.values())
    if not equivalent and not warnings:
        warnings.append(
            "non-equivalent build configuration comparison ("
            + "; ".join(differences)
            + "): differences are descriptive only"
        )

    return {
        **checks,
        "pack_hash_match": pack_hash_match,
        "equivalent_comparison": equivalent,
        "comparison_scope": (
            "equivalent_configuration"
            if equivalent
            else "descriptive_only_not_equivalent"
        ),
        "differences": differences,
        "warnings": warnings,
    }


def _compare_components(baseline, candidate, top):
    base_parts = baseline["part_sizes"]
    cand_parts = candidate["part_sizes"]
    all_names = sorted(set(base_parts) | set(cand_parts))

    components = []
    added = []
    removed = []

    for name in all_names:
        in_base = name in base_parts
        in_cand = name in cand_parts
        base_entry = base_parts.get(name)
        cand_entry = cand_parts.get(name)

        base_file = base_entry["file_bytes"] if in_base else None
        cand_file = cand_entry["file_bytes"] if in_cand else None
        base_ram = base_entry["ram_bytes"] if in_base else None
        cand_ram = cand_entry["ram_bytes"] if in_cand else None

        if in_base and in_cand:
            status = "matched"
            file_delta = cand_file - base_file
            ram_delta = cand_ram - base_ram
            file_pct = (
                round(file_delta * 100.0 / base_file, 4) if base_file != 0 else None
            )
            ram_pct = (
                round(ram_delta * 100.0 / base_ram, 4) if base_ram != 0 else None
            )
        elif in_cand:
            status = "added"
            file_delta = cand_file
            ram_delta = cand_ram
            file_pct = None
            ram_pct = None
        else:
            status = "removed"
            file_delta = -base_file
            ram_delta = -base_ram
            file_pct = -100.0 if base_file != 0 else None
            ram_pct = -100.0 if base_ram != 0 else None

        item = {
            "name": name,
            "category": SPECIAL_PART_CATEGORIES.get(name, "component"),
            "status": status,
            "baseline_file_bytes": base_file,
            "candidate_file_bytes": cand_file,
            "file_delta_bytes": file_delta,
            "file_delta_percent": file_pct,
            "baseline_ram_bytes": base_ram,
            "candidate_ram_bytes": cand_ram,
            "ram_delta_bytes": ram_delta,
            "ram_delta_percent": ram_pct,
        }
        components.append(item)
        if status == "added":
            added.append(item)
        elif status == "removed":
            removed.append(item)

    largest_file_increases = sorted(
        (c for c in components if c["file_delta_bytes"] > 0),
        key=lambda c: (-c["file_delta_bytes"], c["name"]),
    )[:top]
    largest_file_reductions = sorted(
        (c for c in components if c["file_delta_bytes"] < 0),
        key=lambda c: (c["file_delta_bytes"], c["name"]),
    )[:top]
    largest_ram_increases = sorted(
        (c for c in components if c["ram_delta_bytes"] > 0),
        key=lambda c: (-c["ram_delta_bytes"], c["name"]),
    )[:top]
    largest_ram_reductions = sorted(
        (c for c in components if c["ram_delta_bytes"] < 0),
        key=lambda c: (c["ram_delta_bytes"], c["name"]),
    )[:top]

    return {
        "components": components,
        "added_components": added,
        "removed_components": removed,
        "largest_file_increases": largest_file_increases,
        "largest_file_reductions": largest_file_reductions,
        "largest_ram_increases": largest_ram_increases,
        "largest_ram_reductions": largest_ram_reductions,
    }


def _compare_programs(baseline, candidate):
    base_progs = baseline["memory"]["programs"]
    cand_progs = candidate["memory"]["programs"]
    all_names = sorted(set(base_progs) | set(cand_progs))

    programs = []
    added = []
    removed = []
    changed = []

    for name in all_names:
        in_base = name in base_progs
        in_cand = name in cand_progs
        base_entry = base_progs.get(name)
        cand_entry = cand_progs.get(name)

        if in_base and in_cand:
            status = "matched"
            metrics = {
                key: _delta_metrics(base_entry[key], cand_entry[key])
                for key in PROGRAM_METRIC_KEYS
            }
            is_changed = any(
                metrics[key]["delta_bytes"] != 0 for key in PROGRAM_METRIC_KEYS
            )
        elif in_cand:
            status = "added"
            metrics = {
                key: {
                    "baseline": None,
                    "candidate": cand_entry[key],
                    "delta_bytes": cand_entry[key],
                    "delta_percent": None,
                    "baseline_zero": False,
                }
                for key in PROGRAM_METRIC_KEYS
            }
            is_changed = True
        else:
            status = "removed"
            metrics = {
                key: {
                    "baseline": base_entry[key],
                    "candidate": None,
                    "delta_bytes": -base_entry[key],
                    "delta_percent": -100.0 if base_entry[key] != 0 else None,
                    "baseline_zero": base_entry[key] == 0,
                }
                for key in PROGRAM_METRIC_KEYS
            }
            is_changed = True

        entry = {
            "name": name,
            "status": status,
            "changed": is_changed,
            "metrics": metrics,
        }
        programs.append(entry)
        if status == "added":
            added.append(entry)
        elif status == "removed":
            removed.append(entry)
        elif is_changed:
            changed.append(entry)

    return {
        "programs": programs,
        "added_programs": added,
        "removed_programs": removed,
        "changed_programs": changed,
    }


def _compare_budgets(baseline, candidate):
    base_budget = baseline["size_budget"]
    cand_budget = candidate["size_budget"]
    all_keys = sorted(set(base_budget) | set(cand_budget))
    entries = {}
    changed = False
    for key in all_keys:
        base_val = base_budget.get(key)
        cand_val = cand_budget.get(key)
        delta_kib = (
            cand_val - base_val
            if base_val is not None and cand_val is not None
            else None
        )
        if base_val != cand_val:
            changed = True
        entries[key] = {
            "baseline_kib": base_val,
            "candidate_kib": cand_val,
            "delta_kib": delta_kib,
        }
    return {
        "changed": changed,
        "budgets": entries,
    }


def _evaluate_thresholds(
    totals,
    component_list,
    max_kernel_file_growth=None,
    max_kernel_ram_growth=None,
    max_least_ram_growth=None,
    max_component_growth=None,
):
    kernel_file_growth = totals["kernel_image_bytes"]["delta_bytes"]
    kernel_ram_growth = totals["kernel_ram_bytes"]["delta_bytes"]
    least_ram_growth = totals["least_ram_bytes"]["delta_bytes"]

    kernel_file_exceeded = (
        max_kernel_file_growth is not None
        and kernel_file_growth > max_kernel_file_growth
    )
    kernel_ram_exceeded = (
        max_kernel_ram_growth is not None
        and kernel_ram_growth > max_kernel_ram_growth
    )
    least_ram_exceeded = (
        max_least_ram_growth is not None
        and least_ram_growth > max_least_ram_growth
    )

    exceeding_components = []
    if max_component_growth is not None:
        for comp in component_list:
            file_over = comp["file_delta_bytes"] > max_component_growth
            ram_over = comp["ram_delta_bytes"] > max_component_growth
            if file_over or ram_over:
                exceeding_components.append(
                    {
                        "name": comp["name"],
                        "category": comp["category"],
                        "status": comp["status"],
                        "file_delta_bytes": comp["file_delta_bytes"],
                        "ram_delta_bytes": comp["ram_delta_bytes"],
                        "file_exceeded": file_over,
                        "ram_exceeded": ram_over,
                    }
                )
        exceeding_components.sort(
            key=lambda c: (
                -max(c["file_delta_bytes"], c["ram_delta_bytes"]),
                c["name"],
            )
        )

    component_exceeded = bool(exceeding_components)
    exceeded_thresholds = []
    if kernel_file_exceeded:
        exceeded_thresholds.append("max_kernel_file_growth")
    if kernel_ram_exceeded:
        exceeded_thresholds.append("max_kernel_ram_growth")
    if least_ram_exceeded:
        exceeded_thresholds.append("max_least_ram_growth")
    if component_exceeded:
        exceeded_thresholds.append("max_component_growth")

    configured = any(
        limit is not None
        for limit in (
            max_kernel_file_growth,
            max_kernel_ram_growth,
            max_least_ram_growth,
            max_component_growth,
        )
    )

    return {
        "configured": configured,
        "max_kernel_file_growth_bytes": max_kernel_file_growth,
        "max_kernel_ram_growth_bytes": max_kernel_ram_growth,
        "max_least_ram_growth_bytes": max_least_ram_growth,
        "max_component_growth_bytes": max_component_growth,
        "observed_kernel_file_growth_bytes": kernel_file_growth,
        "observed_kernel_ram_growth_bytes": kernel_ram_growth,
        "observed_least_ram_growth_bytes": least_ram_growth,
        "kernel_file_exceeded": kernel_file_exceeded,
        "kernel_ram_exceeded": kernel_ram_exceeded,
        "least_ram_exceeded": least_ram_exceeded,
        "component_exceeded": component_exceeded,
        "exceeding_components": exceeding_components,
        "exceeded_thresholds": exceeded_thresholds,
        "exceeded": bool(exceeded_thresholds),
    }


def _report_summary_header(report):
    return {
        "report_path": report.get("report_path"),
        "target": report["target"],
        "pack": report["pack"],
        "product": report["product"],
        "pack_result_sha256": report["pack_result_sha256"],
        "simulated_board": report["simulated_board"],
        "machine": dict(report["machine"]),
        "qualification": report["qualification"],
    }


def compare_reports(
    baseline_path,
    candidate_path,
    top=10,
    max_kernel_file_growth=None,
    max_kernel_ram_growth=None,
    max_least_ram_growth=None,
    max_component_growth=None,
):
    """Load and compare two pack-report.json files, returning deterministic data."""
    baseline = load_report(baseline_path, label="baseline")
    candidate = load_report(candidate_path, label="candidate")
    return compare_report_dicts(
        baseline,
        candidate,
        top=top,
        max_kernel_file_growth=max_kernel_file_growth,
        max_kernel_ram_growth=max_kernel_ram_growth,
        max_least_ram_growth=max_least_ram_growth,
        max_component_growth=max_component_growth,
    )


def compare_report_dicts(
    baseline_raw,
    candidate_raw,
    top=10,
    max_kernel_file_growth=None,
    max_kernel_ram_growth=None,
    max_least_ram_growth=None,
    max_component_growth=None,
):
    """Validate and compare two already-parsed pack-report.json dictionaries."""
    baseline = (
        baseline_raw
        if "report_path" in baseline_raw
        else validate_report(baseline_raw, label="baseline")
    )
    candidate = (
        candidate_raw
        if "report_path" in candidate_raw
        else validate_report(candidate_raw, label="candidate")
    )

    compatibility = _compare_compatibility(baseline, candidate)
    base_accounting = _check_report_accounting(baseline, "baseline")
    cand_accounting = _check_report_accounting(candidate, "candidate")
    base_qual = _assess_qualification(baseline, "baseline")
    cand_qual = _assess_qualification(candidate, "candidate")

    totals = {
        key: _delta_metrics(baseline["memory"][key], candidate["memory"][key])
        for key in TOTAL_MEMORY_KEYS
    }
    kernel_sizes_comparison = {
        "kernel_file_bytes": _delta_metrics(
            baseline["sizes"]["kernel_file_bytes"],
            candidate["sizes"]["kernel_file_bytes"],
        ),
        "kernel_ram_bytes": _delta_metrics(
            baseline["sizes"]["kernel_ram_bytes"],
            candidate["sizes"]["kernel_ram_bytes"],
        ),
    }

    component_result = _compare_components(baseline, candidate, top=top)
    program_result = _compare_programs(baseline, candidate)
    budget_result = _compare_budgets(baseline, candidate)

    thresholds = _evaluate_thresholds(
        totals=totals,
        component_list=component_result["components"],
        max_kernel_file_growth=max_kernel_file_growth,
        max_kernel_ram_growth=max_kernel_ram_growth,
        max_least_ram_growth=max_least_ram_growth,
        max_component_growth=max_component_growth,
    )

    incomplete_measurement_warnings = []
    if baseline["memory"]["not_measured"]:
        incomplete_measurement_warnings.append(
            "baseline unmeasured runtime memory categories: "
            + ", ".join(sorted(baseline["memory"]["not_measured"]))
        )
    else:
        incomplete_measurement_warnings.append(
            "baseline report omits memory.not_measured; runtime heap and DMA "
            "allocations remain unmeasured"
        )
    if candidate["memory"]["not_measured"]:
        incomplete_measurement_warnings.append(
            "candidate unmeasured runtime memory categories: "
            + ", ".join(sorted(candidate["memory"]["not_measured"]))
        )
    else:
        incomplete_measurement_warnings.append(
            "candidate report omits memory.not_measured; runtime heap and DMA "
            "allocations remain unmeasured"
        )

    warnings = []
    warnings.extend(compatibility["warnings"])
    warnings.extend(base_accounting["inconsistencies"])
    warnings.extend(cand_accounting["inconsistencies"])
    warnings.extend(base_qual["warnings"])
    warnings.extend(cand_qual["warnings"])

    qualification_comparison = {
        "baseline": base_qual,
        "candidate": cand_qual,
        "qualification_changed": (
            base_qual["qualification"] != cand_qual["qualification"]
        ),
        "simulation_status_changed": (
            base_qual["simulation_status"] != cand_qual["simulation_status"]
        ),
        "hardware_status_changed": (
            base_qual["hardware_status"] != cand_qual["hardware_status"]
        ),
        "problems_added": sorted(
            set(candidate["problems"]) - set(baseline["problems"])
        ),
        "problems_resolved": sorted(
            set(baseline["problems"]) - set(candidate["problems"])
        ),
    }

    return {
        "tool": "image_footprint_compare",
        "baseline": _report_summary_header(baseline),
        "candidate": _report_summary_header(candidate),
        "compatibility": compatibility,
        "kernel_sizes": kernel_sizes_comparison,
        "totals": totals,
        "not_measured": {
            "baseline": dict(baseline["memory"]["not_measured"]),
            "candidate": dict(candidate["memory"]["not_measured"]),
        },
        "accounting": {
            "baseline": base_accounting,
            "candidate": cand_accounting,
            "all_consistent": (
                base_accounting["consistent"] and cand_accounting["consistent"]
            ),
        },
        "components": component_result["components"],
        "added_components": component_result["added_components"],
        "removed_components": component_result["removed_components"],
        "largest_file_increases": component_result["largest_file_increases"],
        "largest_file_reductions": component_result["largest_file_reductions"],
        "largest_ram_increases": component_result["largest_ram_increases"],
        "largest_ram_reductions": component_result["largest_ram_reductions"],
        "programs": program_result["programs"],
        "added_programs": program_result["added_programs"],
        "removed_programs": program_result["removed_programs"],
        "changed_programs": program_result["changed_programs"],
        "size_budget": budget_result,
        "qualification": qualification_comparison,
        "thresholds": thresholds,
        "incomplete_measurement_warnings": incomplete_measurement_warnings,
        "warnings": warnings,
        "limitations": list(LIMITATIONS),
    }


def _format_signed(value):
    if value is None:
        return "n/a"
    return f"+{value}" if value > 0 else str(value)


def _format_percent(value):
    if value is None:
        return "n/a (baseline is zero)"
    return f"{value:+.2f}%" if value != 0 else "0.00%"


def _format_component_line(item, metric):
    if metric == "file":
        base_val = item["baseline_file_bytes"]
        cand_val = item["candidate_file_bytes"]
        delta = item["file_delta_bytes"]
        pct = item["file_delta_percent"]
    else:
        base_val = item["baseline_ram_bytes"]
        cand_val = item["candidate_ram_bytes"]
        delta = item["ram_delta_bytes"]
        pct = item["ram_delta_percent"]
    base_str = "absent" if base_val is None else str(base_val)
    cand_str = "absent" if cand_val is None else str(cand_val)
    return (
        f"  {item['name']} [{item['category']}, {item['status']}]: "
        f"baseline={base_str} candidate={cand_str} "
        f"delta={_format_signed(delta)} bytes ({_format_percent(pct)})"
    )


def format_comparison_text(result):
    """Render a deterministic human-readable report."""
    base = result["baseline"]
    cand = result["candidate"]
    compat = result["compatibility"]

    lines = [
        "Image Footprint Comparison",
        f"Baseline:  {base['target']} | pack={base['pack']} | "
        f"arch={base['machine']['architecture']} | "
        f"memory_model={base['machine']['memory_model']} | "
        f"board={base['machine']['board'] or 'unspecified'}",
        f"Candidate: {cand['target']} | pack={cand['pack']} | "
        f"arch={cand['machine']['architecture']} | "
        f"memory_model={cand['machine']['memory_model']} | "
        f"board={cand['machine']['board'] or 'unspecified'}",
        f"Comparison scope: {compat['comparison_scope']}",
        f"Pack hash match: {'yes' if compat['pack_hash_match'] else 'no (informational)'}",
    ]
    if not compat["equivalent_comparison"]:
        lines.append(
            "WARNING: Non-equivalent configuration comparison "
            f"({'; '.join(compat['differences'])}). "
            "Differences are descriptive only and do not establish an optimization improvement."
        )

    lines += [
        "",
        "Total Footprint (static image & lower-bound RAM):",
        f"  {'Metric':<30}  {'Baseline':>12}  {'Candidate':>12}  {'Delta':>12}  {'Delta %':>22}",
    ]
    for key in TOTAL_MEMORY_KEYS:
        m = result["totals"][key]
        lines.append(
            f"  {key:<30}  {m['baseline']:>12}  {m['candidate']:>12}  "
            f"{_format_signed(m['delta_bytes']):>12}  "
            f"{_format_percent(m['delta_percent']):>22}"
        )

    lines.append("")
    lines.append("Largest Kernel Component File Increases:")
    if result["largest_file_increases"]:
        for item in result["largest_file_increases"]:
            lines.append(_format_component_line(item, "file"))
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Largest Kernel Component File Reductions:")
    if result["largest_file_reductions"]:
        for item in result["largest_file_reductions"]:
            lines.append(_format_component_line(item, "file"))
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Largest Kernel Component Static RAM Increases:")
    if result["largest_ram_increases"]:
        for item in result["largest_ram_increases"]:
            lines.append(_format_component_line(item, "ram"))
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Largest Kernel Component Static RAM Reductions:")
    if result["largest_ram_reductions"]:
        for item in result["largest_ram_reductions"]:
            lines.append(_format_component_line(item, "ram"))
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Added Kernel Components:")
    if result["added_components"]:
        for item in result["added_components"]:
            lines.append(
                f"  + {item['name']} [{item['category']}]: "
                f"file={item['candidate_file_bytes']} bytes, "
                f"ram={item['candidate_ram_bytes']} bytes"
            )
    else:
        lines.append("  (none)")

    lines.append("Removed Kernel Components:")
    if result["removed_components"]:
        for item in result["removed_components"]:
            lines.append(
                f"  - {item['name']} [{item['category']}]: "
                f"file={item['baseline_file_bytes']} bytes, "
                f"ram={item['baseline_ram_bytes']} bytes"
            )
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Program Footprint Changes:")
    prog_events = (
        result["added_programs"]
        + result["removed_programs"]
        + result["changed_programs"]
    )
    if prog_events:
        for prog in sorted(prog_events, key=lambda p: p["name"]):
            m = prog["metrics"]
            lines.append(
                f"  {prog['name']} ({prog['status']}): "
                f"file={_format_signed(m['file_bytes']['delta_bytes'])} B, "
                f"ram={_format_signed(m['ram_bytes']['delta_bytes'])} B, "
                f"user_stack={_format_signed(m['user_stack_bytes']['delta_bytes'])} B, "
                f"kernel_stack={_format_signed(m['kernel_stack_bytes']['delta_bytes'])} B, "
                f"started_once_ram={_format_signed(m['started_once_ram_bytes']['delta_bytes'])} B"
            )
    else:
        lines.append("  (no program footprint changes)")

    lines.append("")
    lines.append("Resource Budget Differences (KiB):")
    if result["size_budget"]["budgets"]:
        for bkey, bval in result["size_budget"]["budgets"].items():
            lines.append(
                f"  {bkey}: baseline={bval['baseline_kib']} KiB, "
                f"candidate={bval['candidate_kib']} KiB, "
                f"delta={_format_signed(bval['delta_kib'])} KiB"
            )
    else:
        lines.append("  (none)")

    qual = result["qualification"]
    lines += [
        "",
        "Qualification Evidence:",
        f"  Baseline:  qualification={qual['baseline']['qualification']} "
        f"(sim={qual['baseline']['simulation_status']}, "
        f"hw={qual['baseline']['hardware_status']}, "
        f"safety={qual['baseline']['safety_certification']}, "
        f"problems={qual['baseline']['problem_count']})",
        f"  Candidate: qualification={qual['candidate']['qualification']} "
        f"(sim={qual['candidate']['simulation_status']}, "
        f"hw={qual['candidate']['hardware_status']}, "
        f"safety={qual['candidate']['safety_certification']}, "
        f"problems={qual['candidate']['problem_count']})",
    ]

    thresholds = result["thresholds"]
    lines.append("")
    lines.append("Regression Thresholds:")
    if not thresholds["configured"]:
        lines.append("  (none configured)")
    else:
        if thresholds["max_kernel_file_growth_bytes"] is not None:
            status = "EXCEEDED" if thresholds["kernel_file_exceeded"] else "OK"
            lines.append(
                f"  max_kernel_file_growth: limit={thresholds['max_kernel_file_growth_bytes']} B, "
                f"observed={_format_signed(thresholds['observed_kernel_file_growth_bytes'])} B -> {status}"
            )
        if thresholds["max_kernel_ram_growth_bytes"] is not None:
            status = "EXCEEDED" if thresholds["kernel_ram_exceeded"] else "OK"
            lines.append(
                f"  max_kernel_ram_growth: limit={thresholds['max_kernel_ram_growth_bytes']} B, "
                f"observed={_format_signed(thresholds['observed_kernel_ram_growth_bytes'])} B -> {status}"
            )
        if thresholds["max_least_ram_growth_bytes"] is not None:
            status = "EXCEEDED" if thresholds["least_ram_exceeded"] else "OK"
            lines.append(
                f"  max_least_ram_growth: limit={thresholds['max_least_ram_growth_bytes']} B, "
                f"observed={_format_signed(thresholds['observed_least_ram_growth_bytes'])} B -> {status}"
            )
        if thresholds["max_component_growth_bytes"] is not None:
            status = "EXCEEDED" if thresholds["component_exceeded"] else "OK"
            lines.append(
                f"  max_component_growth: limit={thresholds['max_component_growth_bytes']} B, "
                f"exceeding={len(thresholds['exceeding_components'])} -> {status}"
            )
            for comp in thresholds["exceeding_components"]:
                lines.append(
                    f"    - {comp['name']}: file_delta={_format_signed(comp['file_delta_bytes'])} B, "
                    f"ram_delta={_format_signed(comp['ram_delta_bytes'])} B"
                )
        lines.append(
            "  Result: "
            + ("THRESHOLD EXCEEDED" if thresholds["exceeded"] else "OK")
        )

    lines.append("")
    lines.append("Incomplete Measurement Warnings:")
    for warning in result["incomplete_measurement_warnings"]:
        lines.append(f"  - {warning}")

    if result["warnings"]:
        lines.append("")
        lines.append("Warnings:")
        for warning in result["warnings"]:
            lines.append(f"  - {warning}")

    lines.append("")
    lines.append("Measurement Limitations:")
    for limitation in result["limitations"]:
        lines.append(f"  - {limitation}")

    return "\n".join(lines)


def _non_negative_int(value):
    try:
        number = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"not an integer: {value}") from exc
    if number < 0:
        raise argparse.ArgumentTypeError("must be zero or greater")
    return number


def build_parser():
    parser = argparse.ArgumentParser(
        prog="image_footprint_compare.py",
        description=(
            "Compare two Bharat-OS pack resolver image reports (pack-report.json) "
            "and report component-level binary and static memory footprint differences. "
            "Read-only: never modifies reports or triggers builds."
        ),
        epilog=(
            "Exit codes: 0 = analysis completed and configured limits satisfied; "
            "1 = regression threshold exceeded; "
            "2 = invalid, missing or incomplete input evidence."
        ),
    )
    parser.add_argument(
        "baseline",
        type=Path,
        help="path to baseline pack-report.json",
    )
    parser.add_argument(
        "candidate",
        type=Path,
        help="path to candidate pack-report.json",
    )
    parser.add_argument(
        "--format",
        dest="output_format",
        choices=("text", "json"),
        default="text",
        help="output format (default: text)",
    )
    parser.add_argument(
        "--top",
        type=_non_negative_int,
        default=10,
        metavar="N",
        help="maximum number of entries in ranked increase/reduction lists (default: 10)",
    )
    parser.add_argument(
        "--max-kernel-file-growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help="exit with code 1 if kernel image file size grows by more than BYTES",
    )
    parser.add_argument(
        "--max-kernel-ram-growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help="exit with code 1 if kernel static RAM grows by more than BYTES",
    )
    parser.add_argument(
        "--max-least-ram-growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help="exit with code 1 if minimum reported RAM (least_ram_bytes) grows by more than BYTES",
    )
    parser.add_argument(
        "--max-component-growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help=(
            "exit with code 1 if any individual kernel component grows by more "
            "than BYTES in file_bytes or ram_bytes"
        ),
    )
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        result = compare_reports(
            args.baseline,
            args.candidate,
            top=args.top,
            max_kernel_file_growth=args.max_kernel_file_growth,
            max_kernel_ram_growth=args.max_kernel_ram_growth,
            max_least_ram_growth=args.max_least_ram_growth,
            max_component_growth=args.max_component_growth,
        )
    except ImageReportError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.output_format == "json":
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print(format_comparison_text(result))

    return 1 if result["thresholds"]["exceeded"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
