"""Build two isolated revisions and compare their canonical footprint reports."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build.resource_reporting import (
    ResourceReportError,
    build_product_resource_report,
    format_resource_markdown,
)


TARGETS = {
    "x86_64_desktop_gui": Path("delivery/targets/qemu/x86_64_desktop_gui.yaml"),
    "riscv32_rtos_mpu_small_headless": Path(
        "delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml"
    ),
}
THRESHOLD_FLAGS = {
    "max_text_growth": "--max-text-growth",
    "max_bss_growth": "--max-bss-growth",
    "max_per_cpu_growth": "--max-per-cpu-growth",
    "max_packaged_growth": "--max-packaged-growth",
    "max_ram_growth": "--max-ram-growth",
}
RESOURCE_WARNING_FLAGS = {
    "low_ram_headroom_bytes": "--low-ram-headroom-bytes",
    "low_flash_headroom_bytes": "--low-flash-headroom-bytes",
    "low_boot_headroom_bytes": "--low-boot-headroom-bytes",
}


class QualificationBlocked(RuntimeError):
    """Raised when required build evidence or host tooling is unavailable."""


def _git(repo: Path, *args: str) -> str:
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode:
        raise QualificationBlocked(result.stderr.strip() or "Git operation failed")
    return result.stdout.strip()


def _resolve_revision(repo: Path, revision: str) -> str:
    return _git(repo, "rev-parse", "--verify", "--end-of-options", f"{revision}^{{commit}}")


def _build_failure_is_blocked(output: str) -> bool:
    lowered = output.lower()
    return any(
        marker in lowered
        for marker in (
            "not found",
            "no such file or directory",
            "cannot find",
            "missing tool",
            "no cmake_c_compiler could be found",
            "is not able to compile a simple test program",
        )
    )


def _write_json(path: Path, result: dict[str, Any]) -> None:
    path.write_text(
        json.dumps(result, indent=2, sort_keys=True, ensure_ascii=True) + "\n",
        encoding="utf-8",
    )


def _normalized_evidence_sha256(path: Path, worktree: Path) -> str:
    try:
        evidence = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise QualificationBlocked(f"Cannot hash build evidence {path}: {exc}") from exc
    worktree_prefix = str(worktree.resolve())

    def normalize(value: Any) -> Any:
        if isinstance(value, str):
            return value.replace(worktree_prefix, "<WORKTREE>")
        if isinstance(value, list):
            return [normalize(item) for item in value]
        if isinstance(value, dict):
            return {key: normalize(item) for key, item in value.items()}
        return value

    canonical = json.dumps(
        normalize(evidence),
        sort_keys=True,
        separators=(",", ":"),
        ensure_ascii=True,
    )
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()


def _validate_smoke_evidence(path: Path, revision: str, target: str) -> dict[str, Any]:
    try:
        evidence = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise QualificationBlocked(f"QEMU smoke evidence is unavailable: {exc}") from exc
    if not isinstance(evidence, dict):
        raise QualificationBlocked("QEMU smoke evidence must be a JSON object")
    if evidence.get("git_sha") != revision or evidence.get("target_name") != target:
        raise QualificationBlocked("QEMU smoke evidence revision or target does not match this build")
    for key in ("build_result", "package_result", "runtime_result", "final_classification"):
        value = evidence.get(key)
        if value != "PASS":
            raise RuntimeError(f"QEMU smoke evidence reports {key}={value!r}")
    required = evidence.get("required_markers")
    observed = evidence.get("observed_markers")
    if not isinstance(required, list) or not required or not isinstance(observed, list):
        raise QualificationBlocked("QEMU smoke evidence lacks required or observed boot markers")
    missing = sorted(set(required) - set(observed))
    if missing:
        raise RuntimeError("QEMU smoke evidence is missing required markers: " + ", ".join(missing))
    log_path = evidence.get("log_artifact_path")
    if not isinstance(log_path, str) or not Path(log_path).is_file():
        raise QualificationBlocked("QEMU smoke log artifact is missing")
    return {
        "status": "PASS",
        "qemu_version": evidence.get("qemu_version"),
        "required_marker_count": len(required),
        "observed_required_marker_count": len(required),
        "online_cpu_count": evidence.get("online_cpu_count"),
    }


def _markdown(result: dict[str, Any]) -> str:
    lines = [
        "# Build footprint comparison",
        "",
        f"- **Status:** {result['status']}",
        f"- **Target:** {result.get('target', 'unavailable')}",
        f"- **Baseline revision:** `{result.get('baseline_revision', 'unavailable')}`",
        f"- **Candidate revision:** `{result.get('candidate_revision', 'unavailable')}`",
        f"- **Smoke verification:** {result.get('smoke_status', 'NOT_RUN')}",
        "",
    ]
    for label in ("baseline", "candidate"):
        evidence = result.get(f"{label}_run_evidence")
        if isinstance(evidence, dict):
            lines.append(
                f"- **{label.title()} QEMU evidence:** {evidence.get('status')}; "
                f"{evidence.get('required_marker_count')} required markers; "
                f"{evidence.get('qemu_version') or 'QEMU version unavailable'}"
            )
    comparison = result.get("comparison")
    if isinstance(comparison, dict):
        lines.extend(
            [
                f"- **Comparison status:** {comparison.get('status', 'BLOCKED')}",
                f"- **Thresholds:** `{json.dumps(comparison.get('thresholds', {}), sort_keys=True)}`",
                "",
                "| Measurement | Delta (candidate - baseline) |",
                "|---|---:|",
            ]
        )
        for name, value in sorted(comparison.get("deltas", {}).items()):
            lines.append(f"| {name} | {value if value is not None else 'unavailable'} |")
        for reason in comparison.get("blocked", []):
            lines.append(f"\n- **BLOCKED:** {reason}")
        for reason in comparison.get("exceeded", []):
            lines.append(f"\n- **Threshold exceeded:** {reason}")
    baseline_resources = result.get("baseline_resources")
    candidate_resources = result.get("candidate_resources")
    if isinstance(baseline_resources, dict) and isinstance(candidate_resources, dict):
        baseline_metrics = baseline_resources.get("metrics") or {}
        candidate_metrics = candidate_resources.get("metrics") or {}
        resource_rows = (
            ("Kernel ELF file bytes", baseline_metrics.get("kernel_elf_file_bytes"),
             candidate_metrics.get("kernel_elf_file_bytes")),
            ("Executable code bytes", baseline_metrics.get("executable_code_bytes"),
             candidate_metrics.get("executable_code_bytes")),
            ("Read-only data bytes", baseline_metrics.get("read_only_data_bytes"),
             candidate_metrics.get("read_only_data_bytes")),
            ("Initialized data bytes", baseline_metrics.get("initialized_data_bytes"),
             candidate_metrics.get("initialized_data_bytes")),
            ("BSS bytes", baseline_metrics.get("bss_bytes"), candidate_metrics.get("bss_bytes")),
            ("Per-CPU storage bytes", baseline_metrics.get("per_cpu_storage_bytes"),
             candidate_metrics.get("per_cpu_storage_bytes")),
            ("CPU count", baseline_metrics.get("cpu_count"), candidate_metrics.get("cpu_count")),
            (
                "Configured static reservation total bytes",
                (baseline_metrics.get("configured_static_reservations") or {}).get("total_bytes"),
                (candidate_metrics.get("configured_static_reservations") or {}).get("total_bytes"),
            ),
            ("Static lower-bound RAM bytes", baseline_metrics.get("static_lower_bound_ram_bytes"),
             candidate_metrics.get("static_lower_bound_ram_bytes")),
            ("Physically occupied RAM bytes", baseline_metrics.get("physically_occupied_ram_bytes"),
             candidate_metrics.get("physically_occupied_ram_bytes")),
            ("Physically occupied RAM utilization percent",
             baseline_metrics.get("physically_occupied_ram_utilization_percent"),
             candidate_metrics.get("physically_occupied_ram_utilization_percent")),
            ("RAM headroom bytes", baseline_metrics.get("ram_headroom_bytes"),
             candidate_metrics.get("ram_headroom_bytes")),
            ("Flash storage bytes", baseline_metrics.get("flash_storage_bytes"),
             candidate_metrics.get("flash_storage_bytes")),
            ("Flash utilization percent", baseline_metrics.get("flash_utilization_percent"),
             candidate_metrics.get("flash_utilization_percent")),
            ("Flash headroom bytes", baseline_metrics.get("flash_headroom_bytes"),
             candidate_metrics.get("flash_headroom_bytes")),
            ("Configured run RAM bytes", baseline_metrics.get("configured_run_ram_bytes"),
             candidate_metrics.get("configured_run_ram_bytes")),
        )
        for key, label in (
            ("artifact_size_bytes", "Boot-program image file bytes"),
            ("aligned_artifact_bytes", "Aligned boot-program occupancy bytes"),
            ("slot_capacity_bytes", "Boot-image slot capacity bytes"),
            ("remaining_headroom_bytes", "Boot-image headroom bytes"),
        ):
            baseline_boot = (
                (baseline_resources.get("artifacts") or {}).get("boot_program") or {}
            )
            candidate_boot = (
                (candidate_resources.get("artifacts") or {}).get("boot_program") or {}
            )
            resource_rows += ((label, baseline_boot.get(key), candidate_boot.get(key)),)
        lines.extend(
            [
                "",
                "## Product resource comparison",
                "",
                "| Resource | Baseline | Candidate | Delta |",
                "|---|---:|---:|---:|",
            ]
        )
        for label, baseline_value, candidate_value in resource_rows:
            delta = (
                candidate_value - baseline_value
                if isinstance(baseline_value, (int, float))
                and not isinstance(baseline_value, bool)
                and isinstance(candidate_value, (int, float))
                and not isinstance(candidate_value, bool)
                else None
            )
            values = (
                baseline_value if baseline_value is not None else "unknown",
                candidate_value if candidate_value is not None else "unknown",
                delta if delta is not None else "unknown",
            )
            lines.append(f"| {label} | {values[0]} | {values[1]} | {values[2]} |")
        for label, report in (
            ("Baseline", baseline_resources),
            ("Candidate", candidate_resources),
        ):
            boot = (report.get("artifacts") or {}).get("boot_program") or {}
            boot_values = [
                boot.get(key) if boot.get(key) is not None else "unknown"
                for key in (
                    "artifact_size_bytes",
                    "aligned_artifact_bytes",
                    "slot_capacity_bytes",
                    "remaining_headroom_bytes",
                )
            ]
            lines.extend(
                [
                    "",
                    f"**{label} boot image:** {boot.get('status', 'BLOCKED')}; "
                    f"{boot_values[0]} bytes file size, {boot_values[1]} bytes aligned, "
                    f"{boot_values[2]} bytes capacity, {boot_values[3]} bytes headroom.",
                ]
            )
            for warning in report.get("warnings", []):
                lines.append(f"- **{label} warning:** {warning}")
    if result.get("blocked"):
        lines.extend(["", "## Qualification blockers", ""])
        lines.extend(f"- {reason}" for reason in result["blocked"])
    lines.append("")
    return "\n".join(lines)


def _build_one(
    repo: Path,
    revision: str,
    worktree: Path,
    target: str,
    smoke: bool,
    log_path: Path,
) -> dict[str, Any]:
    commit = _resolve_revision(repo, revision)
    subprocess.run(
        ["git", "-C", str(repo), "worktree", "add", "--detach", str(worktree), commit],
        capture_output=True,
        text=True,
        check=True,
    )
    target_path = TARGETS[target]
    target_yaml = worktree / target_path
    if not target_yaml.is_file():
        raise QualificationBlocked(f"Target definition is missing at {commit}: {target_path}")

    if smoke:
        commands = [
            [
                sys.executable,
                "tools/build.py",
                "all",
                "--target-yaml",
                str(target_path),
                "--smoke",
            ]
        ]
    else:
        commands = [
            [
                sys.executable,
                "tools/build.py",
                stage,
                "--target-yaml",
                str(target_path),
            ]
            for stage in ("build", "package")
        ]
    log_parts = []
    for command in commands:
        completed = subprocess.run(
            command,
            cwd=worktree,
            capture_output=True,
            text=True,
            check=False,
        )
        log_parts.extend((completed.stdout or "", completed.stderr or ""))
        if completed.returncode:
            log_path.write_text("".join(log_parts), encoding="utf-8")
            tail = (completed.stderr or completed.stdout or "").strip().splitlines()[-8:]
            message = "\n".join(tail) or f"build command exited with {completed.returncode}"
            full_output = "\n".join(log_parts)
            if _build_failure_is_blocked(full_output):
                raise QualificationBlocked(f"Build toolchain unavailable for {commit}: {message}")
            raise RuntimeError(f"Build failed for {commit}: {message}")
    log_path.write_text("".join(log_parts), encoding="utf-8")

    target_data = _load_yaml(target_yaml)
    preset = target_data.get("build", {}).get("cmake_preset")
    if not isinstance(preset, str) or not preset:
        raise QualificationBlocked(f"Target has no CMake preset: {target_path}")
    manifest_dir = worktree / "build" / preset / "manifests"
    footprint_path = manifest_dir / "footprint-report.json"
    run_manifest_path = manifest_dir / "run-manifest.json"
    if not footprint_path.is_file():
        raise QualificationBlocked(f"Canonical footprint report missing at {commit}")
    if not run_manifest_path.is_file():
        raise QualificationBlocked(f"Canonical run manifest missing at {commit}")
    try:
        footprint = json.loads(footprint_path.read_text(encoding="utf-8"))
        run_manifest = json.loads(run_manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise QualificationBlocked(f"Cannot read build evidence at {commit}: {exc}") from exc
    if not isinstance(footprint, dict) or not isinstance(run_manifest, dict):
        raise QualificationBlocked(f"Build evidence must be JSON objects at {commit}")
    provenance = footprint.get("provenance") or {}
    if provenance.get("revision") != commit:
        raise QualificationBlocked(
            f"Footprint report revision mismatch at {commit}: "
            f"{provenance.get('revision')!r}"
        )
    target_name = target_data.get("name")
    if footprint.get("target") != target_name or run_manifest.get("target_name") != target_name:
        raise QualificationBlocked(f"Build evidence target mismatch at {commit}")
    measurement = footprint.get("elf_measurement")
    if not isinstance(measurement, dict):
        raise QualificationBlocked(f"ELF measurement is missing at {commit}")
    artifact = measurement.get("artifact")
    expected_hash = measurement.get("sha256")
    expected_size = measurement.get("packaged_file_bytes")
    if (
        not isinstance(artifact, str)
        or not isinstance(expected_hash, str)
        or not isinstance(expected_size, int)
    ):
        raise QualificationBlocked(f"ELF artifact identity is incomplete at {commit}")
    artifact_path = Path(artifact)
    if not artifact_path.is_file():
        raise QualificationBlocked(f"Measured ELF artifact is missing at {commit}")
    if _sha256(artifact_path) != expected_hash or artifact_path.stat().st_size != expected_size:
        raise QualificationBlocked(f"Measured ELF artifact is stale at {commit}")
    dirty = _git(worktree, "status", "--porcelain", "--untracked-files=no")
    if dirty:
        raise QualificationBlocked(f"Build modified tracked files at {commit}")
    run_evidence = None
    if smoke:
        evidence_path = worktree / "build" / "evidence" / f"{target}_evidence.json"
        run_evidence = _validate_smoke_evidence(evidence_path, commit, str(target_name))

    return {
        "revision": commit,
        "footprint_report": footprint_path,
        "run_manifest": run_manifest_path,
        "target_yaml": target_yaml,
        "kernel_elf": {
            "name": artifact_path.name,
            "sha256": expected_hash,
            "size_bytes": expected_size,
        },
        "normalized_report_sha256": _normalized_evidence_sha256(
            footprint_path, worktree
        ),
        "normalized_run_manifest_sha256": _normalized_evidence_sha256(
            run_manifest_path, worktree
        ),
        "run_evidence": run_evidence,
        "smoke_status": "PASS" if smoke else "NOT_RUN",
    }


def _load_yaml(path: Path) -> dict[str, Any]:
    try:
        import yaml
    except ImportError as exc:
        raise QualificationBlocked("PyYAML is required to resolve the target definition") from exc
    try:
        value = yaml.safe_load(path.read_text(encoding="utf-8"))
    except (OSError, yaml.YAMLError) as exc:
        raise QualificationBlocked(f"Cannot read target definition {path}: {exc}") from exc
    if not isinstance(value, dict):
        raise QualificationBlocked(f"Target definition is not a mapping: {path}")
    return value


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Build baseline and candidate revisions in detached worktrees, then compare "
            "their canonical footprint reports."
        )
    )
    parser.add_argument("--baseline-revision", required=True, help="Baseline Git revision")
    parser.add_argument("--candidate-revision", required=True, help="Candidate Git revision")
    parser.add_argument("--target", choices=sorted(TARGETS), required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--smoke", action="store_true", help="Run the target's normal smoke test")
    for argument, option in THRESHOLD_FLAGS.items():
        parser.add_argument(option, dest=argument, type=int)
    for argument, option in RESOURCE_WARNING_FLAGS.items():
        parser.add_argument(option, dest=argument, type=_nonnegative)
    return parser


def _nonnegative(value: str) -> int:
    parsed = int(value)
    if parsed < 0:
        raise argparse.ArgumentTypeError("warning threshold must be non-negative")
    return parsed


def main(argv: list[str] | None = None) -> int:
    args = _parser().parse_args(argv)
    output_dir = args.output_dir.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    if any(output_dir.iterdir()):
        raise SystemExit(f"Refusing to overwrite non-empty output directory: {output_dir}")

    result: dict[str, Any] = {
        "schema_version": 1,
        "status": "BLOCKED",
        "target": args.target,
        "smoke_status": "NOT_RUN",
        "thresholds": {
            key: value
            for key, value in vars(args).items()
            if key in THRESHOLD_FLAGS and value is not None
        },
        "warning_thresholds_bytes": {
            key: value
            for key, value in vars(args).items()
            if key in RESOURCE_WARNING_FLAGS and value is not None
        },
        "blocked": [],
    }
    worktrees: list[Path] = []
    try:
        baseline_commit = _resolve_revision(REPO_ROOT, args.baseline_revision)
        candidate_commit = _resolve_revision(REPO_ROOT, args.candidate_revision)
        result["baseline_revision"] = baseline_commit
        result["candidate_revision"] = candidate_commit
        if baseline_commit == candidate_commit:
            raise QualificationBlocked("Baseline and candidate revisions must be different")

        temp_root = Path(tempfile.mkdtemp(prefix="bharat-os-footprint-"))
        try:
            runs = []
            for label, revision in (
                ("baseline", args.baseline_revision),
                ("candidate", args.candidate_revision),
            ):
                worktree = temp_root / label
                worktrees.append(worktree)
                run = _build_one(
                    REPO_ROOT,
                    revision,
                    worktree,
                    args.target,
                    args.smoke,
                    output_dir / f"{label}-build.log",
                )
                runs.append(run)

            compare_command = [
                sys.executable,
                "-m",
                "tools.build.footprint_comparison",
                "--baseline",
                str(runs[0]["footprint_report"]),
                "--candidate",
                str(runs[1]["footprint_report"]),
                "--format",
                "json",
            ]
            for key, option in THRESHOLD_FLAGS.items():
                value = getattr(args, key)
                if value is not None:
                    compare_command.extend([option, str(value)])
            compared = subprocess.run(
                compare_command,
                cwd=REPO_ROOT,
                capture_output=True,
                text=True,
                check=False,
            )
            (output_dir / "comparison-cli.log").write_text(
                (compared.stdout or "") + (compared.stderr or ""),
                encoding="utf-8",
            )
            try:
                comparison = json.loads(compared.stdout)
            except json.JSONDecodeError as exc:
                raise QualificationBlocked(
                    f"Existing footprint comparison CLI returned invalid JSON: {exc}"
                ) from exc
            result["comparison"] = comparison
            result["smoke_status"] = (
                "PASS" if args.smoke else "NOT_RUN"
            )
            if compared.returncode:
                result["status"] = comparison.get("status", "BLOCKED")
                if result["status"] == "BLOCKED":
                    result["blocked"].extend(comparison.get("blocked", []))
            else:
                result["status"] = comparison.get("status", "BLOCKED")
            for label, run in zip(("baseline", "candidate"), runs):
                try:
                    resources = build_product_resource_report(
                        run["footprint_report"],
                        run["run_manifest"],
                        run["target_yaml"],
                        low_ram_headroom_bytes=args.low_ram_headroom_bytes,
                        low_flash_headroom_bytes=args.low_flash_headroom_bytes,
                        low_boot_headroom_bytes=args.low_boot_headroom_bytes,
                    )
                except ResourceReportError as exc:
                    raise QualificationBlocked(
                        f"{label} product resource evidence is unavailable: {exc}"
                    ) from exc
                result[f"{label}_resources"] = resources
                _write_json(output_dir / f"{label}-resources.json", resources)
                (output_dir / f"{label}-resources.md").write_text(
                    format_resource_markdown(resources),
                    encoding="utf-8",
                )
                result[f"{label}_artifact_provenance"] = {
                    "report_revision": run["revision"],
                    "footprint_report_sha256": run["normalized_report_sha256"],
                    "run_manifest_sha256": run["normalized_run_manifest_sha256"],
                    "kernel_elf": run["kernel_elf"],
                    "boot_program": resources["artifacts"]["boot_program"],
                }
                result[f"{label}_run_evidence"] = run["run_evidence"]
                if resources["status"] == "BLOCKED":
                    result["blocked"].append(
                        f"{label} product resource report is BLOCKED"
                    )
                elif resources["status"] == "FAIL":
                    result["blocked"].append(
                        f"{label} boot-image artifact verification failed"
                    )
            resource_statuses = [
                result.get(f"{label}_resources", {}).get("status")
                for label in ("baseline", "candidate")
            ]
            if "BLOCKED" in resource_statuses:
                result["status"] = "BLOCKED"
            elif "FAIL" in resource_statuses:
                result["status"] = "FAIL"
        finally:
            for worktree in reversed(worktrees):
                if worktree.exists():
                    subprocess.run(
                        ["git", "-C", str(REPO_ROOT), "worktree", "remove", "--force", str(worktree)],
                        capture_output=True,
                        text=True,
                        check=False,
                    )
            shutil.rmtree(temp_root, ignore_errors=True)
    except QualificationBlocked as exc:
        result["status"] = "BLOCKED"
        result["blocked"].append(str(exc))
    except (RuntimeError, subprocess.CalledProcessError) as exc:
        result["status"] = "FAIL"
        result["blocked"].append(str(exc))
    finally:
        for worktree in reversed(worktrees):
            if worktree.exists():
                subprocess.run(
                    ["git", "-C", str(REPO_ROOT), "worktree", "remove", "--force", str(worktree)],
                    capture_output=True,
                    text=True,
                    check=False,
                )

    _write_json(output_dir / "comparison.json", result)
    (output_dir / "comparison.md").write_text(_markdown(result), encoding="utf-8")
    print((output_dir / "comparison.md").read_text(encoding="utf-8"))
    return _exit_code(result["status"])


def _exit_code(status: str) -> int:
    if status in ("PASS", "REPORT_ONLY"):
        return 0
    return 1 if status == "FAIL" else 2


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


if __name__ == "__main__":
    raise SystemExit(main())
