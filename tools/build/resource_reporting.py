"""Deterministic product resource summaries from canonical build evidence."""

from __future__ import annotations

import hashlib
import json
import re
from pathlib import Path
from typing import Any

from tools.build.boot_image_layout import validate_run_manifest_boot_image


class ResourceReportError(ValueError):
    """Raised when a canonical resource report cannot be produced safely."""


def _is_count(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def _read_json(path: Path, label: str) -> dict[str, Any]:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise ResourceReportError(f"Cannot read {label} {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise ResourceReportError(f"{label} must contain a JSON object")
    return value


def _parse_capacity(value: Any) -> int | None:
    if isinstance(value, int) and not isinstance(value, bool):
        return value if value >= 0 else None
    if not isinstance(value, str):
        return None
    match = re.fullmatch(r"\s*(\d+)\s*([KMG]?)\s*", value, re.IGNORECASE)
    if not match:
        return None
    multiplier = {"": 1, "K": 1024, "M": 1024**2, "G": 1024**3}[
        match.group(2).upper()
    ]
    return int(match.group(1)) * multiplier


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def _artifact_identity(measurement: dict[str, Any]) -> dict[str, Any]:
    artifact = measurement.get("artifact")
    expected_hash = measurement.get("sha256")
    expected_size = measurement.get("packaged_file_bytes")
    identity: dict[str, Any] = {
        "name": Path(artifact).name if isinstance(artifact, str) else None,
        "sha256": expected_hash if isinstance(expected_hash, str) else None,
        "size_bytes": expected_size if isinstance(expected_size, int) else None,
        "status": "BLOCKED",
    }
    if not isinstance(artifact, str) or not isinstance(expected_hash, str):
        identity["reason"] = "ELF artifact path or recorded SHA-256 is missing"
        return identity
    path = Path(artifact)
    if not path.is_file():
        identity["reason"] = "Measured ELF artifact is missing"
        return identity
    actual_hash = _sha256(path)
    actual_size = path.stat().st_size
    if actual_hash != expected_hash or (
        isinstance(expected_size, int) and actual_size != expected_size
    ):
        identity["reason"] = "Measured ELF artifact is stale or no longer matches its report"
        identity["actual_sha256"] = actual_hash
        identity["actual_size_bytes"] = actual_size
        return identity
    identity["status"] = "PASS"
    return identity


def _unqualified_boot_artifact(manifest: dict[str, Any]) -> dict[str, Any]:
    artifacts = manifest.get("artifacts")
    path_value = artifacts.get("init_module") if isinstance(artifacts, dict) else None
    result: dict[str, Any] = {
        "status": "NOT_CONFIGURED",
        "target": manifest.get("target_name"),
        "artifact_name": None,
        "artifact_size_bytes": None,
        "aligned_artifact_bytes": None,
        "slot_capacity_bytes": None,
        "remaining_headroom_bytes": None,
        "artifact_sha256": None,
        "reason": "No boot image slot validation was recorded",
        "violations": [],
    }
    if not isinstance(path_value, str) or not path_value:
        return result
    path = Path(path_value)
    if not path.is_file():
        result["status"] = "BLOCKED"
        result["reason"] = "Packaged init_module artifact is missing"
        return result
    result.update(
        {
            "artifact_name": path.name,
            "artifact_size_bytes": path.stat().st_size,
            "artifact_sha256": _sha256(path),
        }
    )
    return result


def build_product_resource_report(
    footprint_path: Path,
    run_manifest_path: Path,
    target_path: Path,
    *,
    low_ram_headroom_bytes: int | None = None,
    low_flash_headroom_bytes: int | None = None,
    low_boot_headroom_bytes: int | None = None,
) -> dict[str, Any]:
    footprint = _read_json(footprint_path, "footprint report")
    run_manifest = _read_json(run_manifest_path, "run manifest")
    try:
        import yaml
    except ImportError as exc:
        raise ResourceReportError("PyYAML is required to read target definitions") from exc
    try:
        target = yaml.safe_load(target_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, yaml.YAMLError) as exc:
        raise ResourceReportError(f"Cannot read target definition {target_path}: {exc}") from exc
    if not isinstance(target, dict):
        raise ResourceReportError("Target definition must contain a YAML mapping")

    measurement = footprint.get("elf_measurement")
    if not isinstance(measurement, dict):
        raise ResourceReportError("Canonical ELF measurement is missing")
    sections = measurement.get("sections_breakdown")
    reservations = measurement.get("configured_reservations")
    configuration = measurement.get("configuration")
    if not isinstance(sections, dict) or not isinstance(reservations, dict):
        raise ResourceReportError("ELF measurement lacks section or reservation evidence")
    if not isinstance(configuration, dict):
        raise ResourceReportError("Resolved build configuration evidence is missing")
    required_measurements = (
        "packaged_file_bytes",
        "flash_storage_bytes",
        "physically_occupied_ram_bytes",
        "static_lower_bound_ram_bytes",
        "observed_runtime_allocations",
    )
    missing_measurements = [
        key
        for key in required_measurements
        if key not in measurement
        or (
            key != "observed_runtime_allocations"
            and not _is_count(measurement.get(key))
        )
    ]
    required_sections = ("text_bytes", "rodata_bytes", "data_bytes", "bss_bytes")
    missing_measurements.extend(
        f"sections_breakdown.{key}"
        for key in required_sections
        if not _is_count(sections.get(key))
    )
    required_reservations = (
        "per_cpu_storage_bytes",
        "kernel_stack_bytes",
        "heap_reservation_bytes",
        "boot_modules_bytes",
        "dma_reserved_bytes",
        "firmware_reserved_bytes",
    )
    missing_measurements.extend(
        f"configured_reservations.{key}"
        for key in required_reservations
        if key not in reservations
    )
    missing_measurements.extend(
        f"configured_reservations.{key} has an invalid value"
        for key in required_reservations
        if key in reservations
        and reservations[key] is not None
        and not _is_count(reservations[key])
    )
    runtime_allocations = measurement.get("observed_runtime_allocations")
    if runtime_allocations is not None and not _is_count(runtime_allocations):
        missing_measurements.append("observed_runtime_allocations has an invalid value")
    required_configuration = (
        "board",
        "target",
        "memory_profile",
        "personality_profile",
        "cpu_count",
        "compiler",
        "toolchain",
        "build_options",
    )
    missing_measurements.extend(
        f"configuration.{key}"
        for key in required_configuration
        if key not in configuration
        or configuration.get(key) is None
        or (key != "build_options" and not str(configuration.get(key)).strip())
    )
    if not isinstance(configuration.get("build_options"), dict):
        missing_measurements.append("configuration.build_options")
    if not _is_count(configuration.get("cpu_count")) or configuration.get("cpu_count") < 1:
        missing_measurements.append("configuration.cpu_count")
    if footprint.get("arch") != target.get("arch"):
        raise ResourceReportError("Footprint report and target architecture differ")
    if missing_measurements:
        raise ResourceReportError(
            "Required measurement or configuration evidence is missing: "
            + ", ".join(sorted(missing_measurements))
        )
    target_name = target.get("name")
    if (
        footprint.get("target") != target_name
        or run_manifest.get("target_name") != target_name
    ):
        raise ResourceReportError("Footprint report, run manifest, and target identity differ")

    region_validation = footprint.get("region_validation")
    if not isinstance(region_validation, dict):
        region_validation = {}
    ram_capacity = region_validation.get("ram_budget_bytes")
    flash_capacity = region_validation.get("flash_budget_bytes")
    run_config = target.get("run") or {}
    configured_run_ram = _parse_capacity(run_config.get("memory"))
    if not isinstance(ram_capacity, int) or ram_capacity <= 0:
        ram_capacity = configured_run_ram
        ram_capacity_source = "configured target run memory" if configured_run_ram else None
    else:
        ram_capacity_source = "canonical footprint region validation"
    if isinstance(region_validation.get("ram_budget_bytes"), int) and region_validation.get(
        "ram_budget_bytes"
    ) > 0:
        ram_capacity_source = "canonical target/region RAM capacity"
    flash_capacity = flash_capacity if isinstance(flash_capacity, int) and flash_capacity > 0 else None

    configured_values = {
        name: value if _is_count(value) else None
        for name, value in sorted(reservations.items())
    }
    known_reservations = [value for value in configured_values.values() if value is not None]
    unknown_reservations = [name for name, value in configured_values.items() if value is None]
    total_reservations = (
        sum(known_reservations) if not unknown_reservations else None
    )

    physical_ram = measurement.get("physically_occupied_ram_bytes")
    static_lower_bound = measurement.get("static_lower_bound_ram_bytes")
    flash_bytes = measurement.get("flash_storage_bytes")
    boot_layout_expected = bool((target.get("boot") or {}).get("init_module_region"))
    boot_validation = validate_run_manifest_boot_image(run_manifest)
    if boot_validation is None:
        boot = _unqualified_boot_artifact(run_manifest)
        if boot_layout_expected:
            boot["status"] = "BLOCKED"
            boot["reason"] = (
                "Target declares a boot image region but the run manifest has no validation evidence"
            )
        elif boot["status"] != "BLOCKED":
            boot["reason"] = (
                "Target does not declare a boot image slot; artifact identity only"
            )
    else:
        boot = {
            "status": boot_validation.get("status", "BLOCKED"),
            "target": boot_validation.get("target", run_manifest.get("target_name")),
            "artifact_name": boot_validation.get("artifact"),
            "artifact_size_bytes": boot_validation.get("artifact_size_bytes"),
            "aligned_artifact_bytes": boot_validation.get("aligned_artifact_bytes"),
            "slot_capacity_bytes": boot_validation.get("available_region_bytes"),
            "remaining_headroom_bytes": boot_validation.get("remaining_headroom_bytes"),
            "artifact_sha256": boot_validation.get("artifact_sha256"),
            "violations": boot_validation.get("violations", []),
        }

    metrics = {
        "kernel_elf_file_bytes": measurement.get("packaged_file_bytes"),
        "executable_code_bytes": sections.get("text_bytes"),
        "read_only_data_bytes": sections.get("rodata_bytes"),
        "initialized_data_bytes": sections.get("data_bytes"),
        "bss_bytes": sections.get("bss_bytes"),
        "per_cpu_storage_bytes": configured_values.get("per_cpu_storage_bytes"),
        "cpu_count": configuration.get("cpu_count"),
        "configured_static_reservations": {
            "known_subtotal_bytes": sum(known_reservations),
            "total_bytes": total_reservations,
            "components_bytes": configured_values,
            "unknown_components": unknown_reservations,
        },
        "static_lower_bound_ram_bytes": static_lower_bound,
        "physically_occupied_ram_bytes": physical_ram,
        "flash_storage_bytes": flash_bytes,
        "configured_run_ram_bytes": configured_run_ram,
        "region_ram_capacity_bytes": region_validation.get("ram_budget_bytes"),
        "region_flash_capacity_bytes": flash_capacity,
        "flash_capacity_bytes": flash_capacity,
        "observed_runtime_allocations_bytes": measurement.get(
            "observed_runtime_allocations"
        ),
    }
    capacity_for_ram = ram_capacity
    measured_ram = physical_ram if isinstance(physical_ram, int) else None
    static_ram = static_lower_bound if isinstance(static_lower_bound, int) else None
    if capacity_for_ram:
        metrics["physically_occupied_ram_utilization_percent"] = (
            round(measured_ram * 100.0 / capacity_for_ram, 2)
            if measured_ram is not None
            else None
        )
        metrics["static_lower_bound_ram_utilization_percent"] = (
            round(static_ram * 100.0 / capacity_for_ram, 2)
            if static_ram is not None
            else None
        )
        metrics["ram_capacity_source"] = ram_capacity_source
        metrics["ram_headroom_bytes"] = (
            capacity_for_ram - measured_ram if measured_ram is not None else None
        )
    else:
        metrics["physically_occupied_ram_utilization_percent"] = None
        metrics["static_lower_bound_ram_utilization_percent"] = None
        metrics["ram_capacity_source"] = None
        metrics["ram_headroom_bytes"] = None
    metrics["flash_headroom_bytes"] = (
        flash_capacity - flash_bytes
        if flash_capacity is not None and isinstance(flash_bytes, int)
        else None
    )
    metrics["flash_utilization_percent"] = (
        round(flash_bytes * 100.0 / flash_capacity, 2)
        if flash_capacity is not None and isinstance(flash_bytes, int)
        else None
    )
    boot_capacity = boot.get("slot_capacity_bytes")
    boot_occupied = boot.get("aligned_artifact_bytes")
    metrics["boot_image_slot_utilization_percent"] = (
        round(boot_occupied * 100.0 / boot_capacity, 2)
        if isinstance(boot_capacity, int)
        and boot_capacity > 0
        and isinstance(boot_occupied, int)
        else None
    )
    metrics["boot_image_alignment_overhead_bytes"] = (
        boot_occupied - boot.get("artifact_size_bytes")
        if isinstance(boot_occupied, int)
        and isinstance(boot.get("artifact_size_bytes"), int)
        else None
    )

    warnings = []
    for metric, threshold, label in (
        ("ram_headroom_bytes", low_ram_headroom_bytes, "RAM"),
        ("flash_headroom_bytes", low_flash_headroom_bytes, "Flash"),
    ):
        remaining = metrics[metric]
        if threshold is not None and isinstance(remaining, int) and remaining <= threshold:
            warnings.append(f"{label} headroom is {remaining} bytes (warning threshold {threshold})")
    boot_headroom = boot.get("remaining_headroom_bytes")
    if (
        low_boot_headroom_bytes is not None
        and isinstance(boot_headroom, int)
        and boot_headroom <= low_boot_headroom_bytes
    ):
        warnings.append(
            f"Boot-image headroom is {boot_headroom} bytes "
            f"(warning threshold {low_boot_headroom_bytes})"
        )

    artifact_identity = _artifact_identity(measurement)
    if artifact_identity["status"] != "PASS" or boot["status"] == "BLOCKED":
        report_status = "BLOCKED"
    elif boot["status"] == "FAIL":
        report_status = "FAIL"
    else:
        report_status = "REPORT_ONLY"
    return {
        "schema_version": 1,
        "status": report_status,
        "target": footprint.get("target", target.get("name")),
        "architecture": footprint.get("arch", target.get("arch")),
        "board": target.get("board"),
        "revision": (footprint.get("provenance") or {}).get("revision"),
        "configuration": {
            key: configuration.get(key)
            for key in (
                "board",
                "target",
                "memory_profile",
                "personality_profile",
                "cpu_count",
                "compiler",
                "toolchain",
            )
        },
        "resolved_build_options": configuration.get("build_options", {}),
        "artifacts": {
            "kernel_elf": artifact_identity,
            "boot_program": boot,
        },
        "metrics": metrics,
        "warning_thresholds_bytes": {
            "ram_headroom": low_ram_headroom_bytes,
            "flash_headroom": low_flash_headroom_bytes,
            "boot_headroom": low_boot_headroom_bytes,
        },
        "warnings": warnings,
        "limitations": [
            "Runtime allocations are unknown unless measured by runtime evidence.",
            "Static lower-bound RAM is not a measurement of total runtime RAM use.",
        ],
    }


def format_resource_markdown(report: dict[str, Any]) -> str:
    metrics = report["metrics"]
    configuration = report.get("configuration") or {}
    build_options = report.get("resolved_build_options") or {}
    key_build_options = {
        key: build_options[key]
        for key in (
            "CMAKE_BUILD_TYPE",
            "CMAKE_C_FLAGS",
            "CMAKE_CXX_FLAGS",
            "CMAKE_ASM_FLAGS",
            "CMAKE_EXE_LINKER_FLAGS",
        )
        if key in build_options
    }
    lines = [
        f"# Product resource report: {report.get('target', 'unknown')}",
        "",
        f"- **Status:** {report['status']}",
        f"- **Revision:** `{report.get('revision') or 'unavailable'}`",
        f"- **Kernel ELF identity:** {report['artifacts']['kernel_elf']['status']}",
        f"- **Boot-image validation:** {report['artifacts']['boot_program']['status']}",
        "",
        "## Build configuration",
        "",
        f"- **Architecture / board:** {report.get('architecture')} / {report.get('board')}",
        f"- **Memory / personality profile:** {configuration.get('memory_profile')} / "
        f"{configuration.get('personality_profile')}",
        f"- **CPU count:** {configuration.get('cpu_count')}",
        f"- **Compiler:** {configuration.get('compiler')}",
        f"- **Toolchain:** {configuration.get('toolchain')}",
        f"- **Footprint-affecting flags:** `{json.dumps(key_build_options, sort_keys=True)}`",
        f"- **Resolved build options:** {len(build_options)} recorded in JSON",
        "",
        "| Resource | Measured / configured value |",
        "|---|---:|",
    ]
    for name in (
        "kernel_elf_file_bytes",
        "executable_code_bytes",
        "read_only_data_bytes",
        "initialized_data_bytes",
        "bss_bytes",
        "per_cpu_storage_bytes",
        "cpu_count",
        "configured_static_reservations",
        "static_lower_bound_ram_bytes",
        "physically_occupied_ram_bytes",
        "physically_occupied_ram_utilization_percent",
        "ram_headroom_bytes",
        "region_ram_capacity_bytes",
        "flash_storage_bytes",
        "flash_capacity_bytes",
        "flash_headroom_bytes",
        "flash_utilization_percent",
        "configured_run_ram_bytes",
        "observed_runtime_allocations_bytes",
        "boot_image_slot_utilization_percent",
        "boot_image_alignment_overhead_bytes",
    ):
        value = metrics.get(name)
        lines.append(f"| {name.replace('_', ' ')} | {value if value is not None else 'unknown'} |")
    boot = report["artifacts"]["boot_program"]
    for name in (
        "artifact_size_bytes",
        "aligned_artifact_bytes",
        "slot_capacity_bytes",
        "remaining_headroom_bytes",
    ):
        value = boot.get(name)
        lines.append(f"| boot {name.replace('_', ' ')} | {value if value is not None else 'unknown'} |")
    lines.extend(["", "## Limitations", ""])
    lines.extend(f"- {item}" for item in report["limitations"])
    if report["warnings"]:
        lines.extend(["", "## Headroom warnings", ""])
        lines.extend(f"- {item}" for item in report["warnings"])
    if boot.get("violations"):
        lines.extend(["", "## Boot validation findings", ""])
        lines.extend(f"- {item}" for item in boot["violations"])
    lines.append("")
    return "\n".join(lines)
