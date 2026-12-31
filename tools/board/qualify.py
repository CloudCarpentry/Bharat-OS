#!/usr/bin/env python3
"""Bharat-OS board qualification runner (BH-BSP-006A).

Runs a bounded, reproducible qualification pipeline on top of the existing
board catalogue, target resolver, build manifests, boot contract and emulator
discovery helpers.  It never promotes a manifest, build or emulator result to
physical hardware qualification and never turns an unexecuted check into PASS.
"""

from __future__ import annotations

import argparse
import io
import json
import os
import queue
import struct
import subprocess
import sys
import threading
import time
from contextlib import redirect_stdout
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.catalogue import MANIFEST_ARCH_TO_CANONICAL, DuplicateBoardError, load_board_catalogue
from tools.board.manifest import load_board_manifest
from tools.board.validate import BoardValidator
from tools.build.paths import get_manifest_dir, get_output_root
from tools.build.target_resolver import resolve_yaml_target
from tools.build.validators import validate_resolved_target
from tools.pack_resolver import facts
from tools.product.manifest import ELF_ARCH_EXPECTATIONS, _toolchain_versions, sha256_file
from tools.run.emulator import candidates as emulator_candidates
from tools.run.runner_qemu import build_qemu_command
from tools.runners.runner_renode import find_renode_executable, run_renode

SCHEMA_VERSION = "1.0.0"

STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_BLOCKED = "BLOCKED"
STATUS_NOT_RUN = "NOT_RUN"
STATUSES = (STATUS_PASS, STATUS_FAIL, STATUS_BLOCKED, STATUS_NOT_RUN)

CHECK_ORDER = (
    "manifest_validation",
    "target_composition",
    "build_verification",
    "artifact_verification",
    "emulator_launch",
    "kernel_boot",
    "console_readiness",
    "timer_evidence",
    "interrupt_evidence",
    "device_runtime_evidence",
)

QEMU_BY_ARCH = {
    "x86_64": "qemu-system-x86_64",
    "arm64": "qemu-system-aarch64",
    "arm32": "qemu-system-arm",
    "riscv64": "qemu-system-riscv64",
    "riscv32": "qemu-system-riscv32",
}

OPENSBI_DEFAULT_PATHS: Dict[str, List[Path]] = {
    "riscv32": [Path("/usr/lib/riscv32-linux-gnu/opensbi/generic/fw_dynamic.bin")],
    "riscv64": [Path("/usr/lib/riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin")],
}

DEFAULT_REQUIRED_MARKERS = ("BOOT: kernel_main reached",)
DEFAULT_FORBIDDEN_MARKERS = (
    "PANIC",
    "ASSERT",
    "FAULT",
    "triple fault",
    "Unhandled exception",
    "BOOT_FAIL:",
)

BOOT_MARKER_PREFIXES = (
    "BOOT:",
    "BOOT_HANDOFF:",
    "BOOT_MEMORY",
    "BOOT_PROFILE:",
    "INIT_MODULE:",
    "INIT_ELF:",
    "INIT_ASPACE:",
    "INIT_THREAD:",
    "RT_IMAGE:",
    "RT_REGIONS:",
    "RT_SUPERVISOR:",
)
TIMER_MARKER_HINTS = ("RT_TIMER:", "TIMER:", "SLEEP_WAKE_OK")
IRQ_MARKER_HINTS = ("RT_IRQ:", "IRQ:")
DEVICE_MARKER_HINTS = (
    "ECU_FAN",
    "CONVEYOR:",
    "ENERGY:",
    "MODBUS",
    "LINUX_PROGRAM:",
    "[WATCHDOG]",
    "RT_WATCHDOG:",
)

EVIDENCE_SCOPE = "EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE"


class QualificationError(RuntimeError):
    """Raised when the qualification selection or CLI input is invalid."""


@dataclass
class ExecutionResult:
    launched: bool = False
    launch_error: Optional[str] = None
    lines: List[str] = field(default_factory=list)
    exit_code: Optional[int] = None
    timed_out: bool = False
    forbidden_hit: Optional[str] = None
    failure_reason: Optional[str] = None
    observed_markers: List[str] = field(default_factory=list)


def _rel(path: Path, repo_root: Path) -> str:
    try:
        return path.resolve().relative_to(repo_root.resolve()).as_posix()
    except ValueError:
        return str(path.resolve())


def _resolve_path(raw: str | Path, repo_root: Path) -> Path:
    path = Path(raw)
    if path.is_absolute():
        return path
    return (repo_root / path).resolve()


def _check(name: str, status: str, detail: str) -> Dict[str, str]:
    return {"name": name, "status": status, "detail": detail}


def _finalize_checks(checks: Dict[str, Dict[str, str]]) -> List[Dict[str, str]]:
    return [checks[name] for name in CHECK_ORDER]


def _not_run_remaining(checks: Dict[str, Dict[str, str]], reason: str) -> None:
    for name in CHECK_ORDER:
        if name not in checks:
            checks[name] = _check(name, STATUS_NOT_RUN, f"not attempted: {reason}")


def _overall_status(checks: Sequence[Dict[str, str]]) -> str:
    statuses = [c["status"] for c in checks]
    if STATUS_FAIL in statuses:
        return STATUS_FAIL
    if STATUS_BLOCKED in statuses:
        return STATUS_BLOCKED
    if STATUS_PASS in statuses:
        return STATUS_PASS
    return STATUS_NOT_RUN


# ---------------------------------------------------------------------------
# Discovery and selection
# ---------------------------------------------------------------------------

def discover_board_targets(repo_root: Path, catalogue=None) -> List[Dict[str, Any]]:
    """Dynamically discover simulator-backed target YAMLs and their boards."""
    root = Path(repo_root).resolve()
    if catalogue is None:
        catalogue = load_board_catalogue(root)
    found: List[Dict[str, Any]] = []
    targets_root = root / "delivery" / "targets"
    if not targets_root.is_dir():
        return found
    for path in sorted(targets_root.rglob("*.yaml")):
        if path.name == "arch_maturity.yaml":
            continue
        try:
            raw = yaml.safe_load(path.read_text(encoding="utf-8"))
        except Exception:
            continue
        if not isinstance(raw, dict) or not raw.get("name") or not raw.get("arch"):
            continue
        board_raw = str(raw.get("board", ""))
        canonical = catalogue.resolve_id(board_raw) or board_raw
        run = raw.get("run") if isinstance(raw.get("run"), dict) else {}
        backend = str(run.get("backend") or "")
        try:
            memory_model = facts.target_memory_model(raw)
        except Exception:
            memory_model = "UNKNOWN"
        found.append(
            {
                "name": str(raw["name"]),
                "arch": str(raw["arch"]),
                "board_raw": board_raw,
                "board": canonical,
                "simulator": backend,
                "machine": run.get("machine"),
                "memory_model": memory_model,
                "path": path,
                "rel": _rel(path, root),
            }
        )
    return sorted(found, key=lambda item: (item["name"], item["rel"]))


def discovered_boards_summary(catalogue) -> List[Dict[str, Any]]:
    rows = []
    for entry in catalogue.list_boards():
        rows.append(
            {
                "board_id": entry.board_id,
                "display_name": entry.display_name,
                "architectures": sorted(entry.architectures),
                "supported_memory_models": list(entry.supported_memory_models),
                "supported_simulators": sorted(entry.supported_simulators),
                "manifest_path": entry.manifest_path,
                "simulated": bool(entry.simulated),
                "qualification_status": entry.qualification_status,
                "target_configs": sorted(entry.target_configs),
            }
        )
    return sorted(rows, key=lambda row: row["board_id"])


def select_targets(
    repo_root: Path,
    catalogue,
    *,
    arch: Optional[str] = None,
    simulator: Optional[str] = None,
    board: Optional[str] = None,
    target_names: Optional[Sequence[str]] = None,
    all_targets: bool = False,
) -> List[Dict[str, Any]]:
    candidates = discover_board_targets(repo_root, catalogue)
    if target_names:
        by_name = {c["name"]: c for c in candidates}
        by_rel = {c["rel"]: c for c in candidates}
        selected: List[Dict[str, Any]] = []
        for name in target_names:
            normalized = str(name).replace("\\", "/")
            candidate = by_name.get(str(name)) or by_rel.get(normalized)
            if candidate is None:
                candidate = by_rel.get(Path(normalized).as_posix().lstrip("./"))
            if candidate is None:
                path = _resolve_path(name, repo_root)
                if path.is_file():
                    try:
                        raw = yaml.safe_load(path.read_text(encoding="utf-8"))
                    except Exception as exc:
                        raise QualificationError(f"Cannot read target '{name}': {exc}") from exc
                    if not isinstance(raw, dict) or not raw.get("name"):
                        raise QualificationError(f"Target '{name}' is not a valid target YAML")
                    board_raw = str(raw.get("board", ""))
                    run = raw.get("run") if isinstance(raw.get("run"), dict) else {}
                    candidate = {
                        "name": str(raw["name"]),
                        "arch": str(raw.get("arch", "")),
                        "board_raw": board_raw,
                        "board": catalogue.resolve_id(board_raw) or board_raw,
                        "simulator": str(run.get("backend") or ""),
                        "machine": run.get("machine"),
                        "memory_model": "UNKNOWN",
                        "path": path,
                        "rel": _rel(path, repo_root),
                    }
            if candidate is None:
                raise QualificationError(f"Unknown qualification target '{name}'.")
            selected.append(candidate)
        return selected

    if not (all_targets or board or arch or simulator):
        raise QualificationError(
            "No qualification selector given: use --board, --arch, --simulator, --target, or --all."
        )

    selected = list(candidates)
    if board:
        canonical = catalogue.resolve_id(board)
        if canonical is None:
            raise QualificationError(
                f"Unsupported or unknown board '{board}'. Run 'nirmaan board list' to see discovered boards."
            )
        selected = [c for c in selected if c["board"] == canonical]
    if arch:
        normalized_arch = MANIFEST_ARCH_TO_CANONICAL.get(arch, arch)
        selected = [
            c
            for c in selected
            if c["arch"] == normalized_arch or c["arch"] == arch
        ]
    if simulator:
        selected = [c for c in selected if c["simulator"] == simulator]
    if not selected:
        filters = []
        if board:
            filters.append(f"board={board}")
        if arch:
            filters.append(f"arch={arch}")
        if simulator:
            filters.append(f"simulator={simulator}")
        detail = ", ".join(filters) or "no filter"
        raise QualificationError(f"No supported qualification targets matched ({detail}).")
    return selected


# ---------------------------------------------------------------------------
# Boot contract and marker classification
# ---------------------------------------------------------------------------

def _extract_markers(items: Any) -> List[str]:
    markers: List[str] = []
    if not isinstance(items, list):
        return markers
    for item in items:
        if isinstance(item, str):
            marker = item
        elif isinstance(item, dict):
            marker = item.get("marker") or item.get("pattern")
        else:
            marker = None
        if isinstance(marker, str) and marker not in markers:
            markers.append(marker)
    return markers


def load_boot_contract(repo_root: Path, target_name: str) -> Dict[str, Any]:
    """Load the canonical boot contract for a target, following alias_of."""
    contract_path = repo_root / "quality" / "contracts" / "boot" / "headless_boot_contract.yaml"
    required = list(DEFAULT_REQUIRED_MARKERS)
    forbidden = list(DEFAULT_FORBIDDEN_MARKERS)
    timeout = 60.0
    if not contract_path.is_file():
        return {"required": required, "forbidden": forbidden, "timeout_seconds": timeout}

    try:
        data = yaml.safe_load(contract_path.read_text(encoding="utf-8")) or {}
    except Exception as exc:
        raise QualificationError(f"Cannot parse boot contract {contract_path.name}: {exc}") from exc
    targets = data.get("targets") or {}
    cfg = targets.get(target_name)
    if not isinstance(cfg, dict):
        return {"required": required, "forbidden": forbidden, "timeout_seconds": timeout}

    chain: List[Dict[str, Any]] = []
    visited: set = set()
    node = cfg
    while isinstance(node, dict):
        chain.append(node)
        alias = node.get("alias_of")
        if not alias or alias in visited:
            break
        visited.add(alias)
        node = targets.get(alias)

    base = chain[-1]
    reqs: List[str] = []
    for marker in _extract_markers(base.get("required", [])):
        if marker not in reqs:
            reqs.append(marker)
    for node in chain:
        for marker in _extract_markers(node.get("also_required", [])):
            if marker not in reqs:
                reqs.append(marker)
    if reqs:
        required = reqs

    common_forbidden = _extract_markers((data.get("common") or {}).get("forbidden", []))
    forbidden_list = _extract_markers(base.get("forbidden", [])) or common_forbidden or list(DEFAULT_FORBIDDEN_MARKERS)
    if "BOOT_FAIL:" not in forbidden_list:
        forbidden_list.append("BOOT_FAIL:")
    forbidden = forbidden_list
    if isinstance(base.get("timeout_seconds"), (int, float)) and base["timeout_seconds"] > 0:
        timeout = float(base["timeout_seconds"])
    return {"required": required, "forbidden": forbidden, "timeout_seconds": timeout}


def classify_required_markers(required: Sequence[str]) -> Dict[str, List[str]]:
    buckets: Dict[str, List[str]] = {
        "kernel_boot": [],
        "console_readiness": [],
        "timer_evidence": [],
        "interrupt_evidence": [],
        "device_runtime_evidence": [],
    }
    for marker in required:
        if any(hint in marker for hint in DEVICE_MARKER_HINTS):
            buckets["device_runtime_evidence"].append(marker)
        elif any(hint in marker for hint in TIMER_MARKER_HINTS):
            buckets["timer_evidence"].append(marker)
        elif any(hint in marker for hint in IRQ_MARKER_HINTS):
            buckets["interrupt_evidence"].append(marker)
        elif any(marker.startswith(prefix) or prefix in marker for prefix in BOOT_MARKER_PREFIXES):
            buckets["kernel_boot"].append(marker)
        else:
            buckets["console_readiness"].append(marker)
    return buckets


# ---------------------------------------------------------------------------
# Manifest, target, build and artifact checks
# ---------------------------------------------------------------------------

def _manifest_check(candidate: Dict[str, Any], catalogue, repo_root: Path) -> Dict[str, str]:
    entry = catalogue.get(candidate["board"])
    if entry is None or not entry.manifest_path:
        return _check(
            "manifest_validation",
            STATUS_NOT_RUN,
            f"Board '{candidate['board']}' has no platform/boards manifest (target-backed virtual board).",
        )
    manifest_file = repo_root / entry.manifest_path
    try:
        manifest = load_board_manifest(manifest_file, repo_root=repo_root)
        validator = BoardValidator(manifest)
        ok = validator.validate_all()
    except Exception as exc:
        return _check(
            "manifest_validation",
            STATUS_FAIL,
            f"Failed to validate {entry.manifest_path}: {exc}",
        )
    if ok:
        return _check(
            "manifest_validation",
            STATUS_PASS,
            f"{entry.manifest_path}: all board manifest checks passed.",
        )
    failed = [
        f"{name} ({detail})"
        for name, passed, detail in validator.results
        if passed is False
    ]
    return _check(
        "manifest_validation",
        STATUS_FAIL,
        f"{entry.manifest_path} failed checks: " + "; ".join(failed),
    )


def _resolve_target(candidate: Dict[str, Any], repo_root: Path) -> Tuple[Any, Optional[Dict[str, str]]]:
    target_path = candidate["path"]
    buf = io.StringIO()
    try:
        with redirect_stdout(buf):
            target = resolve_yaml_target(target_path)
            validate_resolved_target(target, repo_root)
    except SystemExit as exc:
        message = buf.getvalue().strip() or f"target validation exited with code {exc.code}"
        return None, _check("target_composition", STATUS_FAIL, message)
    except Exception as exc:
        message = buf.getvalue().strip()
        detail = f"{message} ({exc})" if message else str(exc)
        return None, _check("target_composition", STATUS_FAIL, detail)
    detail = (
        f"{target.name}: arch={target.arch} board={target.board} "
        f"boot={target.boot.protocol}/{target.boot.artifact_format} "
        f"simulator={target.run.backend if target.run else 'none'}"
    )
    return target, _check("target_composition", STATUS_PASS, detail)


def _build_check(
    target,
    candidate: Dict[str, Any],
    repo_root: Path,
) -> Tuple[Dict[str, str], Optional[Dict[str, Any]]]:
    build_dir = get_output_root(target, repo_root)
    manifest_dir = get_manifest_dir(target, repo_root)
    build_manifest_path = manifest_dir / "build-manifest.json"
    run_manifest_path = manifest_dir / "run-manifest.json"
    rel_bm = _rel(build_manifest_path, repo_root)
    rel_rm = _rel(run_manifest_path, repo_root)

    if not build_manifest_path.is_file():
        return (
            _check(
                "build_verification",
                STATUS_BLOCKED,
                f"Missing build outputs: {rel_bm} does not exist; run build for {candidate['rel']} first.",
            ),
            None,
        )
    try:
        build_manifest = json.loads(build_manifest_path.read_text(encoding="utf-8"))
    except Exception as exc:
        return (
            _check("build_verification", STATUS_FAIL, f"Invalid {rel_bm}: {exc}"),
            None,
        )
    if build_manifest.get("target_name") and build_manifest.get("target_name") != target.name:
        return (
            _check(
                "build_verification",
                STATUS_FAIL,
                f"Stale build outputs: {rel_bm} target_name "
                f"'{build_manifest.get('target_name')}' does not match '{target.name}'.",
            ),
            None,
        )

    if build_manifest_path.stat().st_mtime < candidate["path"].stat().st_mtime:
        return (
            _check(
                "build_verification",
                STATUS_FAIL,
                f"Stale build outputs: {rel_bm} is older than target YAML {candidate['rel']}.",
            ),
            None,
        )

    if not run_manifest_path.is_file():
        return (
            _check(
                "build_verification",
                STATUS_BLOCKED,
                f"Missing packaged run manifest: {rel_rm} does not exist; package the target first.",
            ),
            None,
        )
    try:
        run_manifest = json.loads(run_manifest_path.read_text(encoding="utf-8"))
    except Exception as exc:
        return (
            _check("build_verification", STATUS_FAIL, f"Invalid {rel_rm}: {exc}"),
            None,
        )

    mismatches = []
    if run_manifest.get("target_name") != target.name:
        mismatches.append(
            f"target_name '{run_manifest.get('target_name')}' != '{target.name}'"
        )
    if run_manifest.get("arch") != target.arch:
        mismatches.append(f"arch '{run_manifest.get('arch')}' != '{target.arch}'")
    if str(run_manifest.get("board", "")) not in (target.board, candidate.get("board_raw")):
        mismatches.append(f"board '{run_manifest.get('board')}' != '{target.board}'")
    if mismatches:
        return (
            _check(
                "build_verification",
                STATUS_FAIL,
                f"Stale run manifest {rel_rm}: " + "; ".join(mismatches),
            ),
            None,
        )

    artifacts = run_manifest.get("artifacts") or {}
    boot_raw = artifacts.get("boot_artifact")
    if not boot_raw:
        return (
            _check(
                "build_verification",
                STATUS_FAIL,
                f"Run manifest {rel_rm} does not declare a boot_artifact.",
            ),
            None,
        )
    boot_path = _resolve_path(boot_raw, repo_root)
    if boot_path.is_file() and boot_path.stat().st_mtime < candidate["path"].stat().st_mtime:
        return (
            _check(
                "build_verification",
                STATUS_FAIL,
                f"Stale artifact: {_rel(boot_path, repo_root)} is older than target YAML {candidate['rel']}.",
            ),
            None,
        )

    return (
        _check(
            "build_verification",
            STATUS_PASS,
            f"Build outputs present: {rel_bm} and {rel_rm} for target {target.name}.",
        ),
        run_manifest,
    )


def _expected_artifact_record(
    manifest_dir: Path,
    artifact_path: Path,
    repo_root: Path,
) -> Tuple[Optional[str], Optional[int]]:
    product_manifest = manifest_dir / "product-manifest.json"
    if not product_manifest.is_file():
        return None, None
    try:
        data = json.loads(product_manifest.read_text(encoding="utf-8"))
    except Exception:
        return None, None
    target_rel = _rel(artifact_path, repo_root)
    for record in data.get("artifacts", []):
        if not isinstance(record, dict):
            continue
        raw_path = record.get("path")
        if not isinstance(raw_path, str):
            continue
        candidate = _resolve_path(raw_path, repo_root)
        if candidate == artifact_path.resolve() or raw_path == target_rel:
            sha = record.get("sha256")
            size = record.get("size_bytes")
            return (
                str(sha) if sha else None,
                int(size) if isinstance(size, int) else None,
            )
    return None, None


def _elf_arch_check(elf_path: Path, expected_arch: str) -> Tuple[bool, str]:
    expected = ELF_ARCH_EXPECTATIONS.get(expected_arch)
    if expected is None:
        return False, f"no ELF architecture expectation defined for '{expected_arch}'"
    try:
        data = elf_path.read_bytes()[:20]
    except OSError as exc:
        return False, f"cannot read {elf_path.name}: {exc}"
    if len(data) < 20 or data[:4] != b"\x7fELF":
        return False, f"{elf_path.name} is not a valid ELF binary"
    ei_class = data[4]
    ei_data = data[5]
    endian = "<" if ei_data == 1 else ">"
    e_machine = struct.unpack(endian + "H", data[18:20])[0]
    exp_class, exp_machine = expected
    if ei_class != exp_class or e_machine != exp_machine:
        return (
            False,
            f"{elf_path.name} ELF class={ei_class}, machine={e_machine} does not match "
            f"{expected_arch} (expected class={exp_class}, machine={exp_machine})",
        )
    return True, f"ELF class={ei_class}, machine={e_machine} matches {expected_arch}"


def _artifact_check(
    target,
    candidate: Dict[str, Any],
    run_manifest: Dict[str, Any],
    catalogue,
    repo_root: Path,
    artifact_override: Optional[str],
    expected_sha256: Optional[str],
) -> Tuple[Dict[str, str], List[Dict[str, Any]]]:
    if run_manifest is None:
        return _check("artifact_verification", STATUS_NOT_RUN, "not attempted: build outputs are unavailable."), []

    artifacts_map = run_manifest.get("artifacts") or {}
    raw_boot = artifact_override or artifacts_map.get("boot_artifact")
    if not raw_boot:
        return _check("artifact_verification", STATUS_FAIL, "No boot artifact path is declared."), []
    artifact_path = _resolve_path(raw_boot, repo_root)
    rel_artifact = _rel(artifact_path, repo_root)

    if not artifact_path.exists():
        return (
            _check("artifact_verification", STATUS_FAIL, f"Artifact missing: {rel_artifact}"),
            [{"path": rel_artifact, "exists": False}],
        )
    if not artifact_path.is_file():
        return (
            _check("artifact_verification", STATUS_FAIL, f"Artifact is not a file: {rel_artifact}"),
            [{"path": rel_artifact, "exists": True}],
        )

    size = artifact_path.stat().st_size
    if size <= 0:
        return (
            _check("artifact_verification", STATUS_FAIL, f"Artifact is empty: {rel_artifact}"),
            [{"path": rel_artifact, "size_bytes": size}],
        )

    sha = sha256_file(artifact_path)
    record: Dict[str, Any] = {
        "path": rel_artifact,
        "size_bytes": size,
        "sha256": sha,
        "expected_sha256": None,
        "architecture": target.arch,
    }

    header = artifact_path.read_bytes()[:4]
    if header == b"\x7fELF":
        elf_path = artifact_path
    else:
        canonical_raw = artifacts_map.get("canonical_elf")
        elf_path = _resolve_path(canonical_raw, repo_root) if canonical_raw else None
        if elf_path is None or not elf_path.is_file():
            return (
                _check(
                    "artifact_verification",
                    STATUS_FAIL,
                    f"Cannot verify architecture of {rel_artifact}: artifact is not ELF and no canonical ELF is available.",
                ),
                [record],
            )
    ok, arch_detail = _elf_arch_check(elf_path, target.arch)
    if not ok:
        record["elf_architecture"] = arch_detail
        return _check("artifact_verification", STATUS_FAIL, arch_detail), [record]
    record["elf_architecture"] = arch_detail

    # Optional board flash capacity check for non-ELF boot images.
    entry = catalogue.get(candidate["board"]) if catalogue else None
    if header != b"\x7fELF" and entry is not None and entry.manifest_path:
        try:
            manifest = load_board_manifest(repo_root / entry.manifest_path, repo_root=repo_root)
            flash = manifest.get_flash_region()
            if flash is not None and size > flash.length:
                return (
                    _check(
                        "artifact_verification",
                        STATUS_FAIL,
                        f"Artifact {rel_artifact} size ({size} bytes) exceeds flash capacity "
                        f"({flash.length} bytes) for board '{candidate['board']}'.",
                    ),
                    [record],
                )
        except Exception:
            pass

    expected_size = None
    expected = expected_sha256 or artifacts_map.get("boot_artifact_sha256")
    if expected is None:
        expected, expected_size = _expected_artifact_record(
            get_manifest_dir(target, repo_root), artifact_path, repo_root
        )
    if expected:
        record["expected_sha256"] = str(expected).lower()
    if expected and str(expected).lower() != sha.lower():
        return (
            _check(
                "artifact_verification",
                STATUS_FAIL,
                f"Artifact checksum mismatch for {rel_artifact}: expected {str(expected).lower()}, got {sha}.",
            ),
            [record],
        )
    if expected_size is not None and expected_size != size:
        return (
            _check(
                "artifact_verification",
                STATUS_FAIL,
                f"Artifact size mismatch for {rel_artifact}: expected {expected_size} bytes, got {size}.",
            ),
            [record],
        )

    verified = "checksum matches expected SHA-256" if expected else "SHA-256 recorded (no expected digest supplied)"
    return (
        _check(
            "artifact_verification",
            STATUS_PASS,
            f"{rel_artifact}: {size} bytes, {verified}, {arch_detail}.",
        ),
        [record],
    )


# ---------------------------------------------------------------------------
# Emulator probe
# ---------------------------------------------------------------------------

def _probe_qemu(qemu_name: str, machine: Optional[str]) -> Dict[str, Any]:
    tried: List[str] = []
    for exe in emulator_candidates(qemu_name):
        try:
            version_run = subprocess.run(
                [exe, "--version"], capture_output=True, text=True, timeout=5
            )
        except Exception as exc:
            tried.append(f"{exe} --version failed ({exc})")
            continue
        if version_run.returncode != 0:
            err = (version_run.stderr or version_run.stdout or "").strip().splitlines()
            reason = err[0] if err else f"exit code {version_run.returncode}"
            tried.append(f"{exe} --version failed ({reason})")
            continue
        version_lines = (version_run.stdout or version_run.stderr or "").strip().splitlines()
        version = version_lines[0].strip() if version_lines else "unknown"
        board = (machine or "").split(",")[0]
        if board:
            try:
                machine_run = subprocess.run(
                    [exe, "-machine", "help"], capture_output=True, text=True, timeout=10
                )
            except Exception as exc:
                tried.append(f"{exe} -machine help failed ({exc})")
                continue
            listing = machine_run.stdout or ""
            machines = frozenset(
                line.split(" ")[0] for line in listing.splitlines()[1:] if line.strip()
            )
            if board not in machines:
                tried.append(f"{exe} does not support machine '{board}'")
                continue
        return {"ok": True, "executable": exe, "version": version, "machine": machine}
    if not tried:
        tried.append(f"{qemu_name} not found on PATH or BHARAT_QEMU_DIR")
    return {"ok": False, "reason": "; ".join(tried)}


def _probe_renode() -> Dict[str, Any]:
    exe = find_renode_executable()
    if exe is None:
        return {
            "ok": False,
            "reason": "Renode executable not found (checked RENODE_PATH, PATH and standard install locations)",
        }
    version = "unknown"
    try:
        res = subprocess.run([str(exe), "--version"], capture_output=True, text=True, timeout=5)
        lines = (res.stdout or res.stderr or "").strip().splitlines()
        if lines:
            version = lines[0].strip()
    except Exception:
        pass
    return {"ok": True, "executable": str(exe), "version": version}


def _firmware_check(
    target,
    firmware_override: Optional[str],
) -> Dict[str, Any]:
    bootstrap = getattr(target.boot, "protocol", "")
    if bootstrap != "opensbi_payload":
        return {"required": False, "ok": True, "detail": "no external firmware required by boot protocol"}
    extra = [str(arg) for arg in (target.run.extra_args if target.run else [])]
    if any(arg == "-bios" or arg.startswith("-bios=") for arg in extra):
        return {
            "required": False,
            "ok": True,
            "detail": "firmware handled by target extra_args (-bios)",
        }
    if firmware_override:
        checked = [Path(firmware_override)]
    else:
        checked = list(OPENSBI_DEFAULT_PATHS.get(target.arch, []))
    for path in checked:
        if path.is_file():
            return {
                "required": True,
                "ok": True,
                "path": str(path),
                "firmware_flag": ["-bios", str(path)],
                "detail": f"OpenSBI firmware found at {path}",
            }
    checked_text = ", ".join(str(p) for p in checked) or f"no default OpenSBI path for {target.arch}"
    return {
        "required": True,
        "ok": False,
        "detail": (
            f"Missing OpenSBI firmware for {target.arch}; checked: {checked_text}. "
            "Install the firmware or pass --firmware PATH."
        ),
    }


# ---------------------------------------------------------------------------
# Bounded execution
# ---------------------------------------------------------------------------

def _terminate_process(proc: subprocess.Popen) -> None:
    if proc.poll() is not None:
        return
    try:
        proc.terminate()
        proc.wait(timeout=1.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        try:
            proc.wait(timeout=1.0)
        except subprocess.TimeoutExpired:
            pass
    except Exception:
        pass


def _run_qemu_bounded(
    manifest: Dict[str, Any],
    required: Sequence[str],
    forbidden: Sequence[str],
    timeout: float,
    repo_root: Path,
) -> ExecutionResult:
    result = ExecutionResult()
    prepared = json.loads(json.dumps(manifest))
    artifacts = prepared.setdefault("artifacts", {})
    for key in ("boot_artifact", "canonical_elf", "init_module", "dtb_path", "dtb_artifact"):
        if artifacts.get(key):
            artifacts[key] = str(_resolve_path(artifacts[key], repo_root))
    command = build_qemu_command(prepared, mode_override="smoke", display_override="headless")

    try:
        proc = subprocess.Popen(
            command,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
            start_new_session=os.name == "posix",
        )
    except Exception as exc:
        result.launch_error = f"failed to start emulator: {exc}"
        return result

    result.launched = True
    lines_q: "queue.Queue[str]" = queue.Queue()

    def reader(pipe):
        try:
            for line in pipe:
                lines_q.put(line)
        except Exception:
            pass
        finally:
            try:
                pipe.close()
            except Exception:
                pass

    thread = threading.Thread(target=reader, args=(proc.stdout,), daemon=True)
    thread.start()

    observed: List[str] = []
    lines: List[str] = []
    start = time.monotonic()
    deadline = start + timeout
    timed_out = False
    forbidden_hit = None
    failure_reason = None

    def absorb(new_lines: List[str]) -> None:
        nonlocal forbidden_hit, failure_reason
        for line in new_lines:
            lines.append(line)
            for marker in required:
                if marker not in observed and marker in line:
                    observed.append(marker)
            for marker in forbidden:
                if forbidden_hit is None and marker in line:
                    forbidden_hit = marker
                    failure_reason = f"Forbidden marker '{marker}' observed: {line.strip()}"

    while True:
        drained = False
        try:
            while True:
                batch = [lines_q.get_nowait()]
                while True:
                    try:
                        batch.append(lines_q.get_nowait())
                    except queue.Empty:
                        break
                absorb(batch)
                drained = True
                if forbidden_hit:
                    break
        except queue.Empty:
            pass
        if forbidden_hit:
            break
        if required and all(marker in observed for marker in required):
            break
        code = proc.poll()
        if code is not None:
            thread.join(timeout=0.5)
            tail: List[str] = []
            while True:
                try:
                    tail.append(lines_q.get_nowait())
                except queue.Empty:
                    break
            if tail:
                absorb(tail)
            result.exit_code = code
            if forbidden_hit is None and not (required and all(m in observed for m in required)):
                if code != 0:
                    failure_reason = (
                        f"Emulator exited unexpectedly with code {code} before all required markers were observed."
                    )
                else:
                    failure_reason = "Emulator exited before all required markers were observed."
            elif forbidden_hit is None and code != 0:
                failure_reason = f"Emulator exited with non-zero code {code}."
            break
        if time.monotonic() >= deadline:
            timed_out = True
            failure_reason = (
                f"Emulator timeout after {timeout:g}s before all required markers were observed."
            )
            break
        if not drained:
            time.sleep(0.02)

    _terminate_process(proc)
    thread.join(timeout=0.5)
    while True:
        try:
            absorb([lines_q.get_nowait()])
        except queue.Empty:
            break

    result.lines = lines
    result.timed_out = timed_out
    result.forbidden_hit = forbidden_hit
    result.failure_reason = failure_reason
    result.observed_markers = list(observed)
    return result


def _run_renode_bounded(
    manifest: Dict[str, Any],
    required: Sequence[str],
    forbidden: Sequence[str],
    timeout: float,
    log_dir: Path,
    repo_root: Path,
) -> ExecutionResult:
    result = ExecutionResult()
    prepared = json.loads(json.dumps(manifest))
    artifacts = prepared.setdefault("artifacts", {})
    for key in ("boot_artifact", "canonical_elf", "init_module", "dtb_path", "dtb_artifact"):
        if artifacts.get(key):
            artifacts[key] = str(_resolve_path(artifacts[key], repo_root))
    log_dir.mkdir(parents=True, exist_ok=True)
    manifest_path = log_dir / f"{prepared.get('target_name', 'target')}.run-manifest.json"
    manifest_path.write_text(json.dumps(prepared, indent=2), encoding="utf-8")
    try:
        with redirect_stdout(io.StringIO()):
            rc = run_renode(
                manifest_path,
                mode_override="smoke",
                display_override="headless",
                timeout_sec=int(max(1, round(timeout))),
            )
    except Exception as exc:
        result.launch_error = f"failed to start Renode: {exc}"
        return result
    result.launched = True
    log_path = manifest_path.parent / "boot.log"
    lines = []
    if log_path.is_file():
        lines = log_path.read_text(encoding="utf-8", errors="replace").splitlines(keepends=True)
    observed, forbidden_hit, forbidden_line = _marker_state(lines, required, forbidden)
    result.lines = lines
    result.observed_markers = observed
    result.forbidden_hit = forbidden_hit
    if forbidden_hit:
        result.failure_reason = f"Forbidden marker '{forbidden_hit}' observed: {forbidden_line}"
    elif required and not all(marker in observed for marker in required):
        missing = [marker for marker in required if marker not in observed]
        result.failure_reason = (
            f"Missing required boot markers: {', '.join(missing)} (Renode exit code {rc})."
        )
    return result


# ---------------------------------------------------------------------------
# Target qualification
# ---------------------------------------------------------------------------

def _marker_bucket_check(
    name: str,
    markers: Sequence[str],
    contract_label: str,
    result: Optional[ExecutionResult],
    not_attempted_reason: str,
    forbidden: Sequence[str],
) -> Dict[str, str]:
    if result is None:
        return _check(name, STATUS_NOT_RUN, f"not attempted: {not_attempted_reason}")
    if not markers:
        return _check(
            name,
            STATUS_NOT_RUN,
            f"no canonical {contract_label} markers in boot contract for this target.",
        )
    observed = set(result.observed_markers)
    missing = [marker for marker in markers if marker not in observed]
    if missing:
        detail = f"Missing canonical markers: {', '.join(missing)}"
        if result.timed_out:
            detail += " (emulator timeout)"
        elif result.exit_code is not None:
            detail += f" (emulator exit code {result.exit_code})"
        return _check(name, STATUS_FAIL, detail)
    if forbidden and any(marker in (result.failure_reason or "") for marker in forbidden) and name == "kernel_boot":
        return _check(name, STATUS_FAIL, result.failure_reason or "forbidden marker observed")
    return _check(
        name,
        STATUS_PASS,
        f"Observed {len(markers)}/{len(markers)} canonical markers: {', '.join(markers)}",
    )


def _emulator_launch_detail(
    simulator: str,
    emulator_info: Dict[str, Any],
    timeout: float,
    firmware: Dict[str, Any],
) -> str:
    parts = [f"{simulator} launched ({emulator_info.get('version', 'unknown')})"]
    machine = emulator_info.get("machine")
    if machine:
        parts.append(f"machine={machine}")
    parts.append(f"firmware={firmware.get('detail')}")
    parts.append(f"timeout={timeout:g}s")
    return "; ".join(parts)


def qualify_target(
    candidate: Dict[str, Any],
    catalogue,
    repo_root: Path,
    *,
    artifact: Optional[str] = None,
    expected_sha256: Optional[str] = None,
    firmware: Optional[str] = None,
    timeout: Optional[float] = None,
    log_dir: Optional[Path] = None,
) -> Dict[str, Any]:
    checks: Dict[str, Dict[str, str]] = {}
    runtime_reason = "prerequisite check failed or was blocked"
    report: Dict[str, Any] = {
        "target_name": candidate["name"],
        "target_yaml": candidate["rel"],
        "board_id": candidate["board"],
        "architecture": candidate["arch"],
        "memory_model": candidate.get("memory_model", "UNKNOWN"),
        "simulator": candidate.get("simulator", ""),
        "evidence_scope": EVIDENCE_SCOPE,
        "emulator": {"name": None, "path": None, "version": None, "machine": None},
        "status": STATUS_NOT_RUN,
        "partial": False,
        "artifacts": [],
        "serial_capture": None,
        "required_markers": [],
        "observed_markers": [],
        "forbidden_markers": [],
        "checks": [],
        "failure_reason": None,
    }

    checks["manifest_validation"] = _manifest_check(candidate, catalogue, repo_root)

    target, composition_check = _resolve_target(candidate, repo_root)
    checks["target_composition"] = composition_check
    if target is None:
        _not_run_remaining(checks, runtime_reason)
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    # Use resolved values for deterministic identity in the report.
    report["target_name"] = target.name
    report["architecture"] = target.arch
    report["board_id"] = candidate["board"] or target.board
    report["memory_model"] = candidate.get("memory_model", "UNKNOWN")

    build_check, run_manifest = _build_check(target, candidate, repo_root)
    checks["build_verification"] = build_check
    if run_manifest is None:
        runtime_reason = "build outputs are missing or stale"
        _not_run_remaining(checks, runtime_reason)
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    artifact_check, artifact_records = _artifact_check(
        target,
        candidate,
        run_manifest,
        catalogue,
        repo_root,
        artifact,
        expected_sha256,
    )
    checks["artifact_verification"] = artifact_check
    report["artifacts"] = artifact_records
    if artifact_check["status"] != STATUS_PASS:
        runtime_reason = "artifact verification failed"
        _not_run_remaining(checks, runtime_reason)
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    simulator = target.run.backend if target.run else candidate.get("simulator", "")
    report["simulator"] = simulator
    if simulator not in ("qemu", "renode"):
        checks["emulator_launch"] = _check(
            "emulator_launch",
            STATUS_FAIL,
            f"Unsupported simulator backend '{simulator}' for target {target.name}; "
            "supported backends are qemu and renode.",
        )
        _not_run_remaining(checks, "emulator launch failed")
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    firmware_info = _firmware_check(target, firmware)
    if simulator == "qemu":
        qemu_name = QEMU_BY_ARCH.get(target.arch)
        if not qemu_name:
            checks["emulator_launch"] = _check(
                "emulator_launch",
                STATUS_FAIL,
                f"No QEMU binary mapping for architecture '{target.arch}'.",
            )
            _not_run_remaining(checks, "emulator launch failed")
            checks_list = _finalize_checks(checks)
            report["checks"] = checks_list
            report["status"] = _overall_status(checks_list)
            return report
        probe = _probe_qemu(qemu_name, target.run.machine if target.run else None)
        if not probe.get("ok"):
            checks["emulator_launch"] = _check(
                "emulator_launch",
                STATUS_BLOCKED,
                f"QEMU unavailable or not runnable: {probe.get('reason')}",
            )
            _not_run_remaining(checks, "emulator launch was blocked")
            checks_list = _finalize_checks(checks)
            report["checks"] = checks_list
            report["status"] = _overall_status(checks_list)
            return report
        emulator_info = {
            "name": qemu_name,
            "path": probe["executable"],
            "version": probe["version"],
            "machine": probe.get("machine"),
            "firmware": firmware_info.get("detail"),
        }
    else:
        probe = _probe_renode()
        if not probe.get("ok"):
            checks["emulator_launch"] = _check(
                "emulator_launch", STATUS_BLOCKED, f"Renode unavailable: {probe.get('reason')}"
            )
            _not_run_remaining(checks, "emulator launch was blocked")
            checks_list = _finalize_checks(checks)
            report["checks"] = checks_list
            report["status"] = _overall_status(checks_list)
            return report
        emulator_info = {
            "name": "renode",
            "path": probe["executable"],
            "version": probe["version"],
            "machine": target.run.machine if target.run else None,
            "firmware": firmware_info.get("detail"),
        }

    report["emulator"] = {
        "name": emulator_info.get("name"),
        "path": emulator_info.get("path"),
        "version": emulator_info.get("version"),
        "machine": emulator_info.get("machine"),
        "firmware": emulator_info.get("firmware"),
    }

    if firmware_info.get("required") and not firmware_info.get("ok"):
        checks["emulator_launch"] = _check("emulator_launch", STATUS_BLOCKED, firmware_info["detail"])
        _not_run_remaining(checks, "emulator launch was blocked")
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    try:
        contract = load_boot_contract(repo_root, target.name)
    except QualificationError as exc:
        checks["emulator_launch"] = _check("emulator_launch", STATUS_FAIL, str(exc))
        _not_run_remaining(checks, "boot contract could not be loaded")
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    required = contract["required"]
    forbidden = contract["forbidden"]
    effective_timeout = float(timeout if timeout is not None else contract["timeout_seconds"])
    report["required_markers"] = list(required)
    report["forbidden_markers"] = list(forbidden)

    execution_manifest = json.loads(json.dumps(run_manifest))
    run_config = execution_manifest.setdefault("run_config", {})
    if firmware_info.get("firmware_flag"):
        extra = list(run_config.get("extra_args") or [])
        if not any(str(arg) == "-bios" or str(arg).startswith("-bios=") for arg in extra):
            extra = list(firmware_info["firmware_flag"]) + extra
        run_config["extra_args"] = extra

    if log_dir is None:
        log_dir = repo_root / "build" / "evidence" / "board-qualification"
    log_dir = Path(log_dir)
    serial_path = log_dir / f"{target.name}.serial.log"

    if simulator == "qemu":
        result = _run_qemu_bounded(execution_manifest, required, forbidden, effective_timeout, repo_root)
    else:
        result = _run_renode_bounded(
            execution_manifest, required, forbidden, effective_timeout, log_dir, repo_root
        )

    if not result.launched:
        checks["emulator_launch"] = _check(
            "emulator_launch",
            STATUS_BLOCKED,
            result.launch_error or "emulator did not start",
        )
        _not_run_remaining(checks, "emulator launch was blocked")
        checks_list = _finalize_checks(checks)
        report["checks"] = checks_list
        report["status"] = _overall_status(checks_list)
        return report

    # Emulator launch succeeded; record the command summary and bounded wait.
    checks["emulator_launch"] = _check(
        "emulator_launch",
        STATUS_PASS,
        _emulator_launch_detail(simulator, emulator_info, effective_timeout, firmware_info),
    )

    log_text = "".join(result.lines)
    try:
        log_dir.mkdir(parents=True, exist_ok=True)
        serial_path.write_text(log_text, encoding="utf-8")
        report["serial_capture"] = {
            "path": _rel(serial_path, repo_root),
            "bytes": len(log_text.encode("utf-8")),
            "lines": len(result.lines),
        }
    except Exception as exc:
        report["serial_capture"] = {"path": _rel(serial_path, repo_root), "error": str(exc)}

    buckets = classify_required_markers(required)
    observed = list(result.observed_markers)
    report["observed_markers"] = observed
    report["failure_reason"] = result.failure_reason

    checks["kernel_boot"] = _marker_bucket_check(
        "kernel_boot", buckets["kernel_boot"], "kernel boot", result, "", forbidden
    )
    checks["console_readiness"] = _marker_bucket_check(
        "console_readiness", buckets["console_readiness"], "console readiness", result, "", forbidden
    )
    checks["timer_evidence"] = _marker_bucket_check(
        "timer_evidence", buckets["timer_evidence"], "timer evidence", result, "", forbidden
    )
    checks["interrupt_evidence"] = _marker_bucket_check(
        "interrupt_evidence", buckets["interrupt_evidence"], "interrupt evidence", result, "", forbidden
    )
    checks["device_runtime_evidence"] = _marker_bucket_check(
        "device_runtime_evidence",
        buckets["device_runtime_evidence"],
        "device-specific runtime evidence",
        result,
        "",
        forbidden,
    )

    # A forbidden marker or unexpected exit must always fail the target even
    # when every required marker happened to be observed earlier.
    if result.forbidden_hit or (result.exit_code is not None and result.exit_code != 0):
        if checks["kernel_boot"]["status"] == STATUS_PASS:
            checks["kernel_boot"] = _check(
                "kernel_boot",
                STATUS_FAIL,
                result.failure_reason or "emulator failed after boot markers",
            )
        if not report["failure_reason"]:
            report["failure_reason"] = result.failure_reason

    checks_list = _finalize_checks(checks)
    report["checks"] = checks_list
    report["status"] = _overall_status(checks_list)
    report["partial"] = report["status"] == STATUS_PASS and any(
        c["status"] == STATUS_NOT_RUN for c in checks_list
    )
    return report


# ---------------------------------------------------------------------------
# Report assembly and CLI
# ---------------------------------------------------------------------------

def _renode_version_summary() -> Dict[str, Any]:
    probe = _probe_renode()
    if probe.get("ok"):
        return {"detected": True, "path": probe["executable"], "version": probe["version"]}
    return {"detected": False, "path": None, "version": None, "reason": probe.get("reason")}


def run_qualification(
    repo_root: Path = REPO_ROOT,
    *,
    arch: Optional[str] = None,
    simulator: Optional[str] = None,
    board: Optional[str] = None,
    target_names: Optional[Sequence[str]] = None,
    all_targets: bool = False,
    artifact: Optional[str] = None,
    expected_sha256: Optional[str] = None,
    firmware: Optional[str] = None,
    timeout: Optional[float] = None,
    log_dir: Optional[str] = None,
) -> Dict[str, Any]:
    root = Path(repo_root).resolve()
    if timeout is not None and (timeout <= 0 or timeout > 300):
        return {
            "schema_version": SCHEMA_VERSION,
            "kind": "board_qualification",
            "evidence_scope": EVIDENCE_SCOPE,
            "error": "timeout must be greater than 0 and at most 300 seconds.",
            "discovered_boards": [],
            "tools": _toolchain_versions(),
            "targets": [],
        }
    try:
        catalogue = load_board_catalogue(root)
    except (DuplicateBoardError, OSError, ValueError) as exc:
        return {
            "schema_version": SCHEMA_VERSION,
            "kind": "board_qualification",
            "evidence_scope": EVIDENCE_SCOPE,
            "error": f"Failed to load board catalogue: {exc}",
            "discovered_boards": [],
            "tools": _toolchain_versions(),
            "targets": [],
        }

    discovered = discovered_boards_summary(catalogue)
    try:
        selected = select_targets(
            root,
            catalogue,
            arch=arch,
            simulator=simulator,
            board=board,
            target_names=target_names,
            all_targets=all_targets,
        )
    except QualificationError as exc:
        return {
            "schema_version": SCHEMA_VERSION,
            "kind": "board_qualification",
            "evidence_scope": EVIDENCE_SCOPE,
            "error": str(exc),
            "discovered_boards": discovered,
            "tools": _toolchain_versions(),
            "targets": [],
        }

    resolved_log_dir = Path(log_dir) if log_dir else None
    if resolved_log_dir is not None and not resolved_log_dir.is_absolute():
        resolved_log_dir = root / resolved_log_dir

    target_reports = []
    for candidate in selected:
        target_reports.append(
            qualify_target(
                candidate,
                catalogue,
                root,
                artifact=artifact,
                expected_sha256=expected_sha256,
                firmware=firmware,
                timeout=timeout,
                log_dir=resolved_log_dir,
            )
        )

    summary = {status: 0 for status in STATUSES}
    for target_report in target_reports:
        summary[target_report["status"]] = summary.get(target_report["status"], 0) + 1

    tools = dict(_toolchain_versions())
    tools["renode"] = _renode_version_summary()

    return {
        "schema_version": SCHEMA_VERSION,
        "kind": "board_qualification",
        "evidence_scope": EVIDENCE_SCOPE,
        "discovered_boards": discovered,
        "tools": tools,
        "selection": {
            "arch": arch,
            "simulator": simulator,
            "board": board,
            "targets": list(target_names or []),
            "all": bool(all_targets),
        },
        "summary": summary,
        "targets": target_reports,
    }


def format_summary(report: Dict[str, Any]) -> str:
    lines: List[str] = []
    lines.append(f"Bharat-OS board qualification report (schema {report.get('schema_version', SCHEMA_VERSION)})")
    lines.append(f"Evidence scope: {report.get('evidence_scope', EVIDENCE_SCOPE)}")
    lines.append(f"Discovered boards: {len(report.get('discovered_boards', []))}")
    if report.get("error"):
        lines.append(f"ERROR: {report['error']}")
    for target in report.get("targets", []):
        lines.append("")
        lines.append(
            f"Target: {target.get('target_name')} "
            f"(arch={target.get('architecture')}, simulator={target.get('simulator')}, "
            f"board={target.get('board_id')})"
        )
        lines.append(
            f"Overall: {target.get('status')}" + (" (partial)" if target.get("partial") else "")
        )
        for check in target.get("checks", []):
            lines.append(f"  [{check['status']:<7}] {check['name']}: {check['detail']}")
        if target.get("failure_reason"):
            lines.append(f"  Failure: {target['failure_reason']}")
        capture = target.get("serial_capture")
        if capture:
            lines.append(f"  Serial capture: {capture.get('path')}")
    summary = report.get("summary")
    if summary:
        lines.append("")
        lines.append(
            "Summary: " + ", ".join(f"{status}={summary.get(status, 0)}" for status in STATUSES)
        )
    return "\n".join(lines)


def exit_code_for_report(report: Dict[str, Any]) -> int:
    if report.get("error"):
        return 1
    targets = report.get("targets", [])
    if not targets:
        return 1
    statuses = [t["status"] for t in targets]
    if STATUS_FAIL in statuses:
        return 1
    if STATUS_BLOCKED in statuses:
        return 3
    if all(status == STATUS_NOT_RUN for status in statuses):
        return 1
    return 0


def add_cli_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--arch", help="Filter discovered targets by architecture (e.g. arm32, riscv32, arm64)")
    parser.add_argument("--simulator", help="Filter discovered targets by simulator backend (qemu or renode)")
    parser.add_argument("--board", help="Qualify targets for a board id or alias from the unified board catalogue")
    parser.add_argument("--target", action="append", default=[], help="Qualify an explicit target name or YAML path (repeatable)")
    parser.add_argument("--all", action="store_true", help="Qualify every dynamically discovered simulator target")
    parser.add_argument("--artifact", help="Verify an explicit artifact path instead of the run manifest boot_artifact")
    parser.add_argument("--expected-sha256", help="Expected SHA-256 digest for the verified artifact")
    parser.add_argument("--firmware", help="Explicit firmware path for OpenSBI boot targets")
    parser.add_argument("--timeout", type=float, help="Bounded emulator timeout in seconds (1-300)")
    parser.add_argument("--report", help="Write the deterministic JSON evidence report to this path")
    parser.add_argument("--log-dir", help="Directory for captured serial console logs")
    parser.add_argument("--format", choices=["text", "json"], default="text", help="Output format")


def run_cli(args: argparse.Namespace, repo_root: Path = REPO_ROOT) -> int:
    report = run_qualification(
        repo_root,
        arch=getattr(args, "arch", None),
        simulator=getattr(args, "simulator", None),
        board=getattr(args, "board", None),
        target_names=getattr(args, "target", None) or None,
        all_targets=getattr(args, "all", False),
        artifact=getattr(args, "artifact", None),
        expected_sha256=getattr(args, "expected_sha256", None),
        firmware=getattr(args, "firmware", None),
        timeout=getattr(args, "timeout", None),
        log_dir=getattr(args, "log_dir", None),
    )
    payload = json.dumps(report, indent=2, sort_keys=True) + "\n"
    report_path = getattr(args, "report", None)
    if report_path:
        path = Path(report_path)
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(payload, encoding="utf-8")
        except OSError as exc:
            if getattr(args, "format", "text") == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_summary(report))
            print(f"ERROR: failed to write report {path}: {exc}", file=sys.stderr)
            return 1
    if getattr(args, "format", "text") == "json":
        sys.stdout.write(payload)
    else:
        print(format_summary(report))
        if report_path:
            print(f"Report written to: {report_path}")
    return exit_code_for_report(report)


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="qualify.py",
        description="Run bounded board qualification and emit deterministic JSON evidence.",
    )
    add_cli_arguments(parser)
    parsed = parser.parse_args(argv)
    return run_cli(parsed, REPO_ROOT)


if __name__ == "__main__":
    sys.exit(main())
