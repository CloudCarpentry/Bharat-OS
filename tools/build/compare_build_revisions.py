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


def _write_json(path: Path, result: dict[str, Any]) -> None:
    path.write_text(
        json.dumps(result, indent=2, sort_keys=True, ensure_ascii=True) + "\n",
        encoding="utf-8",
    )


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
            full_output = "\n".join(log_parts).lower()
            if any(
                marker in full_output
                for marker in (
                    "not found",
                    "no such file or directory",
                    "cannot find",
                    "missing tool",
                    "no cmake_c_compiler could be found",
                    "is not able to compile a simple test program",
                )
            ):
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
        "run_manifest_sha256": _sha256(run_manifest_path),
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
    return parser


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
                result[f"{label}_artifact_provenance"] = {
                    "report_revision": run["revision"],
                    "footprint_report_sha256": _sha256(run["footprint_report"]),
                    "run_manifest_sha256": run["run_manifest_sha256"],
                    "kernel_elf": run["kernel_elf"],
                }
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
    return 0 if result["status"] in ("PASS", "REPORT_ONLY") else (1 if result["status"] == "FAIL" else 2)


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


if __name__ == "__main__":
    raise SystemExit(main())
