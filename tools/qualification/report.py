#!/usr/bin/env python3
"""Collect Gate 4 evidence and generate deterministic qualification reports."""

from __future__ import annotations

import argparse
import hashlib
import html
import json
import math
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import yaml

REPO = Path(__file__).resolve().parents[2]
STATUS_NAMES = ("PASS", "FAIL", "BLOCKED", "NOT_RUN", "UNSUPPORTED", "REPORT_ONLY")
GATE_JOBS = {
    "reproducibility-check": ("reproducibility",),
    "performance-gate": ("hmem", "smp"),
    "host-sanitizers-and-valgrind": ("asan", "valgrind"),
}
TEST_RESULT_FILES = {"asan": "asan-results.xml", "valgrind": "valgrind-results.xml"}
ARCH_NAMES = {
    "x86_64": "x86_64",
    "arm64": "ARM64",
    "arm32": "ARM32",
    "riscv64": "RISC-V 64",
    "riscv32": "RISC-V 32",
}


class ReportError(ValueError):
    """Raised when workflow inputs cannot be represented safely."""


def _read_json(path: Path) -> dict[str, Any]:
    try:
        if path.is_symlink():
            raise ReportError(f"Refusing to read symlinked evidence: {path}")
        value = json.loads(path.read_text(encoding="utf-8"))
    except ReportError:
        raise
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise ReportError(f"Cannot read JSON evidence {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise ReportError(f"JSON evidence must contain an object: {path}")
    return value


def _write_json(path: Path, value: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        json.dumps(value, indent=2, sort_keys=True, ensure_ascii=True) + "\n",
        encoding="utf-8",
    )


def _sha256(path: Path) -> str:
    if path.is_symlink():
        raise ReportError(f"Refusing to hash symlinked evidence: {path}")
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _status(result: str) -> str:
    normalized = result.strip().upper()
    if normalized in STATUS_NAMES:
        return normalized
    return {
        "success": "PASS",
        "failure": "FAIL",
        "cancelled": "BLOCKED",
        "skipped": "NOT_RUN",
        "not_run": "NOT_RUN",
    }.get(result.strip().lower(), "BLOCKED")


def _yaml_mapping(path: Path) -> dict[str, Any]:
    try:
        value = yaml.safe_load(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, yaml.YAMLError) as exc:
        raise ReportError(f"Cannot read target definition {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise ReportError(f"Target definition must contain a mapping: {path}")
    return value


def _copy_file(source: Path, destination: Path) -> None:
    if source.is_symlink():
        raise ReportError(f"Refusing to copy symlinked evidence: {source}")
    if source.is_file():
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)


def record_job(
    output: Path,
    job: str,
    result: str,
    revision: str,
    steps: list[str],
    target_yaml: str | None = None,
) -> None:
    step_results: dict[str, str] = {}
    for pair in steps:
        if "=" not in pair:
            raise ReportError(f"Malformed step result {pair!r}; expected NAME=OUTCOME")
        name, outcome = pair.split("=", 1)
        if not name or not outcome or name in step_results:
            raise ReportError(f"Invalid or duplicate step result {pair!r}")
        step_results[name] = _status(outcome)

    record: dict[str, Any] = {
        "schema_version": 1,
        "job": job,
        "result": _status(result),
        "revision": revision,
        "steps": dict(sorted(step_results.items())),
    }
    if target_yaml:
        target_path = (REPO / target_yaml).resolve()
        try:
            target_path.relative_to(REPO)
        except ValueError as exc:
            raise ReportError("Target YAML must be inside the repository") from exc
        target = _yaml_mapping(target_path)
        record["target_yaml"] = target_yaml
        record["target_name"] = target.get("name")
    _write_json(output, record)


def stage_target(
    output: Path,
    target_yaml: str,
    result: str,
    revision: str,
    log_path: Path | None = None,
) -> None:
    """Stage only one target's canonical report, boot evidence, and selected log."""
    target_path = (REPO / target_yaml).resolve()
    try:
        target_path.relative_to(REPO)
    except ValueError as exc:
        raise ReportError("Target YAML must be inside the repository") from exc
    target = _yaml_mapping(target_path)
    name = target.get("name")
    if not isinstance(name, str) or not name:
        raise ReportError(f"Target name is missing in {target_yaml}")
    output.mkdir(parents=True, exist_ok=True)

    record_job(
        output / "job-evidence.json",
        "qualification-qemu",
        result,
        revision,
        [],
        target_yaml,
    )
    evidence_path = REPO / "build" / "evidence" / f"{name}_evidence.json"
    if evidence_path.is_file():
        _copy_file(evidence_path, output / "qemu-evidence.json")
        try:
            evidence = _read_json(evidence_path)
            raw_log = evidence.get("log_artifact_path")
            source_log = Path(raw_log) if isinstance(raw_log, str) else Path()
            if not source_log.is_absolute():
                source_log = REPO / source_log
            if source_log.is_symlink():
                raise ReportError("Canonical QEMU log path is a symlink")
            source_log = source_log.resolve()
            try:
                source_log.relative_to((REPO / "build").resolve())
            except ValueError as exc:
                raise ReportError("Canonical QEMU log path is outside the build directory") from exc
            if source_log.is_file() and not source_log.is_symlink():
                _copy_file(source_log, output / "boot.log")
        except (OSError, RuntimeError, ReportError) as exc:
            (output / "qemu-evidence-error.txt").write_text(
                f"Cannot stage canonical QEMU evidence: {exc}\n", encoding="utf-8"
            )
    if log_path and log_path.is_file():
        _copy_file(log_path, output / "build-and-smoke.log")

    try:
        from tools.build.paths import get_manifest_dir
        from tools.build.target_resolver import resolve_yaml_target

        resolved = resolve_yaml_target(target_path)
        manifest_dir = get_manifest_dir(resolved, REPO)
        footprint_path = manifest_dir / "footprint-report.json"
        run_manifest_path = manifest_dir / "run-manifest.json"
        _copy_file(footprint_path, output / "footprint-report.json")
        _copy_file(run_manifest_path, output / "run-manifest.json")
        if footprint_path.is_file() and run_manifest_path.is_file():
            from tools.build.resource_reporting import build_product_resource_report

            try:
                resource_report = build_product_resource_report(
                    footprint_path, run_manifest_path, target_path
                )
            except ValueError as exc:
                (output / "resource-report-error.txt").write_text(
                    str(exc) + "\n", encoding="utf-8"
                )
            else:
                _write_json(output / "product-resource-report.json", resource_report)
    except (OSError, ValueError, KeyError) as exc:
        (output / "resource-report-error.txt").write_text(
            f"Cannot resolve canonical package evidence: {exc}\n", encoding="utf-8"
        )


def record_reproducibility(output: Path, artifact_a: Path, artifact_b: Path) -> None:
    record: dict[str, Any] = {
        "status": "BLOCKED",
        "artifacts": [],
        "reason": None,
    }
    for label, path in (("build_a", artifact_a), ("build_b", artifact_b)):
        if path.is_symlink() or not path.is_file():
            record["reason"] = f"Reproducibility artifact is missing or symlinked: {label}"
            _write_json(output, record)
            return
        record["artifacts"].append(
            {
                "build": label,
                "name": path.name,
                "size_bytes": path.stat().st_size,
                "sha256": _sha256(path),
            }
        )
    record["status"] = (
        "PASS"
        if record["artifacts"][0]["sha256"] == record["artifacts"][1]["sha256"]
        else "FAIL"
    )
    if record["status"] == "FAIL":
        record["reason"] = "Build A and B artifact SHA-256 digests differ"
    _write_json(output, record)


def record_emulator_versions(output: Path) -> None:
    commands = {
        "x86_64": "qemu-system-x86_64",
        "arm64": "qemu-system-aarch64",
        "arm32": "qemu-system-arm",
        "riscv64": "qemu-system-riscv64",
        "riscv32": "qemu-system-riscv32",
    }
    versions = {}
    for arch, command in commands.items():
        executable = shutil.which(command)
        if not executable:
            versions[arch] = None
            continue
        try:
            version = subprocess.run(
                [executable, "--version"],
                capture_output=True,
                text=True,
                check=False,
                timeout=10,
            )
        except (OSError, subprocess.TimeoutExpired):
            versions[arch] = None
            continue
        first_line = (version.stdout or version.stderr).splitlines()
        versions[arch] = (
            first_line[0].strip()
            if version.returncode == 0 and first_line and first_line[0].strip()
            else None
        )
    _write_json(output, {"qemu_versions": versions})


def _target_profile(target: dict[str, Any]) -> str | None:
    definitions = target.get("build", {}).get("cmake_defs", {})
    if not isinstance(definitions, dict):
        definitions = {}
    aliases = {
        "BHARAT_PROFILE_MMU_FULL": "MMU_FULL",
        "BHARAT_PROFILE_MMU_LITE": "MMU_LITE",
        "BHARAT_PROFILE_MPU_ONLY": "MPU",
    }
    enabled = [
        profile
        for key, profile in aliases.items()
        if str(definitions.get(key, "")).strip().upper() in ("1", "ON", "TRUE", "YES")
    ]
    if len(enabled) == 1:
        return enabled[0]
    profile = target.get("memory_profile")
    return str(profile) if isinstance(profile, str) and profile else None


def _expected_targets(repo_root: Path) -> tuple[dict[str, dict[str, Any]], set[str]]:
    nightly_path = repo_root / "quality/ci/nightly-qualification-targets.yaml"
    pr_path = repo_root / "quality/ci/pr-fast-targets.yaml"
    nightly = _yaml_mapping(nightly_path).get("targets")
    pr_fast = _yaml_mapping(pr_path).get("targets")
    if not isinstance(nightly, list) or not isinstance(pr_fast, list):
        raise ReportError("PR-fast and nightly target configuration must list target YAML paths")
    targets: dict[str, dict[str, Any]] = {}
    nightly_names: set[str] = set()
    for source, paths in (("nightly", nightly), ("pr-fast", pr_fast)):
        for relative in paths:
            if not isinstance(relative, str):
                raise ReportError(f"Invalid target path in {source} target configuration")
            path = (repo_root / relative).resolve()
            try:
                path.relative_to(repo_root)
            except ValueError as exc:
                raise ReportError(f"Target path escapes repository: {relative}") from exc
            target = _yaml_mapping(path)
            name = target.get("name")
            architecture = target.get("arch")
            if not isinstance(name, str) or not name or not isinstance(architecture, str):
                raise ReportError(f"Target identity is incomplete in {relative}")
            if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", name):
                raise ReportError(f"Target name cannot be safely used as an artifact name: {name!r}")
            if name in targets and targets[name]["target_yaml"] != relative:
                raise ReportError(f"Duplicate target identity {name!r} in CI definitions")
            entry = targets.setdefault(
                name,
                {
                    "target_name": name,
                    "target_yaml": relative,
                    "architecture": architecture,
                    "board": target.get("board"),
                    "product_profile": target.get("device_profile"),
                    "memory_profile": _target_profile(target),
                    "execution_profile": target.get("execution_profile"),
                    "personality": target.get("personality_profile"),
                    "requested_cpu_count": target.get("run", {}).get("smp", 1),
                    "required_online_cpu_count": target.get("run", {}).get(
                        "required_online_cpus"
                    ),
                    "ci_sources": [],
                    "nightly_status": "BLOCKED" if source == "nightly" else "NOT_RUN",
                },
            )
            entry["ci_sources"].append(source)
            if source == "nightly":
                if name in nightly_names:
                    raise ReportError(f"Duplicate nightly target {name!r}")
                nightly_names.add(name)
    return targets, nightly_names


def _evidence_artifacts(artifact_root: Path) -> list[Path]:
    return sorted(path for path in artifact_root.glob("gate4-evidence-*") if path.is_dir())


def _contains_symlink(path: Path) -> bool:
    return path.is_symlink() or any(child.is_symlink() for child in path.rglob("*"))


def _load_jobs(artifact_root: Path) -> tuple[list[dict[str, Any]], list[str]]:
    jobs = []
    errors = []
    for artifact in _evidence_artifacts(artifact_root):
        if _contains_symlink(artifact):
            errors.append(f"{artifact.name}: contains symlinked evidence")
            continue
        paths = sorted(artifact.rglob("job-evidence.json"))
        if not paths:
            errors.append(f"{artifact.name}: missing job-evidence.json")
            continue
        if len(paths) > 1:
            errors.append(f"{artifact.name}: duplicate job-evidence.json files")
            continue
        try:
            jobs.append(_read_json(paths[0]) | {"_artifact_dir": str(paths[0].parent)})
        except ReportError as exc:
            errors.append(str(exc))
    return jobs, errors


def _resource_data(
    directory: Path, revision: str, target_name: str, architecture: str
) -> tuple[dict[str, Any] | None, list[str]]:
    issues = []
    report_path = directory / "footprint-report.json"
    if not report_path.is_file():
        return None, ["Canonical footprint report is missing"]
    try:
        report = _read_json(report_path)
    except ReportError as exc:
        return None, [str(exc)]
    if report.get("target") != target_name or report.get("arch") != architecture:
        issues.append("Footprint report target or architecture does not match the target definition")
    if report.get("status") == "NOT_VERIFIED":
        issues.append("Footprint memory budget was not verified for this target")
    elif report.get("status") not in STATUS_NAMES:
        issues.append("Footprint report status is missing or invalid")
    provenance = report.get("provenance")
    report_revision = provenance.get("revision") if isinstance(provenance, dict) else None
    if report_revision != revision:
        issues.append(
            f"Footprint report revision is stale or unavailable: {report_revision!r}"
        )
    measurement = report.get("elf_measurement")
    if not isinstance(measurement, dict):
        return None, issues + ["Canonical ELF measurement is missing"]
    sections = measurement.get("sections_breakdown")
    sections = sections if isinstance(sections, dict) else {}
    config = measurement.get("configuration")
    config = config if isinstance(config, dict) else report.get("configuration")
    config = config if isinstance(config, dict) else {}
    footprint_status = report.get("status")
    if footprint_status == "NOT_VERIFIED":
        footprint_status = "REPORT_ONLY"
    elif footprint_status not in STATUS_NAMES:
        footprint_status = "BLOCKED"
    resources = dict(measurement)
    resources.update({
        "status": footprint_status,
        "report_revision": report_revision,
        "artifact_sha256": measurement.get("sha256"),
        "kernel_elf_file_bytes": measurement.get("packaged_file_bytes"),
        "text_bytes": sections.get("text_bytes"),
        "rodata_bytes": sections.get("rodata_bytes"),
        "data_bytes": sections.get("data_bytes"),
        "bss_bytes": sections.get("bss_bytes"),
        "per_cpu_storage_bytes": (
            measurement.get("configured_reservations", {}).get("per_cpu_storage_bytes")
            if isinstance(measurement.get("configured_reservations"), dict)
            else None
        ),
        "physically_occupied_ram_bytes": measurement.get("physically_occupied_ram_bytes"),
        "static_lower_bound_ram_bytes": measurement.get("static_lower_bound_ram_bytes"),
        "flash_storage_bytes": measurement.get("flash_storage_bytes"),
        "configuration": config,
    })
    required_sizes = (
        "kernel_elf_file_bytes",
        "text_bytes",
        "rodata_bytes",
        "data_bytes",
        "bss_bytes",
        "physically_occupied_ram_bytes",
        "static_lower_bound_ram_bytes",
        "flash_storage_bytes",
    )
    if any(
        type(resources.get(key)) is not int or resources[key] < 0
        for key in required_sizes
    ):
        issues.append("One or more footprint measurements are unknown or malformed")
    manifest_path = directory / "run-manifest.json"
    if manifest_path.is_file():
        try:
            manifest = _read_json(manifest_path)
            boot = manifest.get("boot_image_validation")
            resources["boot_image"] = boot if isinstance(boot, dict) else None
            if resources["boot_image"] is None:
                issues.append("Boot-image slot validation is not present in the run manifest")
        except ReportError as exc:
            issues.append(str(exc))
            resources["boot_image"] = None
    else:
        resources["boot_image"] = None
        issues.append("Run manifest is missing")

    product_resource_path = directory / "product-resource-report.json"
    if product_resource_path.is_file():
        try:
            product_report = _read_json(product_resource_path)
            if product_report.get("revision") != revision:
                issues.append("Product resource report revision is stale or unavailable")
            if (
                product_report.get("target") != target_name
                or product_report.get("architecture") != architecture
            ):
                issues.append("Product resource report target or architecture does not match")
            metrics = product_report.get("metrics")
            artifacts = product_report.get("artifacts")
            if isinstance(metrics, dict):
                metric_names = (
                    "region_ram_capacity_bytes",
                    "configured_run_ram_bytes",
                    "flash_capacity_bytes",
                    "ram_headroom_bytes",
                    "flash_headroom_bytes",
                    "per_cpu_storage_bytes",
                )
                normalized_metrics = dict(metrics)
                for metric in metric_names:
                    value = metrics.get(metric)
                    if value is not None and (type(value) is not int or value < 0):
                        issues.append(f"Product resource metric {metric} is malformed")
                        value = None
                    normalized_metrics[metric] = value
                resources["resource_metrics"] = normalized_metrics
                region_ram = normalized_metrics.get("region_ram_capacity_bytes")
                resources["ram_capacity_bytes"] = (
                    region_ram
                    if region_ram is not None
                    else normalized_metrics.get("configured_run_ram_bytes")
                )
                resources["flash_capacity_bytes"] = normalized_metrics.get(
                    "flash_capacity_bytes"
                )
                resources["ram_headroom_bytes"] = normalized_metrics.get(
                    "ram_headroom_bytes"
                )
                resources["flash_headroom_bytes"] = normalized_metrics.get(
                    "flash_headroom_bytes"
                )
            else:
                issues.append("Product resource metrics are missing or malformed")
            if isinstance(artifacts, dict):
                boot_program = artifacts.get("boot_program")
                if isinstance(boot_program, dict):
                    resources["boot_image"] = boot_program
                    headroom = boot_program.get("remaining_headroom_bytes")
                    if headroom is not None and (type(headroom) is not int or headroom < 0):
                        boot_program = dict(boot_program)
                        boot_program["remaining_headroom_bytes"] = None
                        resources["boot_image"] = boot_program
                        issues.append("Boot-image headroom measurement is malformed")
            resources["resource_report_status"] = product_report.get("status", "BLOCKED")
            if resources["resource_report_status"] not in STATUS_NAMES:
                resources["resource_report_status"] = "BLOCKED"
                issues.append("Product resource report status is missing or invalid")
        except ReportError as exc:
            issues.append(str(exc))
    else:
        issues.append("Product resource report is missing")
    return resources, issues


def _target_evidence(
    target: dict[str, Any],
    nightly: bool,
    matches: list[tuple[Path, dict[str, Any]]],
    revision: str,
    ci_run: str | None = None,
) -> dict[str, Any]:
    row = dict(target)
    row.update(
        {
            "status": "NOT_RUN" if not nightly else "BLOCKED",
            "boot_status": "NOT_RUN" if not nightly else "BLOCKED",
            "cpu_status": "NOT_RUN" if not nightly else "BLOCKED",
            "smp_failure_status": "NOT_RUN" if not nightly else "BLOCKED",
            "observed_cpu_count": None,
            "qemu_version": None,
            "required_markers": [],
            "observed_markers": [],
            "resource_usage": None,
            "evidence_files": [],
            "limitations": [],
            "boot_outcome": None,
            "runtime_outcome": None,
            "evidence_quality": None,
            "first_observed_failure": None,
            "first_failure": None,
            "failure_category": None,
            "panic_count": 0,
            "crash_fingerprint": None,
            "last_successful_stage": None,
            "expected_fault_injection_status": "NOT_RUN" if not nightly else "BLOCKED",
            "expected_fault_injection": "NOT_RUN" if not nightly else "BLOCKED",
            "fault_injection_status": "NOT_RUN" if not nightly else "BLOCKED",
            "fault_diagnostics_state": None,
            "fault_diagnostics": None,
        }
    )
    if not nightly:
        row["limitations"].append("Configured for PR-fast CI, not this Gate 4 nightly run")
        return row
    if not matches:
        row["limitations"].append("No target evidence artifact was uploaded")
        return row
    if len(matches) > 1:
        row["limitations"].append("Duplicate target evidence artifacts were found")
        return row

    directory, job_record = matches[0]
    job_status = job_record.get("result")
    row["status"] = job_status if job_status in STATUS_NAMES else "BLOCKED"
    if job_record.get("revision") != revision:
        row["status"] = "BLOCKED"
        row["limitations"].append("Target job evidence revision does not match this workflow")
    if job_record.get("target_yaml") != row.get("target_yaml"):
        row["status"] = "BLOCKED"
        row["limitations"].append("Target job evidence identity does not match target configuration")
    row["evidence_files"] = []
    for file in sorted(directory.iterdir()):
        if file.is_file():
            row["evidence_files"].append(
                {"name": file.name, "sha256": _sha256(file), "size_bytes": file.stat().st_size}
            )

    boot_path = directory / "qemu-evidence.json"
    if boot_path.is_file():
        try:
            boot = _read_json(boot_path)
            row["evidence_origin"] = "tools/run/runner_qemu.py"
            row["observed_cpu_count"] = boot.get("online_cpu_count")
            row["qemu_version"] = boot.get("qemu_version")
            row["required_markers"] = boot.get("required_markers", [])
            row["observed_markers"] = boot.get("observed_markers", [])
            if boot.get("git_sha") != revision:
                row["status"] = "BLOCKED"
                row["limitations"].append("QEMU evidence revision does not match this workflow")
            if job_record.get("revision") != revision:
                row["status"] = "BLOCKED"
                row["limitations"].append("Target job evidence revision does not match this workflow")
            if boot.get("target_name") != row["target_name"]:
                row["status"] = "BLOCKED"
                row["limitations"].append("QEMU evidence target identity does not match target YAML")
            if boot.get("architecture") != row["architecture"]:
                row["status"] = "BLOCKED"
                row["limitations"].append("QEMU evidence architecture does not match target YAML")
            if boot.get("requested_cpu_count") != row["requested_cpu_count"]:
                row["status"] = "BLOCKED"
                row["limitations"].append("QEMU requested CPU count does not match target YAML")
            classification = boot.get("final_classification")
            if classification == "PASS":
                row["boot_status"] = "PASS"
            else:
                row["boot_status"] = (
                    "FAIL" if isinstance(classification, str) and classification else "BLOCKED"
                )
                if row["status"] == "PASS":
                    row["status"] = row["boot_status"]
                row["limitations"].append(
                    f"QEMU final classification: {classification or 'missing'}"
                )
            required = boot.get("required_markers")
            observed_markers = boot.get("observed_markers")
            if (
                not isinstance(required, list)
                or not required
                or not isinstance(observed_markers, list)
                or not all(isinstance(marker, str) for marker in required + observed_markers)
            ):
                row["status"] = "BLOCKED"
                row["boot_status"] = "BLOCKED"
                row["limitations"].append("Required or observed boot markers are malformed")
            else:
                missing_markers = sorted(set(required) - set(observed_markers))
                if missing_markers:
                    row["status"] = "FAIL"
                    row["boot_status"] = "FAIL"
                    row["limitations"].append(
                        "Required boot markers are missing: " + ", ".join(missing_markers)
                    )
            observed = row["observed_cpu_count"]
            requested = row["requested_cpu_count"]
            if type(observed) is int and observed == requested:
                row["cpu_status"] = "PASS"
            elif type(observed) is int:
                row["cpu_status"] = "FAIL"
                row["status"] = "FAIL"
                row["limitations"].append(
                    f"Observed {observed} online CPUs; target requests {requested}"
                )
            else:
                row["cpu_status"] = "BLOCKED"
                row["limitations"].append("Observed online CPU count is unavailable")
        except ReportError as exc:
            row["status"] = "BLOCKED"
            row["boot_status"] = "BLOCKED"
            row["cpu_status"] = "BLOCKED"
            row["limitations"].append(str(exc))
    else:
        row["boot_status"] = "BLOCKED" if row["status"] != "FAIL" else "FAIL"
        row["cpu_status"] = "BLOCKED"
        row["limitations"].append("Canonical QEMU evidence is missing")

    # Offline fault diagnostics from the retained boot log. This is the same
    # diagnostic engine used by the fault-diagnostics CLI; no second parser.
    boot_log_path = directory / "boot.log"
    diagnostic = None
    if boot_log_path.is_file():
        try:
            from tools.testing import fault_diagnostics as _fault_diagnostics

            diagnostic = _fault_diagnostics.analyze_log(
                boot_log_path,
                target=row.get("target_name"),
                arch=row.get("architecture"),
                profile=row.get("personality_profile")
                or row.get("device_profile"),
                commit=revision,
                ci_run=ci_run,
            )
        except (OSError, RuntimeError, ValueError, TypeError, ReportError) as exc:
            row["limitations"].append(f"Fault diagnostics unavailable: {exc}")
    else:
        row["limitations"].append("Retained boot log is missing")

    if diagnostic is None:
        if row["status"] == "PASS":
            row["status"] = "BLOCKED"
        row["boot_status"] = "BLOCKED" if row["boot_status"] != "FAIL" else "FAIL"
        row["boot_outcome"] = "unknown"
        row["runtime_outcome"] = "unknown"
        row["evidence_quality"] = "incomplete"
        row["failure_category"] = "INSUFFICIENT_EVIDENCE"
        row["panic_count"] = 0
        row["crash_fingerprint"] = None
        row["last_successful_stage"] = None
        row["expected_fault_injection_status"] = "BLOCKED"
        row["expected_fault_injection"] = "BLOCKED"
        row["fault_injection_status"] = "BLOCKED"
    else:
        row["fault_diagnostics_state"] = diagnostic.get("state")
        row["boot_outcome"] = diagnostic.get("boot_outcome")
        row["runtime_outcome"] = diagnostic.get("runtime_outcome")
        row["evidence_quality"] = diagnostic.get("evidence_quality")
        row["failure_category"] = diagnostic.get("failure_category")
        row["panic_count"] = diagnostic.get("panic_count", 0)
        crash_records = diagnostic.get("crash_records") or []
        row["crash_fingerprint"] = (
            crash_records[0].get("fingerprint") if crash_records else None
        )
        boot_evidence = diagnostic.get("boot_evidence") or {}
        last_stage = boot_evidence.get("last_successful_stage")
        if last_stage is None:
            sessions = (diagnostic.get("timeline") or {}).get("sessions") or []
            if sessions:
                session_stage = sessions[0].get("last_successful_boot_stage")
                if isinstance(session_stage, dict):
                    last_stage = session_stage.get("stage")
                else:
                    last_stage = session_stage
        row["last_successful_stage"] = last_stage
        sessions = (diagnostic.get("timeline") or {}).get("sessions") or []
        first_failure = sessions[0].get("first_observed_failure") if sessions else None
        if first_failure is None:
            events = diagnostic.get("failure_events") or []
            if events:
                first_failure = {
                    "line": events[0].get("line"),
                    "category": events[0].get("category"),
                    "text": events[0].get("text"),
                }
        row["first_observed_failure"] = first_failure
        row["first_failure"] = first_failure
        expected_events = diagnostic.get("expected_events") or []
        failure_events = diagnostic.get("failure_events") or []
        if failure_events:
            injection_class = "FAIL"
            injection_label = "UNEXPECTED"
        elif expected_events:
            injection_class = "PASS"
            injection_label = "EXPECTED"
        else:
            injection_class = "NOT_RUN"
            injection_label = "NONE"
        row["expected_fault_injection_status"] = injection_class
        row["expected_fault_injection"] = injection_label
        row["fault_injection_status"] = injection_class
        row["fault_diagnostics"] = diagnostic
        state = diagnostic.get("state")
        # Propagate positive or malformed diagnostics. Expected fault injection
        # alone is not an unexpected production failure.
        if state == "FAILURE_OBSERVED" or failure_events:
            row["status"] = "FAIL"
            if diagnostic.get("boot_outcome") == "failed":
                row["boot_status"] = "FAIL"
            if diagnostic.get("runtime_outcome") == "failed":
                row["runtime_outcome"] = "failed"
        elif state == "MALFORMED_EVIDENCE":
            if row["status"] == "PASS":
                row["status"] = "BLOCKED"
            if row["boot_status"] != "FAIL":
                row["boot_status"] = "BLOCKED"
        elif state == "MALFORMED_EVIDENCE" or bool(
            (diagnostic.get("input") or {}).get("truncated")
        ):
            if row["status"] == "PASS":
                row["status"] = "BLOCKED"
            if row["boot_status"] not in ("FAIL",):
                row["boot_status"] = "BLOCKED" if row["boot_status"] != "FAIL" else "FAIL"
        if diagnostic.get("runtime_outcome") == "failed":
            row["status"] = "FAIL"
        if diagnostic.get("boot_outcome") == "failed" and row["status"] != "FAIL":
            row["status"] = "FAIL"
            row["boot_status"] = "FAIL"

    requested = row["requested_cpu_count"]
    if isinstance(requested, int) and requested > 1:
        log_path = directory / "boot.log"
        masks = []
        if log_path.is_file():
            text = log_path.read_text(encoding="utf-8", errors="replace")
            for match in re.finditer(r"SMP_FAILED_MASK:\s*((?:0[xX])?[0-9a-fA-F]+)", text):
                value = match.group(1)
                try:
                    mask = (
                        int(value, 0)
                        if value.lower().startswith("0x")
                        else int(value, 16)
                    )
                except ValueError:
                    mask = None
                masks.append(mask)
        if not masks:
            row["smp_failure_status"] = "BLOCKED"
            row["limitations"].append("SMP_FAILED_MASK evidence is unavailable")
        elif any(mask is None for mask in masks):
            row["smp_failure_status"] = "BLOCKED"
            row["limitations"].append("SMP_FAILED_MASK evidence is malformed")
        elif any(mask != 0 for mask in masks):
            row["smp_failure_status"] = "FAIL"
            row["status"] = "FAIL"
            row["limitations"].append(
                "SMP failed CPU mask is 0x"
                + ", 0x".join(f"{mask:x}" for mask in masks if mask != 0)
            )
        else:
            row["smp_failure_status"] = "PASS"
    elif isinstance(requested, int) and requested <= 1:
        row["smp_failure_status"] = "NOT_RUN"

    resource, resource_issues = _resource_data(
        directory, revision, row["target_name"], row["architecture"]
    )
    row["resource_usage"] = resource
    row["limitations"].extend(resource_issues)
    if not isinstance(resource, dict) and row["status"] == "PASS":
        row["status"] = "BLOCKED"
    if any(
        "revision is stale" in issue
        or "unknown or malformed" in issue
        or "malformed" in issue
        or "status is missing or invalid" in issue
        or "target or architecture" in issue
        or "measurements are unknown" in issue
        or "Run manifest is missing" in issue
        or "Product resource report is missing" in issue
        or "Product resource report" in issue
        or "Cannot read JSON evidence" in issue
        for issue in resource_issues
    ) and row["status"] == "PASS":
        row["status"] = "BLOCKED"
    if isinstance(resource, dict):
        footprint_status = resource.get("status")
        if footprint_status == "FAIL":
            row["status"] = "FAIL"
        elif footprint_status == "BLOCKED" and row["status"] == "PASS":
            row["status"] = "BLOCKED"
        resource_status = resource.get("resource_report_status")
        if resource_status == "FAIL":
            row["status"] = "FAIL"
        elif resource_status == "BLOCKED" and row["status"] == "PASS":
            row["status"] = "BLOCKED"
    return row


def _check_rows(targets: list[dict[str, Any]], jobs: list[dict[str, Any]]) -> list[dict[str, Any]]:
    checks = [
        {
            "name": item["target_name"],
            "category": "architecture-target",
            "status": item["status"],
            "architecture": item["architecture"],
            "reason": "; ".join(item["limitations"]),
        }
        for item in targets
        if "nightly" in item.get("ci_sources", [])
    ]
    for item in targets:
        if "nightly" not in item.get("ci_sources", []):
            continue
        checks.append(
            {
                "name": f"boot:{item['target_name']}",
                "category": "boot",
                "status": item["boot_status"],
                "architecture": item["architecture"],
                "reason": "; ".join(item["limitations"]),
            }
        )
        checks.append(
            {
                "name": f"cpu-count:{item['target_name']}",
                "category": "smp",
                "status": item["cpu_status"],
                "architecture": item["architecture"],
                "reason": "; ".join(item["limitations"]),
            }
        )
        if isinstance(item.get("requested_cpu_count"), int) and item["requested_cpu_count"] > 1:
            checks.append(
                {
                    "name": f"smp-failed-mask:{item['target_name']}",
                    "category": "smp",
                    "status": item["smp_failure_status"],
                    "architecture": item["architecture"],
                    "reason": "; ".join(item["limitations"]),
                }
            )
    by_job: dict[str, list[dict[str, Any]]] = {}
    for job in jobs:
        by_job.setdefault(str(job.get("job")), []).append(job)
    for job_name, test_names in GATE_JOBS.items():
        records = by_job.get(job_name, [])
        if len(records) != 1:
            state = "BLOCKED"
            reason = "Missing job evidence" if not records else "Duplicate job evidence"
            for name in test_names:
                checks.append(
                    {"name": name, "category": "gate", "status": state, "reason": reason}
                )
            continue
        record = records[0]
        steps = record.get("steps") if isinstance(record.get("steps"), dict) else {}
        revision_error = record.get("revision_error")
        for name in test_names:
            step_status = steps.get(name)
            reason = str(revision_error or "")
            artifact_root = Path(str(record.get("_artifact_dir", "")))
            if name == "reproducibility":
                evidence_path = artifact_root / "reproducibility.json"
                try:
                    evidence_status = _read_json(evidence_path).get("status")
                except ReportError:
                    evidence_status = None
                if evidence_status in STATUS_NAMES and evidence_status != "PASS":
                    step_status = evidence_status
                    reason = "Reproducibility artifact hash evidence did not pass"
                elif evidence_status is None and step_status == "PASS":
                    step_status = "BLOCKED"
                    reason = "Reproducibility artifact hash evidence is missing"
            if name in ("hmem", "smp"):
                evidence_name = "hmem_bench.json" if name == "hmem" else "smp_bench.json"
                if not any(artifact_root.rglob(evidence_name)) and step_status == "PASS":
                    step_status = "BLOCKED"
                    reason = f"Structured {name.upper()} benchmark evidence is missing"
                if name == "smp" and step_status == "PASS":
                    try:
                        benchmark = _read_json(artifact_root / evidence_name)
                    except ReportError:
                        benchmark = {}
                    if benchmark.get("commit") != record.get("revision"):
                        step_status = "BLOCKED"
                        reason = "SMP benchmark commit does not match the recorded workflow revision"
            if step_status == "PASS" and record.get("result") != "PASS":
                state = record.get("result", "BLOCKED")
                reason = "The mandatory job did not complete successfully"
            elif step_status in STATUS_NAMES:
                state = step_status
                reason = reason
            else:
                state = "BLOCKED"
                reason = "Test step evidence is missing"
            if state == "NOT_RUN":
                state = "BLOCKED"
                reason = "Mandatory qualification step was not run"
            if name in TEST_RESULT_FILES and state == "PASS":
                try:
                    test_result = _read_test_results(
                        artifact_root / TEST_RESULT_FILES[name]
                    )
                    if test_result["status"] != "PASS":
                        state = test_result["status"]
                        reason = "Structured test results contain failures or no executed tests"
                except ReportError as exc:
                    state = "BLOCKED"
                    reason = str(exc)
            checks.append(
                {"name": name, "category": "gate", "status": state, "reason": reason}
            )
    return sorted(checks, key=lambda item: (item["category"], item["name"]))


def _workflow_checks(results: dict[str, Any]) -> list[dict[str, Any]]:
    checks = []
    for job, result in sorted(results.items()):
        status = _status(str(result))
        if status != "PASS":
            checks.append(
                {
                    "name": f"workflow:{job}",
                    "category": "workflow",
                    "status": "FAIL" if status == "FAIL" else "BLOCKED",
                    "reason": f"GitHub Actions reported job result: {result}",
                }
            )
    return checks


def _counts(checks: list[dict[str, Any]]) -> dict[str, int]:
    return {name: sum(item["status"] == name for item in checks) for name in STATUS_NAMES}


def _read_test_results(path: Path) -> dict[str, Any]:
    try:
        if path.is_symlink():
            raise ReportError(f"Refusing to read symlinked test results: {path}")
        contents = path.read_bytes()
        if len(contents) > 5 * 1024 * 1024 or b"<!DOCTYPE" in contents.upper():
            raise ReportError(
                f"Host test result XML is oversized or contains a document type: {path.name}"
            )
        root = ET.fromstring(contents)
    except ReportError:
        raise
    except (OSError, ET.ParseError) as exc:
        raise ReportError(f"Cannot read host test results {path}: {exc}") from exc
    suites = [root] if root.tag == "testsuite" else list(root.findall(".//testsuite"))
    if not suites:
        raise ReportError(f"Host test result XML contains no test suites: {path.name}")
    totals = {key: 0 for key in ("tests", "failures", "errors", "skipped")}
    durations = []
    for suite in suites:
        for key in totals:
            try:
                value = int(suite.attrib.get(key, "0"))
            except ValueError as exc:
                raise ReportError(f"Invalid {key} count in {path.name}") from exc
            if value < 0:
                raise ReportError(f"Negative {key} count in {path.name}")
            totals[key] += value
        try:
            duration = float(suite.attrib.get("time", "0"))
        except ValueError as exc:
            raise ReportError(f"Invalid duration in {path.name}") from exc
        if not math.isfinite(duration) or duration < 0:
            raise ReportError(f"Invalid duration in {path.name}")
        durations.append(duration)
    totals["duration_seconds"] = round(sum(durations), 3)
    totals["status"] = (
        "FAIL"
        if totals["failures"] or totals["errors"]
        else "BLOCKED"
        if totals["tests"] == 0 or totals["skipped"] > 0
        else "PASS"
    )
    return totals


def _test_result_evidence(
    artifact_root: Path, checks: list[dict[str, Any]]
) -> dict[str, Any]:
    output = {}
    for name, filename in TEST_RESULT_FILES.items():
        check = next((row for row in checks if row["name"] == name), None)
        path = next(artifact_root.rglob(filename), None)
        if path is None:
            output[name] = {
                "status": check["status"] if check else "BLOCKED",
                "reason": "Structured host test results are missing",
            }
            continue
        try:
            output[name] = {
                **_read_test_results(path),
                "status": check["status"] if check else "BLOCKED",
                "artifact_sha256": _sha256(path),
                "evidence_origin": filename,
            }
        except ReportError as exc:
            output[name] = {"status": "BLOCKED", "reason": str(exc)}
    return output


def _coverage(targets: list[dict[str, Any]], dimension: str) -> list[dict[str, Any]]:
    buckets: dict[str, list[dict[str, Any]]] = {}
    for target in targets:
        key = target.get(dimension)
        if not isinstance(key, str) or not key:
            key = "unknown"
        buckets.setdefault(key, []).append(target)
    result = []
    for key, rows in sorted(buckets.items()):
        count = {status: sum(row.get("status") == status for row in rows) for status in STATUS_NAMES}
        result.append(
            {
                "name": key,
                "total": len(rows),
                "passed": count["PASS"],
                "failed": count["FAIL"],
                "blocked": count["BLOCKED"],
                "not_run": count["NOT_RUN"] + count["UNSUPPORTED"],
                "report_only": count["REPORT_ONLY"],
            }
        )
    return result


def _footprint_comparisons(
    current: list[dict[str, Any]], previous: dict[str, Any] | None
) -> tuple[dict[str, Any], list[str]]:
    if previous is None:
        return {"status": "INITIAL_BASELINE", "targets": []}, []
    old_targets = {
        target.get("target_name"): target
        for target in previous.get("coverage", {}).get("targets", [])
        if isinstance(target, dict) and "nightly" in target.get("ci_sources", [])
    }
    items = []
    newly = {"passed": [], "failed": [], "blocked": []}
    for target in current:
        if "nightly" not in target.get("ci_sources", []):
            continue
        name = target["target_name"]
        old = old_targets.get(name)
        if old is None:
            status = target.get("status")
            if status in ("PASS", "FAIL", "BLOCKED"):
                newly[{"PASS": "passed", "FAIL": "failed", "BLOCKED": "blocked"}[status]].append(name)
            items.append(
                {
                    "target": name,
                    "status": "BLOCKED",
                    "reason": "Target is new to the previous report; no baseline measurement exists",
                }
            )
            continue
        old_status, new_status = old.get("status"), target.get("status")
        if old_status != new_status and new_status in ("PASS", "FAIL", "BLOCKED"):
            newly[{"PASS": "passed", "FAIL": "failed", "BLOCKED": "blocked"}[new_status]].append(name)
        before = old.get("resource_usage")
        after = target.get("resource_usage")
        row: dict[str, Any] = {
            "target": name,
            "status": "BLOCKED",
            "reason": None,
            "blocked": [],
        }
        old_boot = old.get("qemu_version")
        new_boot = target.get("qemu_version")
        config_fields = (
            "architecture",
            "board",
            "memory_profile",
            "execution_profile",
            "personality",
            "requested_cpu_count",
        )
        mismatch = [
            field
            for field in config_fields
            if old.get(field) != target.get(field)
        ]
        if mismatch:
            reason = "Target configuration differs: " + ", ".join(mismatch)
            row["reason"] = reason
            row["blocked"].append(reason)
        elif not isinstance(before, dict) or not isinstance(after, dict):
            reason = "Footprint evidence is missing from one or both runs"
            row["reason"] = reason
            row["blocked"].append(reason)
        elif not isinstance(old_boot, str) or not isinstance(new_boot, str) or old_boot != new_boot:
            reason = "QEMU versions differ or are unavailable"
            row["reason"] = reason
            row["blocked"].append(reason)
        else:
            before_config = before.get("configuration") if isinstance(before, dict) else None
            after_config = after.get("configuration") if isinstance(after, dict) else None
            if not isinstance(before_config, dict) or not isinstance(after_config, dict):
                row["blocked"].append("configuration is missing")
            else:
                if before_config.get("compiler") != after_config.get("compiler"):
                    row["blocked"].append(
                        "compiler mismatch: "
                        + str(before_config.get("compiler"))
                        + " vs "
                        + str(after_config.get("compiler"))
                    )
                if before_config.get("toolchain") != after_config.get("toolchain"):
                    row["blocked"].append(
                        "toolchain mismatch: "
                        + str(before_config.get("toolchain"))
                        + " vs "
                        + str(after_config.get("toolchain"))
                    )
            if row["blocked"]:
                row["reason"] = "; ".join(row["blocked"])
                row["status"] = "BLOCKED"
                items.append(row)
                continue
            try:
                from tools.build.elf_measurement import compare_footprint_measurements

                comparison = compare_footprint_measurements(before, after)
                row.update(comparison)
                row["comparison_status"] = comparison.get("status", "BLOCKED")
                row["status"] = (
                    "REPORT_ONLY"
                    if comparison.get("status") in ("PASS", "FAIL")
                    else "BLOCKED"
                )
                row["blocked"] = list(comparison.get("blocked", comparison.get("exceeded", [])))
                row["reason"] = "; ".join(row["blocked"]) or None
                row["baseline_configuration"] = before.get("configuration")
                row["candidate_configuration"] = after.get("configuration")
                before_boot = before.get("boot_image")
                after_boot = after.get("boot_image")
                before_headroom = (
                    before_boot.get("remaining_headroom_bytes")
                    if isinstance(before_boot, dict)
                    else None
                )
                after_headroom = (
                    after_boot.get("remaining_headroom_bytes")
                    if isinstance(after_boot, dict)
                    else None
                )
                row["boot_headroom_delta_bytes"] = (
                    after_headroom - before_headroom
                    if isinstance(before_headroom, int) and isinstance(after_headroom, int)
                    else None
                )
            except (ImportError, TypeError, ValueError) as exc:
                row["reason"] = f"Existing footprint comparator could not compare reports: {exc}"
        items.append(row)
    for values in newly.values():
        values.sort()
    return {
        "status": "COMPARED" if items else "NO_COMPARABLE_TARGETS",
        "targets": items,
        "transitions": newly,
    }, []


def _bench_comparisons(
    current_dir: Path,
    previous_dir: Path | None,
    current_revision: str | None = None,
    previous_revision: str | None = None,
) -> list[dict[str, Any]]:
    if previous_dir is None:
        return []
    old_path = next(previous_dir.rglob("smp_bench.json"), None)
    new_path = next(current_dir.rglob("smp_bench.json"), None)
    if old_path is None or new_path is None:
        return [{"status": "BLOCKED", "reason": "SMP benchmark report missing"}]
    try:
        before, after = _read_json(old_path), _read_json(new_path)
        if (
            previous_revision
            and before.get("commit") != previous_revision
        ) or (current_revision and after.get("commit") != current_revision):
            return [
                {
                    "status": "BLOCKED",
                    "reason": "SMP benchmark commit does not match its qualification report revision",
                }
            ]
        old_targets = {
            (row.get("target"), row.get("cpus")): row
            for row in before.get("results", [])
            if isinstance(row, dict)
        }
        rows = []
        from tools.bench.run_bench_diff import compare

        for current in after.get("results", []):
            key = (current.get("target"), current.get("cpus"))
            baseline = old_targets.get(key)
            identity = ("host", "instructions", "scope")
            if baseline is None:
                continue
            if (
                any(before.get(field) != after.get(field) for field in identity)
                or baseline.get("boots") != current.get("boots")
            ):
                rows.append(
                    {
                        "target": current.get("target"),
                        "cpus": current.get("cpus"),
                        "status": "BLOCKED",
                        "reason": "Host, CPU count, boot count, timing mode, or workload differs",
                    }
                )
                continue
            qemu_old = _qemu_version_for_arch(previous_dir, str(current.get("target", "")))
            qemu_new = _qemu_version_for_arch(current_dir, str(current.get("target", "")))
            if not qemu_old or qemu_old != qemu_new:
                rows.append(
                    {
                        "target": current.get("target"),
                        "cpus": current.get("cpus"),
                        "status": "BLOCKED",
                        "reason": "QEMU version differs or is unavailable",
                    }
                )
                continue
            old_ops = baseline.get("operations", {})
            new_ops = current.get("operations", {})
            if (
                not isinstance(old_ops, dict)
                or not isinstance(new_ops, dict)
                or not old_ops
                or set(old_ops) != set(new_ops)
            ):
                rows.append(
                    {
                        "target": current.get("target"),
                        "cpus": current.get("cpus"),
                        "status": "BLOCKED",
                        "reason": "Benchmark operation set differs or is unavailable",
                    }
                )
                continue
            old_samples = {
                op: values.get("median_of_boots_ns", [values.get("median_ns")])
                for op, values in old_ops.items()
            }
            new_samples = {
                op: values.get("median_of_boots_ns", [values.get("median_ns")])
                for op, values in new_ops.items()
            }
            before_runs = [
                {op: samples[index] for op, samples in old_samples.items() if index < len(samples)}
                for index in range(max((len(v) for v in old_samples.values()), default=0))
            ]
            after_runs = [
                {op: samples[index] for op, samples in new_samples.items() if index < len(samples)}
                for index in range(max((len(v) for v in new_samples.values()), default=0))
            ]
            rows.append(
                {
                    "target": current.get("target"),
                    "cpus": current.get("cpus"),
                    "qemu_version": qemu_new,
                    "status": "REPORT_ONLY",
                    "reason": "Informational delta only; no performance threshold is configured",
                    "operations": compare(before_runs, after_runs, float("inf"))
                    if before_runs and after_runs
                    else {},
                }
            )
        return rows
    except (OSError, ReportError, ImportError, ValueError, TypeError) as exc:
        return [{"status": "BLOCKED", "reason": f"Benchmark comparison unavailable: {exc}"}]


def _performance_evidence(artifacts: Path, checks: list[dict[str, Any]]) -> dict[str, Any]:
    result: dict[str, Any] = {}
    for name in ("hmem", "smp"):
        filename = "hmem_bench.json" if name == "hmem" else "smp_bench.json"
        found = sorted(artifacts.rglob(filename))
        check = next((row for row in checks if row["name"] == name), None)
        if len(found) != 1:
            result[name] = {
                "status": "BLOCKED" if check and check["status"] == "PASS" else (
                    check["status"] if check else "BLOCKED"
                ),
                "reason": "Missing or duplicate structured benchmark evidence",
                "measurements": None,
            }
            continue
        try:
            data = _read_json(found[0])
            result[name] = {
                "status": check["status"] if check else "BLOCKED",
                "measurements": data,
                "artifact_sha256": _sha256(found[0]),
                "evidence_origin": str(found[0].name),
            }
        except ReportError as exc:
            result[name] = {
                "status": "BLOCKED",
                "reason": str(exc),
                "measurements": None,
            }
    return result


def _qemu_version_for_arch(root: Path, target_name: str) -> str | None:
    arch = "x86_64" if target_name.startswith("x86_64_") else target_name.split("_", 1)[0]
    for path in root.rglob("emulator-versions.json"):
        try:
            versions = _read_json(path).get("qemu_versions")
        except ReportError:
            continue
        if isinstance(versions, dict) and isinstance(versions.get(arch), str):
            return versions[arch]
    for path in root.rglob("qemu-evidence.json"):
        try:
            evidence = _read_json(path)
        except ReportError:
            continue
        if evidence.get("target_name") == target_name:
            value = evidence.get("qemu_version")
            return value if isinstance(value, str) else None
    return None


def _jsonable_float(value: Any) -> Any:
    if isinstance(value, float) and not (float("-inf") < value < float("inf")):
        return None
    if isinstance(value, dict):
        return {key: _jsonable_float(item) for key, item in value.items()}
    if isinstance(value, list):
        return [_jsonable_float(item) for item in value]
    return value


def _markdown(report: dict[str, Any]) -> str:
    def safe(value: Any) -> str:
        text = str(value if value is not None else "unknown")
        return (
            text.replace("&", "&amp;")
            .replace("<", "&lt;")
            .replace(">", "&gt;")
            .replace("\\", "\\\\")
            .replace("|", "\\|")
            .replace("`", "\\`")
            .replace("\n", " ")
        )

    counts = report["counts"]
    run = report["run"]
    lines = [
        "# Bharat-OS Engineering Qualification",
        "",
        f"**{report['overall_status']}** · `{safe(run.get('revision'))}` · "
        f"{safe(run.get('branch'))} · run {safe(run.get('workflow_run_id'))}/"
        f"{safe(run.get('workflow_run_attempt'))}",
        "",
        f"Started: {safe(run.get('qualification_timestamp'))} · "
        f"Duration: {safe(run.get('duration_seconds'))} seconds · "
        f"Evidence: {safe(report.get('evidence_origin'))}",
        "",
        "| Passed | Failed | Blocked | Not run | Unsupported | Report only |",
        "|---:|---:|---:|---:|---:|---:|",
        f"| {counts['PASS']} | {counts['FAIL']} | {counts['BLOCKED']} | "
        f"{counts['NOT_RUN']} | {counts['UNSUPPORTED']} | {counts['REPORT_ONLY']} |",
        "",
        "## Architecture qualification",
        "",
        "| Architecture | Passed | Failed | Blocked | Not run | Expected targets |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    for item in report["coverage"]["architecture"]:
        lines.append(
            f"| {safe(ARCH_NAMES.get(item['name'], item['name']))} | {item['passed']} | "
            f"{item['failed']} | {item['blocked']} | {item['not_run']} | {item['total']} |"
        )
    lines.extend(["", "## Gate results", "", "| Check | Category | Status | Reason |", "|---|---|---|---|"])
    for check in report["checks"]:
        lines.append(
            f"| `{safe(check['name'])}` | {safe(check['category'])} | "
            f"**{safe(check['status'])}** | {safe(check.get('reason') or '')} |"
        )
    lines.extend(["", "## Host test results", "", "| Suite | Status | Tests | Failures | Errors | Skipped | Duration (s) |", "|---|---|---:|---:|---:|---:|---:|"])
    for name, result in report["host_test_results"].items():
        lines.append(
            f"| {safe(name.upper())} | {safe(result.get('status'))} | "
            f"{safe(result.get('tests'))} | {safe(result.get('failures'))} | "
            f"{safe(result.get('errors'))} | {safe(result.get('skipped'))} | "
            f"{safe(result.get('duration_seconds'))} |"
        )
    lines.extend(["", "## Product and profile coverage", ""])
    for label, key in (
        ("Product profiles", "product_profile"),
        ("Memory profiles", "memory_profile"),
        ("Execution profiles", "execution_profile"),
        ("Personalities", "personality"),
    ):
        lines.extend([f"### {label}", "", "| Profile | Passed | Failed | Blocked | Not run | Targets |", "|---|---:|---:|---:|---:|---:|"])
        for item in report["coverage"][key]:
            lines.append(
                f"| {safe(item['name'])} | {item['passed']} | {item['failed']} | "
                f"{item['blocked']} | {item['not_run']} | {item['total']} |"
            )
        lines.append("")
    lines.extend(
        [
            "## Target resource and CPU evidence",
            "",
            "| Target | Status | Boot | CPU count | SMP failed-mask | Board | Product | Architecture | CPUs requested / observed | Kernel ELF | Text / data / BSS | Physical RAM / capacity | RAM headroom | Flash use / capacity | Flash headroom | Per-CPU bytes | Boot headroom |",
            "|---|---|---|---|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|",
        ]
    )
    for target in report["coverage"]["targets"]:
        usage = target.get("resource_usage") or {}
        boot = usage.get("boot_image") if isinstance(usage, dict) else None
        resource_metrics = usage.get("resource_metrics", {}) if isinstance(usage, dict) else {}
        boot_headroom = (
            boot.get("remaining_headroom_bytes") if isinstance(boot, dict) else None
        )
        sections = usage.get("sections_breakdown", {}) if isinstance(usage, dict) else {}
        lines.append(
            f"| `{safe(target['target_name'])}` | {safe(target['status'])} | "
            f"{safe(target.get('boot_status'))} | {safe(target.get('cpu_status'))} | "
            f"{safe(target.get('smp_failure_status'))} | "
            f"{safe(target.get('board'))} | {safe(target.get('product_profile'))} | "
            f"{safe(target.get('architecture'))} | "
            f"{safe(target.get('requested_cpu_count'))} / {safe(target.get('observed_cpu_count'))} | "
            f"{safe(usage.get('kernel_elf_file_bytes'))} | "
            f"{safe(sections.get('text_bytes'))} / {safe(sections.get('data_bytes'))} / "
            f"{safe(sections.get('bss_bytes'))} | "
            f"{safe(usage.get('physically_occupied_ram_bytes'))} / "
            f"{safe(usage.get('ram_capacity_bytes'))} | "
            f"{safe(usage.get('ram_headroom_bytes'))} | "
            f"{safe(usage.get('flash_storage_bytes'))} / "
            f"{safe(usage.get('flash_capacity_bytes'))} | "
            f"{safe(usage.get('flash_headroom_bytes'))} | "
            f"{safe(resource_metrics.get('per_cpu_storage_bytes', usage.get('per_cpu_storage_bytes')))} | "
            f"{safe(boot_headroom)} |"
        )
    lines.extend(["", "## Historical comparison", ""])
    history = report["historical_comparison"]
    lines.append(f"Status: **{safe(history.get('status'))}**")
    transitions = history.get("transitions", {})
    if transitions:
        lines.append(
            "- Newly passed: "
            + (", ".join(f"`{safe(name)}`" for name in transitions.get("passed", [])) or "none")
        )
        lines.append(
            "- Newly failed: "
            + (", ".join(f"`{safe(name)}`" for name in transitions.get("failed", [])) or "none")
        )
        lines.append(
            "- Newly blocked: "
            + (", ".join(f"`{safe(name)}`" for name in transitions.get("blocked", [])) or "none")
        )
    for row in history.get("targets", []):
        detail = row.get("reason")
        if not detail:
            deltas = row.get("deltas")
            headroom_delta = row.get("boot_headroom_delta_bytes")
            detail = f"footprint deltas: {deltas}" if deltas else ""
            if headroom_delta is not None:
                detail += f"; boot headroom delta: {headroom_delta} bytes"
        lines.append(
            f"- `{safe(row.get('target'))}`: {safe(row.get('status'))}; "
            f"{safe(detail or '')}"
        )
    if not history.get("targets") and history.get("status") == "INITIAL_BASELINE":
        lines.append("- No prior comparable report is available; this run is an initial baseline.")
    elif not history.get("targets"):
        lines.append(f"- No comparable target result: {safe(history.get('reason') or history.get('status'))}.")
    lines.extend(["", "## Performance comparison", ""])
    for benchmark in ("hmem", "smp"):
        evidence = report["performance_evidence"].get(benchmark, {})
        measurements = evidence.get("measurements")
        rows = measurements.get("results", []) if isinstance(measurements, dict) else []
        lines.append(
            f"- **{benchmark.upper()} evidence:** {safe(evidence.get('status'))}; "
            f"{len(rows)} measurement configurations."
        )
        if benchmark == "smp" and isinstance(measurements, dict):
            lines.append(f"  Timing scope: {safe(measurements.get('scope'))}.")
    if report["performance_comparison"]:
        for row in report["performance_comparison"]:
            operations = row.get("operations", {})
            sample = ", ".join(
                f"{safe(name)} {safe(values.get('ratio'))}x"
                for name, values in sorted(operations.items())
            ) if isinstance(operations, dict) else ""
            lines.append(
                f"- `{safe(row.get('target'))}` ({safe(row.get('cpus'))} CPUs): "
                f"{safe(row.get('status'))} — {safe(row.get('reason') or sample)}"
            )
    else:
        lines.append("No prior comparable benchmark report was available.")
    lines.extend(["", "## Limitations", ""])
    for item in report["limitations"]:
        lines.append(f"- {safe(item)}")
    if not report["limitations"]:
        lines.append("- None reported.")
    return "\n".join(lines) + "\n"


def _html(report: dict[str, Any]) -> str:
    esc = lambda value: html.escape(str(value if value is not None else "unknown"), quote=True)
    counts = report["counts"]
    total = max(sum(counts.values()), 1)
    colors = {"PASS": "#12805c", "FAIL": "#c43d4d", "BLOCKED": "#d69a32",
              "NOT_RUN": "#64748b", "UNSUPPORTED": "#805ad5", "REPORT_ONLY": "#3182ce"}
    segments = "".join(
        f'<span style="width:{counts[key] / total * 100:.3f}%;background:{colors[key]}" '
        f'aria-label="{key}: {counts[key]}"></span>'
        for key in STATUS_NAMES
        if counts[key]
    )

    def status_class(status: str) -> str:
        return status.lower().replace("_", "-")

    arch_rows = []
    for item in report["coverage"]["architecture"]:
        passed_ratio = (item["passed"] / item["total"] * 100) if item["total"] else 0
        arch_rows.append(
            f'<tr><th scope="row">{esc(ARCH_NAMES.get(item["name"], item["name"]))}</th>'
            f'<td><div class="bar" role="img" aria-label="{item["passed"]} passed of '
            f'{item["total"]}"><span style="width:{passed_ratio:.2f}%;'
            f'background:{colors["PASS"]}"></span></div></td>'
            f'<td>{item["passed"]}/{item["total"]}</td></tr>'
        )
    checks = "".join(
        f'<tr><th scope="row">{esc(item["name"])}</th>'
        f'<td class="status {status_class(item["status"])}">{esc(item["status"])}</td>'
        f'<td>{esc(item.get("reason") or "")}</td></tr>'
        for item in report["checks"]
    )
    test_rows = "".join(
        f'<tr><th scope="row">{esc(name.upper())}</th>'
        f'<td class="status {status_class(result.get("status", "BLOCKED"))}">'
        f'{esc(result.get("status"))}</td><td>{esc(result.get("tests"))}</td>'
        f'<td>{esc(result.get("failures"))}</td><td>{esc(result.get("errors"))}</td>'
        f'<td>{esc(result.get("skipped"))}</td><td>{esc(result.get("duration_seconds"))}</td></tr>'
        for name, result in report["host_test_results"].items()
    )
    target_rows = []
    for item in report["coverage"]["targets"]:
        usage = item.get("resource_usage") or {}
        boot = usage.get("boot_image") if isinstance(usage, dict) else None
        resource_metrics = usage.get("resource_metrics", {}) if isinstance(usage, dict) else {}
        headroom = boot.get("remaining_headroom_bytes") if isinstance(boot, dict) else None
        target_rows.append(
            f'<tr><th scope="row">{esc(item["target_name"])}</th>'
            f'<td class="status {status_class(item["status"])}">{esc(item["status"])}</td>'
            f'<td class="status {status_class(item.get("boot_status", "BLOCKED"))}">'
            f'{esc(item.get("boot_status"))}</td>'
            f'<td class="status {status_class(item.get("cpu_status", "BLOCKED"))}">'
            f'{esc(item.get("cpu_status"))}</td>'
            f'<td class="status {status_class(item.get("smp_failure_status", "NOT_RUN"))}">'
            f'{esc(item.get("smp_failure_status"))}</td>'
            f'<td>{esc(item.get("architecture"))}</td>'
            f'<td>{esc(item.get("board"))}</td>'
            f'<td>{esc(item.get("product_profile"))}</td>'
            f'<td>{esc(item.get("memory_profile"))}</td>'
            f'<td>{esc(item.get("execution_profile"))}</td>'
            f'<td>{esc(item.get("personality"))}</td>'
            f'<td>{esc(item.get("requested_cpu_count"))} / '
            f'{esc(item.get("observed_cpu_count"))}</td>'
            f'<td>{esc(usage.get("kernel_elf_file_bytes"))}</td>'
            f'<td>{esc((usage.get("sections_breakdown") or {}).get("text_bytes"))} / '
            f'{esc((usage.get("sections_breakdown") or {}).get("data_bytes"))} / '
            f'{esc((usage.get("sections_breakdown") or {}).get("bss_bytes"))}</td>'
            f'<td>{esc(usage.get("physically_occupied_ram_bytes"))} / '
            f'{esc(usage.get("ram_capacity_bytes"))}</td>'
            f'<td>{esc(usage.get("ram_headroom_bytes"))}</td>'
            f'<td>{esc(usage.get("flash_storage_bytes"))} / '
            f'{esc(usage.get("flash_capacity_bytes"))}</td>'
            f'<td>{esc(usage.get("flash_headroom_bytes"))}</td>'
            f'<td>{esc(resource_metrics.get("per_cpu_storage_bytes", usage.get("per_cpu_storage_bytes")))}</td>'
            f'<td>{esc(headroom)}</td></tr>'
        )
    limitations = "".join(f"<li>{esc(value)}</li>" for value in report["limitations"])
    history = report["historical_comparison"]
    transitions = history.get("transitions", {})
    transition_html = "".join(
        f"<p>Newly {label}: {esc(', '.join(transitions.get(key, [])) or 'none')}</p>"
        for key, label in (
            ("passed", "passed"),
            ("failed", "failed"),
            ("blocked", "blocked"),
        )
    )
    history_rows = "".join(
        f'<tr><th scope="row">{esc(item.get("target"))}</th>'
        f'<td class="status {status_class(item.get("status", "BLOCKED"))}">'
        f'{esc(item.get("status"))}</td><td>{esc(item.get("reason") or item.get("deltas"))}'
        f'{("; boot headroom delta: " + esc(item.get("boot_headroom_delta_bytes")) + " bytes") if item.get("boot_headroom_delta_bytes") is not None else ""}</td></tr>'
        for item in report["historical_comparison"].get("targets", [])
    )
    performance_rows = []
    for benchmark in ("hmem", "smp"):
        evidence = report["performance_evidence"].get(benchmark, {})
        measurements = evidence.get("measurements")
        results = measurements.get("results", []) if isinstance(measurements, dict) else []
        performance_rows.append(
            f'<tr><th scope="row">{esc(benchmark.upper())}</th>'
            f'<td class="status {status_class(evidence.get("status", "BLOCKED"))}">'
            f'{esc(evidence.get("status"))}</td><td>{len(results)} measurement configurations</td></tr>'
        )
    performance_comparison_rows = []
    for row in report["performance_comparison"]:
        operations = row.get("operations")
        summary = (
            "; ".join(
                f"{esc(name)}: {esc(values.get('ratio'))}x"
                for name, values in sorted(operations.items())
            )
            if isinstance(operations, dict)
            else ""
        )
        performance_comparison_rows.append(
            f'<tr><th scope="row">{esc(row.get("target"))} / '
            f'{esc(row.get("cpus"))} CPUs</th>'
            f'<td class="status {status_class(row.get("status", "BLOCKED"))}">'
            f'{esc(row.get("status"))}</td><td>{esc(row.get("reason") or summary)}</td></tr>'
        )
    title = "Bharat-OS Engineering Qualification"
    return f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{title}</title>
<style>
:root{{color-scheme:dark;--bg:#111827;--panel:#1f2937;--line:#374151;--text:#f3f4f6;--muted:#cbd5e1}}
*{{box-sizing:border-box}}body{{margin:0;background:var(--bg);color:var(--text);font:16px/1.5 system-ui,sans-serif}}
main{{max-width:1180px;margin:auto;padding:2rem 1rem}}h1,h2{{line-height:1.2}}h2{{margin-top:2rem}}
.panel{{background:var(--panel);border:1px solid var(--line);border-radius:1rem;padding:1.25rem;margin:1rem 0}}
.muted{{color:var(--muted)}}.cards{{display:grid;grid-template-columns:repeat(auto-fit,minmax(130px,1fr));gap:.6rem}}
.card{{padding:.8rem;border-radius:.6rem;background:#111827}}.card strong{{display:block;font-size:1.6rem}}
.pass{{color:#34d399}}.fail{{color:#fb7185}}.blocked{{color:#fb923c}}.not-run{{color:#cbd5e1}}
.unsupported{{color:#c4b5fd}}.report-only{{color:#60a5fa}}.status{{font-weight:700}}
.distribution{{display:flex;height:12px;border-radius:20px;overflow:hidden;margin-top:1rem}}
.distribution span{{display:block}}.bar{{height:14px;background:#111827;border-radius:20px;overflow:hidden;min-width:100px}}
.bar span{{display:block;height:100%;border-radius:inherit}}table{{border-collapse:collapse;width:100%;margin:.5rem 0 1rem}}
th,td{{padding:.55rem .65rem;text-align:left;border-bottom:1px solid var(--line);vertical-align:top}}
th{{font-weight:650}}.scroll{{overflow-x:auto}}code{{overflow-wrap:anywhere}}@media(max-width:650px){{main{{padding:1rem .65rem}}}}
</style></head><body><main>
<h1>{title}</h1>
<p class="muted">{esc(report["run"].get("branch"))} · revision <code>{esc(report["run"].get("revision"))}</code> ·
run {esc(report["run"].get("workflow_run_id"))} attempt {esc(report["run"].get("workflow_run_attempt"))} ·
{esc(report["run"].get("qualification_timestamp"))} · {esc(report["run"].get("duration_seconds"))} seconds</p>
<section class="panel" aria-labelledby="summary"><h2 id="summary">Qualification summary:
<span class="status {status_class(report["overall_status"])}">{esc(report["overall_status"])}</span></h2>
<div class="cards">{''.join(f'<div class="card"><span>{esc(key.replace("_", " ").title())}</span><strong class="{status_class(key)}">{counts[key]}</strong></div>' for key in STATUS_NAMES)}</div>
<div class="distribution" role="img" aria-label="Status distribution">{segments}</div>
<p class="muted">Expected Gate 4 targets: {report["expected_target_count"]}; target evidence received: {report["observed_target_count"]}.</p></section>
<section class="panel"><h2>Architecture qualification</h2><div class="scroll"><table><thead><tr><th scope="col">Architecture</th><th scope="col">Coverage</th><th scope="col">Passed / expected</th></tr></thead><tbody>{''.join(arch_rows)}</tbody></table></div></section>
<section class="panel"><h2>Qualification checks</h2><div class="scroll"><table><thead><tr><th scope="col">Check</th><th scope="col">Status</th><th scope="col">Reason</th></tr></thead><tbody>{checks}</tbody></table></div></section>
<section class="panel"><h2>Host test results</h2><div class="scroll"><table><thead><tr><th scope="col">Suite</th><th scope="col">Status</th><th scope="col">Tests</th><th scope="col">Failures</th><th scope="col">Errors</th><th scope="col">Skipped</th><th scope="col">Duration (s)</th></tr></thead><tbody>{test_rows}</tbody></table></div></section>
<section class="panel"><h2>Target configuration and resources</h2><div class="scroll"><table><thead><tr><th scope="col">Target</th><th scope="col">Status</th><th scope="col">Boot</th><th scope="col">CPU count</th><th scope="col">SMP failed-mask</th><th scope="col">Arch</th><th scope="col">Board</th><th scope="col">Product profile</th><th scope="col">Memory</th><th scope="col">Execution</th><th scope="col">Personality</th><th scope="col">CPUs requested / observed</th><th scope="col">ELF bytes</th><th scope="col">Text / data / BSS</th><th scope="col">Physical RAM / capacity</th><th scope="col">RAM headroom</th><th scope="col">Flash use / capacity</th><th scope="col">Flash headroom</th><th scope="col">Per-CPU bytes</th><th scope="col">Boot headroom bytes</th></tr></thead><tbody>{''.join(target_rows)}</tbody></table></div>
<p class="muted">Unknown resource values are shown as unknown. Report-only measurements do not imply an approved budget.</p></section>
<section class="panel"><h2>Historical comparison</h2><p>{esc(report["historical_comparison"].get("status"))}</p>
{transition_html}
<div class="scroll"><table><thead><tr><th scope="col">Target</th><th scope="col">Status</th><th scope="col">Comparison evidence</th></tr></thead><tbody>{history_rows}</tbody></table></div>
<p>Performance comparisons are informational and limited to matching benchmark workload, host, CPU count, settings, and emulator.</p></section>
<section class="panel"><h2>Performance evidence</h2><div class="scroll"><table><thead><tr><th scope="col">Benchmark</th><th scope="col">Status</th><th scope="col">Measurements</th></tr></thead><tbody>{''.join(performance_rows)}</tbody></table></div>
<h3>Historical performance deltas</h3><div class="scroll"><table><thead><tr><th scope="col">Target / CPU count</th><th scope="col">Status</th><th scope="col">Comparison</th></tr></thead><tbody>{''.join(performance_comparison_rows)}</tbody></table></div>
<p class="muted">QEMU performance results are software-overhead indicators, not hardware performance claims.</p></section>
<section class="panel"><h2>Limitations and evidence gaps</h2><ul>{limitations or "<li>None reported.</li>"}</ul></section>
</main></body></html>
"""


def _summary(report: dict[str, Any]) -> dict[str, Any]:
    return {
        "schema_version": report["schema_version"],
        "overall_status": report["overall_status"],
        "run": report["run"],
        "counts": report["counts"],
        "expected_target_count": report["expected_target_count"],
        "observed_target_count": report["observed_target_count"],
        "failed_targets": [
            row["target_name"]
            for row in report["coverage"]["targets"]
            if row["status"] == "FAIL"
        ],
        "blocked_targets": [
            row["target_name"]
            for row in report["coverage"]["targets"]
            if row["status"] == "BLOCKED"
        ],
        "limitations": report["limitations"],
    }


def _actions_summary(report: dict[str, Any]) -> str:
    def safe(value: Any) -> str:
        return (
            str(value if value is not None else "unknown")
            .replace("&", "&amp;")
            .replace("<", "&lt;")
            .replace(">", "&gt;")
            .replace("\\", "\\\\")
            .replace("|", "\\|")
            .replace("`", "\\`")
            .replace("\n", " ")
        )

    run = report["run"]
    lines = [
        "## Qualification summary",
        "",
        f"**{safe(report['overall_status'])}** · `{safe(run.get('revision'))}` · "
        f"{safe(run.get('branch'))} · run {safe(run.get('workflow_run_id'))}/"
        f"{safe(run.get('workflow_run_attempt'))}",
        "",
        f"Targets: {report['observed_target_count']}/{report['expected_target_count']} evidence received.",
        "",
        "| Architecture | Pass | Fail | Blocked | Not run |",
        "|---|---:|---:|---:|---:|",
    ]
    for architecture in report["coverage"]["architecture"]:
        name = ARCH_NAMES.get(architecture["name"], architecture["name"])
        lines.append(
            f"| {safe(name)} | {architecture['passed']} | {architecture['failed']} | "
            f"{architecture['blocked']} | {architecture['not_run']} |"
        )
    lines.extend(["", "### Test results", ""])
    gate_checks = [
        check for check in report["checks"] if check.get("category") == "gate"
    ]
    for check in gate_checks:
        detail = (
            f": {safe(check.get('reason'))}"
            if check["status"] != "PASS" and check.get("reason")
            else ""
        )
        lines.append(
            f"- **{safe(check['status'])}** `{safe(check['name'])}`{detail}"
        )
    if not gate_checks:
        lines.append("- No mandatory test results were received.")
    other_incomplete = [
        check
        for check in report["checks"]
        if check.get("category") not in ("gate", "architecture-target", "boot", "smp")
        and check["status"] != "PASS"
    ]
    for check in other_incomplete:
        lines.append(
            f"- **{safe(check['status'])}** `{safe(check['name'])}`: "
            f"{safe(check.get('reason') or 'No detail recorded')}"
        )
    failed_targets = [
        row["target_name"]
        for row in report["coverage"]["targets"]
        if row["status"] == "FAIL"
    ]
    blocked_targets = [
        row["target_name"]
        for row in report["coverage"]["targets"]
        if row["status"] == "BLOCKED"
    ]
    lines.extend(["", "### Failed and blocked targets", ""])
    lines.append(
        "- Failed: "
        + (", ".join(f"`{safe(name)}`" for name in failed_targets) or "none")
    )
    lines.append(
        "- Blocked: "
        + (", ".join(f"`{safe(name)}`" for name in blocked_targets) or "none")
    )
    if report["historical_comparison"].get("targets"):
        lines.extend(["", "### Resource comparison", ""])
        for item in report["historical_comparison"]["targets"]:
            deltas = item.get("deltas")
            if deltas or item.get("boot_headroom_delta_bytes") is not None:
                details = []
                if deltas:
                    details.append(f"footprint deltas `{safe(deltas)}`")
                if item.get("boot_headroom_delta_bytes") is not None:
                    details.append(
                        f"boot headroom delta `{safe(item['boot_headroom_delta_bytes'])}` bytes"
                    )
                lines.append(
                    f"- `{safe(item.get('target'))}`: " + "; ".join(details)
                )
    else:
        lines.extend(
            [
                "",
                f"Historical comparison: **{safe(report['historical_comparison'].get('status'))}**.",
            ]
        )
    return "\n".join(lines) + "\n"


def _history_reports(history_dir: Path | None) -> list[tuple[Path, dict[str, Any]]]:
    if history_dir is None or not history_dir.is_dir():
        return []
    reports = []
    for path in sorted(history_dir.rglob("qualification-report.json")):
        try:
            value = _read_json(path)
        except ReportError:
            continue
        if isinstance(value.get("run"), dict):
            reports.append((path.parent, value))
    return sorted(
        reports,
        key=lambda item: str(item[1].get("run", {}).get("qualification_timestamp", "")),
        reverse=True,
    )


def _render_history_site(site: Path, reports: list[tuple[Path, dict[str, Any]]]) -> None:
    history = site / "history"
    history.mkdir(parents=True, exist_ok=True)
    rows = []
    deduplicated = {}
    for folder, report in reports:
        run = report.get("run", {})
        run_id = re.sub(r"[^A-Za-z0-9_-]", "", str(run.get("workflow_run_id", "unknown")))
        if not run_id:
            continue
        deduplicated.setdefault(run_id, (folder, report))
    for run_id, (folder, report) in sorted(
        deduplicated.items(),
        key=lambda item: str(
            item[1][1].get("run", {}).get("qualification_timestamp", "")
        ),
        reverse=True,
    ):
        run = report.get("run", {})
        destination = history / run_id
        destination.mkdir(parents=True, exist_ok=True)
        _copy_file(folder / "qualification-report.html", destination / "index.html")
        rows.append(
            f'<tr><td><a href="{html.escape(run_id, quote=True)}/index.html">'
            f'{html.escape(str(run.get("qualification_timestamp", "unknown")))}</a></td>'
            f'<td>{html.escape(str(report.get("overall_status", "BLOCKED")))}</td>'
            f'<td>{html.escape(str(run.get("revision", "unknown")))}</td></tr>'
        )
    page = (
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Qualification history</title><body><main><h1>Bharat-OS qualification history</h1>"
        "<p><a href=\"../index.html\">Latest qualification</a></p>"
        "<table><thead><tr><th>Run</th><th>Status</th><th>Revision</th></tr></thead>"
        f"<tbody>{''.join(rows)}</tbody></table></main></body></html>"
    )
    (history / "index.html").write_text(page, encoding="utf-8")


def generate(
    repo_root: Path,
    artifacts: Path,
    output: Path,
    metadata: dict[str, Any],
    previous_report_path: Path | None = None,
    history_dir: Path | None = None,
) -> dict[str, Any]:
    expected, nightly_names = _expected_targets(repo_root)
    jobs, artifact_errors = _load_jobs(artifacts)
    current_sha = str(metadata.get("revision", ""))
    for job in jobs:
        if job.get("revision") != current_sha:
            job["revision_error"] = (
                f"Job evidence revision {job.get('revision')!r} does not match workflow "
                f"revision {current_sha!r}"
            )
            if job.get("result") != "FAIL":
                job["result"] = "BLOCKED"
            steps = job.get("steps")
            if isinstance(steps, dict):
                job["steps"] = {
                    name: "BLOCKED" if status == "PASS" else status
                    for name, status in steps.items()
                }
            artifact_errors.append(f"{job.get('job')}: {job['revision_error']}")
    per_target: dict[str, list[tuple[Path, dict[str, Any]]]] = {}
    for artifact in _evidence_artifacts(artifacts):
        if _contains_symlink(artifact):
            continue
        job_path = artifact / "job-evidence.json"
        if not job_path.is_file():
            continue
        try:
            record = _read_json(job_path)
        except ReportError:
            continue
        if record.get("job") == "qualification-qemu" and isinstance(record.get("target_name"), str):
            per_target.setdefault(record["target_name"], []).append(
                (job_path.parent, record)
            )
    target_rows = [
        _target_evidence(
            config,
            name in nightly_names,
            per_target.get(name, []),
            current_sha,
            str(metadata.get("run_id")) if metadata.get("run_id") is not None else None,
        )
        for name, config in sorted(expected.items())
    ]
    checks = _check_rows(target_rows, jobs)
    workflow_results = metadata.get("workflow_results", {})
    if not isinstance(workflow_results, dict):
        workflow_results = {}
        artifact_errors.append("Workflow result metadata is malformed")
    checks.extend(_workflow_checks(workflow_results))
    counts = _counts(checks)
    mandatory_job_statuses = []
    for job_name in GATE_JOBS:
        matches = [job for job in jobs if job.get("job") == job_name]
        if not matches:
            evidence_status = "BLOCKED"
        elif len(matches) > 1:
            evidence_status = "BLOCKED"
        elif any(job.get("result") == "FAIL" for job in matches):
            evidence_status = "FAIL"
        else:
            evidence_status = matches[0].get("result")
            if evidence_status not in STATUS_NAMES:
                evidence_status = "BLOCKED"
        workflow_status = _status(str(workflow_results[job_name])) if job_name in workflow_results else None
        mandatory_job_statuses.append(
            "FAIL"
            if workflow_status == "FAIL" or evidence_status == "FAIL"
            else "BLOCKED"
            if (workflow_status and workflow_status not in ("PASS", None))
            or evidence_status != "PASS"
            else "PASS"
        )
    if artifact_errors:
        checks.append(
            {
                "name": "evidence-artifacts",
                "category": "integrity",
                "status": "BLOCKED",
                "reason": "; ".join(artifact_errors),
            }
        )
        counts = _counts(checks)
    if any(value == "FAIL" for value in mandatory_job_statuses) or counts["FAIL"]:
        overall = "FAIL"
    elif (
        any(value != "PASS" for value in mandatory_job_statuses)
        or counts["BLOCKED"]
        or counts["NOT_RUN"]
        or counts["UNSUPPORTED"]
    ):
        overall = "BLOCKED"
    else:
        overall = "PASS"

    previous = None
    previous_error = False
    if previous_report_path and previous_report_path.is_file():
        try:
            previous = _read_json(previous_report_path)
        except ReportError as exc:
            artifact_errors.append(str(exc))
            previous_error = True
    if previous is not None:
        previous_run = previous.get("run")
        previous_revision = (
            previous_run.get("revision") if isinstance(previous_run, dict) else None
        )
        if (
            not isinstance(previous_revision, str)
            or not re.fullmatch(r"[0-9a-fA-F]{40,64}", previous_revision)
            or not isinstance(previous.get("coverage"), dict)
            or not isinstance(previous["coverage"].get("targets"), list)
        ):
            previous = None
            previous_error = True
            artifact_errors.append("Previous qualification report has invalid revision or coverage")
    footprint_history, _unused = _footprint_comparisons(target_rows, previous)
    previous_folder = (
        previous_report_path.parent
        if previous is not None and previous_report_path is not None
        else None
    )
    previous_revision = (
        previous.get("run", {}).get("revision")
        if isinstance(previous, dict) and isinstance(previous.get("run"), dict)
        else None
    )
    perf = _bench_comparisons(
        artifacts, previous_folder, current_sha, previous_revision
    )
    history_manifest_path = artifacts / "history-index.json"
    history_lookup = None
    if history_manifest_path.is_file():
        try:
            history_lookup = _read_json(history_manifest_path)
        except ReportError:
            history_lookup = {"status": "BLOCKED", "reasons": ["History lookup evidence is malformed"]}
    if previous_error or (
        previous is None
        and history_lookup
        and history_lookup.get("status") in (
            "BLOCKED",
            "AVAILABLE",
        )
    ):
        history_status = "BLOCKED"
    elif previous is None:
        history_status = "INITIAL_BASELINE"
    else:
        history_status = footprint_history["status"]
    footprint_history["status"] = history_status
    if history_status == "BLOCKED" and history_lookup:
        footprint_history["reason"] = "; ".join(history_lookup.get("reasons", [])) or (
            "The previous report artifact was available but could not be read"
        )

    run_start = metadata.get("started_at")
    duration = metadata.get("duration_seconds")
    try:
        start_time = datetime.fromisoformat(str(run_start).replace("Z", "+00:00"))
        if duration is None:
            duration = max(0, int((datetime.now(timezone.utc) - start_time).total_seconds()))
        normalized_start = start_time.astimezone(timezone.utc).isoformat()
    except (ValueError, TypeError):
        normalized_start = datetime.now(timezone.utc).isoformat()
        duration = None
    toolchains = {
        (
            resource.get("configuration", {}).get("compiler"),
            resource.get("configuration", {}).get("toolchain"),
        )
        for row in target_rows
        if isinstance((resource := row.get("resource_usage")), dict)
        and isinstance(resource.get("configuration"), dict)
    }
    emulator_versions = {
        row.get("qemu_version") for row in target_rows if row.get("qemu_version")
    }
    emulator_errors = []
    for emulator_path in artifacts.rglob("emulator-versions.json"):
        try:
            versions = _read_json(emulator_path).get("qemu_versions")
            if isinstance(versions, dict):
                emulator_versions.update(value for value in versions.values() if value)
        except ReportError as exc:
            emulator_errors.append(f"{emulator_path.name}: {exc}")
    run = {
        "workflow_run_id": metadata.get("run_id"),
        "workflow_run_attempt": metadata.get("run_attempt"),
        "branch": metadata.get("branch"),
        "revision": current_sha,
        "qualification_timestamp": normalized_start,
        "duration_seconds": duration,
        "toolchain_identity": [
            {"compiler": compiler, "toolchain": toolchain}
            for compiler, toolchain in sorted(
                (pair for pair in toolchains if pair[0] or pair[1]),
                key=lambda pair: tuple(str(item or "") for item in pair),
            )
        ],
        "emulator_identity": sorted(emulator_versions),
    }
    limitations = []
    if history_status == "INITIAL_BASELINE":
        limitations.append("No previous retained qualification report was found; initial baseline.")
    elif history_status == "BLOCKED":
        limitations.append(
            "Historical report lookup is blocked: "
            + str(footprint_history.get("reason") or "prior evidence could not be retrieved")
        )
    if artifact_errors:
        limitations.extend(artifact_errors)
    limitations.extend(emulator_errors)
    if not emulator_versions:
        limitations.append("No QEMU emulator version could be identified from retained evidence.")
    for row in target_rows:
        limitations.extend(
            f"{row['target_name']}: {item}"
            for item in row.get("limitations", [])
        )
    if any(
        row.get("resource_usage", {}).get("ram_capacity_bytes") is None
        for row in target_rows
        if isinstance(row.get("resource_usage"), dict)
    ):
        limitations.append("RAM capacity is not present in canonical product resource evidence.")
    if any(
        row.get("resource_usage", {}).get("flash_storage_bytes") is not None
        and row.get("resource_usage", {}).get("flash_capacity_bytes") is None
        for row in target_rows
        if isinstance(row.get("resource_usage"), dict)
    ):
        limitations.append("Flash capacity is not present in canonical build evidence.")
    if any(
        row.get("resource_usage", {}).get("per_cpu_storage_bytes") is None
        for row in target_rows
        if isinstance(row.get("resource_usage"), dict)
    ):
        limitations.append("Per-CPU storage is unknown for one or more targets.")
    unique_limitations = sorted(set(limitations))
    report = {
        "schema_version": 1,
        "overall_status": overall,
        "evidence_origin": metadata.get(
            "evidence_origin",
            "GitHub Actions Gate 4 artifacts and canonical build evidence",
        ),
        "run": run,
        "expected_target_count": len(nightly_names),
        "observed_target_count": sum(
            bool(per_target.get(name)) for name in nightly_names
        ),
        "counts": counts,
        "jobs": [
            {key: value for key, value in job.items() if not key.startswith("_")}
            for job in sorted(jobs, key=lambda item: str(item.get("job")))
        ],
        "workflow_results": dict(sorted(workflow_results.items())),
        "checks": checks,
        "host_test_results": _test_result_evidence(artifacts, checks),
        "coverage": {
            "targets": target_rows,
            "product_profile": _coverage(target_rows, "product_profile"),
            "architecture": _coverage(
                [row for row in target_rows if "nightly" in row["ci_sources"]], "architecture"
            ),
            "memory_profile": _coverage(target_rows, "memory_profile"),
            "execution_profile": _coverage(target_rows, "execution_profile"),
            "personality": _coverage(target_rows, "personality"),
        },
        "historical_comparison": footprint_history,
        "performance_evidence": _performance_evidence(artifacts, checks),
        "performance_comparison": perf,
        "limitations": unique_limitations,
    }
    report = _jsonable_float(report)
    output.mkdir(parents=True, exist_ok=True)
    _write_json(output / "qualification-report.json", report)
    _write_json(output / "qualification-summary.json", _summary(report))
    (output / "qualification-report.md").write_text(_markdown(report), encoding="utf-8")
    page = _html(report)
    (output / "qualification-report.html").write_text(page, encoding="utf-8")

    evidence_destination = output / "evidence"
    for artifact in _evidence_artifacts(artifacts):
        if _contains_symlink(artifact):
            continue
        destination = evidence_destination / artifact.name
        if destination.exists():
            shutil.rmtree(destination)
        shutil.copytree(artifact, destination)
    site = output / "site"
    site.mkdir(parents=True, exist_ok=True)
    _copy_file(output / "qualification-report.html", site / "index.html")
    history_reports = _history_reports(history_dir) + _history_reports(artifacts)
    _render_history_site(site, history_reports)
    html_path = site / "index.html"
    if html_path.is_file():
        page = html_path.read_text(encoding="utf-8")
        page = page.replace(
            "</main></body></html>",
            '<p><a href="history/index.html">Qualification history</a></p>'
            "</main></body></html>",
        )
        html_path.write_text(page, encoding="utf-8")
    summary_path = metadata.get("summary_path")
    if isinstance(summary_path, str) and summary_path:
        with Path(summary_path).open("a", encoding="utf-8") as stream:
            stream.write(_actions_summary(report) + "\n")
    return report


def download_history(output: Path, current_run_id: str, repository: str, limit: int) -> dict[str, Any]:
    """Download the most recent report artifact(s) using the read-only gh CLI."""
    if limit <= 0:
        raise ReportError("History download limit must be positive")
    output.mkdir(parents=True, exist_ok=True)
    manifest: dict[str, Any] = {"status": "INITIAL_BASELINE", "downloaded": [], "reasons": []}
    try:
        result = subprocess.run(
            [
                "gh",
                "run",
                "list",
                "--repo",
                repository,
                "--workflow",
                "gate4-nightly-qualification.yml",
                "--status",
                "completed",
                "--limit",
                str(max(limit * 4, limit)),
                "--json",
                "databaseId,headSha,createdAt",
            ],
            check=True,
            capture_output=True,
            text=True,
            timeout=30,
        )
        runs = json.loads(result.stdout)
        if not isinstance(runs, list):
            raise ReportError("GitHub CLI returned a malformed workflow run list")
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError, ReportError) as exc:
        manifest.update({"status": "BLOCKED", "reasons": [f"Cannot list prior workflow runs: {exc}"]})
        _write_json(output / "history-index.json", manifest)
        return manifest

    for run in runs:
        if not isinstance(run, dict):
            manifest["reasons"].append("A prior workflow run entry was malformed")
            continue
        run_id = str(run.get("databaseId", ""))
        if not run_id or run_id == current_run_id:
            continue
        sha = str(run.get("headSha", ""))
        if not run_id.isdecimal() or not re.fullmatch(r"[0-9a-fA-F]{40,64}", sha):
            manifest["reasons"].append("A prior workflow run had an invalid ID or revision")
            continue
        artifact_name = f"gate4-qualification-report-{run_id}-{sha}"
        destination = output / run_id
        try:
            download = subprocess.run(
                [
                    "gh",
                    "run",
                    "download",
                    run_id,
                    "--repo",
                    repository,
                    "--name",
                    artifact_name,
                    "--dir",
                    str(destination),
                ],
                check=False,
                capture_output=True,
                text=True,
                timeout=60,
            )
        except (OSError, subprocess.SubprocessError) as exc:
            shutil.rmtree(destination, ignore_errors=True)
            manifest["reasons"].append(f"Run {run_id} report download failed: {exc}")
            continue
        report_path = destination / "qualification-report.json"
        if download.returncode == 0 and report_path.is_file():
            manifest["downloaded"].append(
                {"run_id": run_id, "revision": sha, "artifact": artifact_name}
            )
            manifest["status"] = "AVAILABLE"
            if len(manifest["downloaded"]) >= limit:
                break
        else:
            shutil.rmtree(destination, ignore_errors=True)
            reason = (download.stderr or download.stdout).strip()
            if reason:
                manifest["reasons"].append(f"Run {run_id} report unavailable: {reason[:300]}")
    if not manifest["downloaded"] and runs:
        manifest["status"] = "BLOCKED"
        manifest["reasons"].append("Prior workflow runs exist, but no retained report was downloadable")
    _write_json(output / "history-index.json", manifest)
    return manifest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    record = subparsers.add_parser("record-job")
    record.add_argument("--output", type=Path, required=True)
    record.add_argument("--job", required=True)
    record.add_argument("--result", required=True)
    record.add_argument("--revision", required=True)
    record.add_argument("--step", action="append", default=[])
    record.add_argument("--target-yaml")
    stage = subparsers.add_parser("stage-target")
    stage.add_argument("--output", type=Path, required=True)
    stage.add_argument("--target-yaml", required=True)
    stage.add_argument("--result", required=True)
    stage.add_argument("--revision", required=True)
    stage.add_argument("--log", type=Path)
    reproducibility = subparsers.add_parser("record-reproducibility")
    reproducibility.add_argument("--output", type=Path, required=True)
    reproducibility.add_argument("--artifact-a", type=Path, required=True)
    reproducibility.add_argument("--artifact-b", type=Path, required=True)
    emulator_versions = subparsers.add_parser("record-emulators")
    emulator_versions.add_argument("--output", type=Path, required=True)
    history = subparsers.add_parser("download-history")
    history.add_argument("--output", type=Path, required=True)
    history.add_argument("--current-run-id", required=True)
    history.add_argument("--repository", required=True)
    history.add_argument("--limit", type=int, default=10)
    generate_args = subparsers.add_parser("generate")
    generate_args.add_argument("--repo-root", type=Path, default=REPO)
    generate_args.add_argument("--artifacts", type=Path, required=True)
    generate_args.add_argument("--output", type=Path, required=True)
    generate_args.add_argument("--history-dir", type=Path)
    generate_args.add_argument("--previous-report", type=Path)
    generate_args.add_argument("--run-id", required=True)
    generate_args.add_argument("--run-attempt", required=True)
    generate_args.add_argument("--branch", required=True)
    generate_args.add_argument("--revision", required=True)
    generate_args.add_argument("--started-at", required=True)
    generate_args.add_argument("--summary-path")
    generate_args.add_argument("--workflow-result", action="append", default=[])
    args = parser.parse_args(argv)
    try:
        if args.command == "record-job":
            record_job(
                args.output,
                args.job,
                args.result,
                args.revision,
                args.step,
                args.target_yaml,
            )
            return 0
        if args.command == "stage-target":
            stage_target(args.output, args.target_yaml, args.result, args.revision, args.log)
            return 0
        if args.command == "record-reproducibility":
            record_reproducibility(args.output, args.artifact_a, args.artifact_b)
            return 0
        if args.command == "record-emulators":
            record_emulator_versions(args.output)
            return 0
        if args.command == "download-history":
            manifest = download_history(
                args.output, args.current_run_id, args.repository, args.limit
            )
            if manifest["status"] == "BLOCKED":
                print("; ".join(manifest.get("reasons", [])), file=sys.stderr)
            return 0
        history_reports = _history_reports(args.history_dir)
        previous = args.previous_report
        if previous is None and history_reports:
            previous = history_reports[0][0] / "qualification-report.json"
        workflow_results = {}
        for pair in args.workflow_result:
            if "=" not in pair:
                raise ReportError(f"Malformed workflow result {pair!r}; expected NAME=OUTCOME")
            name, outcome = pair.split("=", 1)
            if not name or not outcome or name in workflow_results:
                raise ReportError(f"Invalid or duplicate workflow result {pair!r}")
            workflow_results[name] = outcome
        report = generate(
            args.repo_root.resolve(),
            args.artifacts.resolve(),
            args.output.resolve(),
            {
                "run_id": args.run_id,
                "run_attempt": args.run_attempt,
                "branch": args.branch,
                "revision": args.revision,
                "started_at": args.started_at,
                "summary_path": args.summary_path,
                "workflow_results": workflow_results,
            },
            previous,
            args.history_dir,
        )
        github_output = os.environ.get("GITHUB_OUTPUT")
        if github_output:
            with Path(github_output).open("a", encoding="utf-8") as stream:
                stream.write(f"overall_status={report['overall_status']}\n")
                stream.write("report_ready=true\n")
        return 0
    except (OSError, ReportError, ValueError, TypeError) as exc:
        print(f"qualification report generation failed: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
