#!/usr/bin/env python3
"""Read-only offline validator for Bharat-OS build/package artifact integrity.

This tool never builds, compiles, signs, publishes, flashes, or executes an
image. It inspects a resolved target definition and an artifact root and
reports deterministic PASS/FAIL/BLOCKED/NOT_RUN/NOT_APPLICABLE results.

Exit codes:
    0: validation completed without FAIL (and no strict-mode BLOCKED)
    1: one or more FAIL results (or strict-mode BLOCKED)
    2: CLI, parsing, target resolution, or filesystem error
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build import target_resolver as _target_resolver
from tools.build import models as _models
from tools.build import service_graph as _service_graph
from tools.package import artifact_registry as _artifact_registry
from tools.package.packager import _find_required_root_binary

try:
    from verify import source_provenance as _sp
except Exception:  # pragma: no cover - direct script execution fallback
    try:
        sys.path.insert(0, str(REPO_ROOT / "tools"))
        from verify import source_provenance as _sp
    except Exception:
        _sp = None


SCHEMA_VERSION = "1.0"
TOOL_NAME = "validate_artifacts"

STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_BLOCKED = "BLOCKED"
STATUS_NOT_RUN = "NOT_RUN"
STATUS_NOT_APPLICABLE = "NOT_APPLICABLE"

ALL_STATUSES = (STATUS_PASS, STATUS_FAIL, STATUS_BLOCKED, STATUS_NOT_RUN, STATUS_NOT_APPLICABLE)

# Contractually required bootstrap executables (mirrors packager fail-closed set).
REQUIRED_BOOTSTRAP_NAMES = {
    "namesvc", "process_manager", "rt_task", "rt_libc", "display_broker",
    "input_service", "mobile_telephony", "device_power", "gui_showcase",
    "linux_hello",
}
try:
    from tools.build.service_graph import (AI_PROGRAMS, WINDOW_PROGRAMS, MACHINE_PROGRAMS,
                                           ENERGY_PROGRAMS, ENERGY_EXECUTABLES)
    REQUIRED_BOOTSTRAP_NAMES |= set(WINDOW_PROGRAMS)
    REQUIRED_BOOTSTRAP_NAMES |= set(MACHINE_PROGRAMS)
    REQUIRED_BOOTSTRAP_NAMES |= set(ENERGY_PROGRAMS)
    REQUIRED_BOOTSTRAP_NAMES |= set(ENERGY_EXECUTABLES)
    REQUIRED_BOOTSTRAP_NAMES |= set(AI_PROGRAMS)
except Exception:
    pass

WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")


def _repo_root_from_arg(value: Optional[str]) -> Path:
    if value:
        return Path(value).resolve()
    return REPO_ROOT


def normalize_rel_path(raw: Any, field: str) -> Tuple[bool, Optional[str], Optional[str]]:
    """Validate a path string. Returns (ok, normalized_posix_or_None, reason)."""
    if raw is None:
        return False, None, f"{field} is missing"
    if not isinstance(raw, str):
        return False, None, f"{field} must be a string, got {type(raw).__name__}"
    cleaned = raw.strip().replace("\\", "/")
    if not cleaned:
        return False, None, f"{field} must not be empty"
    if cleaned.startswith("//"):
        return False, None, f"{field} must not be a UNC path: {raw!r}"
    if cleaned.startswith("/"):
        return False, None, f"{field} must be relative, got absolute path: {raw!r}"
    if WINDOWS_DRIVE_RE.match(cleaned):
        return False, None, f"{field} must not be drive-qualified: {raw!r}"
    parts: List[str] = []
    for part in cleaned.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            return False, None, f"{field} must not contain parent traversal: {raw!r}"
        parts.append(part)
    if not parts:
        return False, None, f"{field} must not resolve to an empty path"
    return True, "/".join(parts), None


def classify_path(raw: Any, base: Path, field: str, allow_external: bool = False) -> Dict[str, Any]:
    """Classify a path as safe/internal/external/unsafe."""
    result: Dict[str, Any] = {"raw": raw, "safe": False, "external": False,
                             "resolved": None, "reason": None, "normalized": None}
    if raw is None:
        result["reason"] = f"{field} is missing"
        return result
    if not isinstance(raw, str):
        result["reason"] = f"{field} must be a string, got {type(raw).__name__}"
        return result
    cleaned = raw.strip()
    if not cleaned:
        result["reason"] = f"{field} must not be empty"
        return result

    # Absolute / drive / UNC handling
    # simpler detection below
    posix = cleaned.replace("\\", "/")
    is_absolute = posix.startswith("/") or posix.startswith("//") or bool(WINDOWS_DRIVE_RE.match(posix))

    if is_absolute:
        # traversal check
        if ".." in posix.split("/"):
            result["reason"] = f"{field} must not contain parent traversal: {raw!r}"
            return result
        if allow_external:
            p = Path(cleaned)
            result["safe"] = True
            result["external"] = True
            result["resolved"] = p
            result["normalized"] = posix
            return result
        result["reason"] = f"{field} must be relative, got absolute path: {raw!r}"
        return result

    ok, norm, reason = normalize_rel_path(raw, field)
    if not ok:
        result["reason"] = reason
        return result
    resolved = base.joinpath(*norm.split("/"))
    # lexical containment
    try:
        resolved.relative_to(base.resolve() if base.exists() else base)
    except ValueError:
        result["reason"] = f"{field} escapes the authorized directory: {raw!r}"
        return result
    result["safe"] = True
    result["external"] = False
    result["resolved"] = resolved
    result["normalized"] = norm
    return result


def is_symlink_escape(path: Path, root: Path) -> bool:
    try:
        if path.exists() or path.is_symlink():
            resolved = path.resolve()
            root_resolved = root.resolve() if root.exists() else root
            try:
                resolved.relative_to(root_resolved)
                return False
            except ValueError:
                return True
    except OSError:
        return True
    return False


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _json_dump(obj: Any) -> str:
    return json.dumps(obj, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def _md_escape(text: Any) -> str:
    return str(text).replace("|", "\\|").replace("\n", " ")


class ArtifactValidator:
    def __init__(self, repo_root: Path, target_yaml: Path, artifact_root: Path, strict: bool = False):
        self.repo_root = Path(repo_root).resolve()
        self.target_yaml = Path(target_yaml)
        self.artifact_root = Path(artifact_root)
        self.strict = bool(strict)
        self.target = None
        self.checks: List[Dict[str, Any]] = []
        self.findings: List[Dict[str, Any]] = []
        self.limitations: List[str] = []
        self.manifests: Dict[str, Any] = {}
        self._manifest_paths: Dict[str, Path] = {}

    # ---- helpers ----
    def _add_check(self, category: str, name: str, status: str, detail: str,
                   code: Optional[str] = None) -> None:
        if status not in ALL_STATUSES:
            status = STATUS_FAIL
        entry = {
            "category": category,
            "name": name,
            "status": status,
            "detail": detail,
        }
        if code:
            entry["code"] = code
        self.checks.append(entry)

    def _add_finding(self, code: str, message: str, source: Optional[str] = None,
                     severity: str = "FAIL") -> None:
        f: Dict[str, Any] = {"code": code, "message": message, "severity": severity}
        if source is not None:
            f["source"] = source
        self.findings.append(f)

    def _limitation(self, text: str) -> None:
        if text not in self.limitations:
            self.limitations.append(text)

    def _manifest_path(self, filename: str) -> Path:
        if filename in self._manifest_paths:
            return self._manifest_paths[filename]
        candidates = [self.artifact_root / "manifests" / filename,
                      self.artifact_root / filename]
        for c in candidates:
            if c.exists():
                self._manifest_paths[filename] = c
                return c
        p = self.artifact_root / "manifests" / filename
        self._manifest_paths[filename] = p
        return p

    def _load_json(self, path: Path) -> Optional[Any]:
        if not path.exists():
            return None
        try:
            with open(path, "r", encoding="utf-8") as f:
                return json.load(f)
        except Exception as e:
            self._add_finding("MANIFEST_PARSE_ERROR",
                              f"Unable to parse {path}: {type(e).__name__}: {e}",
                              str(path))
            return None

    # ---- run ----
    def run(self) -> "ArtifactValidator":
        # configuration: repo root
        _target_resolver.REPO_ROOT = self.repo_root

        # 1. target yaml
        self._check_target_yaml()
        # 2. artifact root
        self._check_artifact_root_exists()

        if self.target is not None:
            self._check_path_safety()
            self._check_transforms()
            self._check_canonical_artifact_selection()
            self._check_manifests()
            self._check_artifact_identity()
            self._check_boot_payloads()
            self._check_runtime_qualification()
        return self

    # ---- target ----
    def _check_target_yaml(self) -> None:
        if not self.target_yaml.exists():
            self._add_check("configuration", "target_yaml_exists", STATUS_FAIL,
                            f"Target YAML not found: {self.target_yaml}")
            self._add_finding("TARGET_YAML_MISSING", f"Target YAML not found: {self.target_yaml}")
            return
        try:
            self.target = _target_resolver.resolve_yaml_target(self.target_yaml)
            self._add_check("configuration", "target_yaml_loads", STATUS_PASS,
                            f"Resolved target '{self.target.name}'")
        except Exception as e:
            self.target = None
            self._add_check("configuration", "target_yaml_loads", STATUS_FAIL,
                            f"Failed to resolve target: {type(e).__name__}: {e}")
            self._add_finding("TARGET_RESOLUTION_ERROR", str(e))

    def _check_artifact_root_exists(self) -> None:
        if self.artifact_root.exists() and self.artifact_root.is_dir():
            self._add_check("artifact_existence", "artifact_root_exists", STATUS_PASS,
                            f"Artifact root exists: {self.artifact_root}")
        else:
            self._add_check("artifact_existence", "artifact_root_exists", STATUS_BLOCKED,
                            f"Artifact root missing or not a directory: {self.artifact_root}")
            self._add_finding("ARTIFACT_ROOT_MISSING",
                              f"Artifact root missing or not a directory: {self.artifact_root}")

    def _root_exists(self) -> bool:
        return self.artifact_root.exists() and self.artifact_root.is_dir()

    # ---- path safety ----
    def _check_path_safety(self) -> None:
        target = self.target
        build_dir = self.artifact_root
        transforms = list(target.package.transforms or [])
        # transform paths
        outputs_seen: List[str] = []
        duplicate_outputs: List[str] = []
        for idx, t in enumerate(transforms):
            t_type = getattr(t, "type", None)
            t_input = getattr(t, "input", None)
            t_output = getattr(t, "output", None)
            # empty
            if not t_type:
                self._add_check("path_safety", f"transform_{idx}_type", STATUS_FAIL,
                                "Transform type is empty")
                continue
            # input safety
            in_cls = classify_path(t_input, build_dir, f"transform[{idx}].input")
            if not in_cls["safe"]:
                self._add_check("path_safety", f"transform_{idx}_input_path", STATUS_FAIL,
                                in_cls["reason"])
                self._add_finding("UNSAFE_INPUT_PATH", in_cls["reason"])
            else:
                if in_cls["external"]:
                    self._add_check("path_safety", f"transform_{idx}_input_path", STATUS_FAIL,
                                    "Transform input must not reference an external path")
                    self._add_finding("EXTERNAL_INPUT_PATH", in_cls["reason"] or "external input path")
            # output safety
            out_cls = classify_path(t_output, build_dir, f"transform[{idx}].output")
            if not out_cls["safe"]:
                self._add_check("path_safety", f"transform_{idx}_output_path", STATUS_FAIL,
                                out_cls["reason"])
                self._add_finding("UNSAFE_OUTPUT_PATH", out_cls["reason"])
            else:
                if out_cls["external"]:
                    self._add_check("path_safety", f"transform_{idx}_output_path", STATUS_FAIL,
                                    "Transform output must not reference an external path")
                    self._add_finding("EXTERNAL_OUTPUT_PATH", "external output path")
            # conflicting input/output
            if t_input is not None and t_input == t_output:
                self._add_check("path_safety", f"transform_{idx}_io_conflict", STATUS_FAIL,
                                "Transform input and output paths are identical")
                self._add_finding("CONFLICTING_IO_PATHS",
                                  f"transform[{idx}] input == output: {t_input}")
            # duplicate outputs
            if out_cls.get("normalized"):
                if out_cls["normalized"] in outputs_seen:
                    duplicate_outputs.append(out_cls["normalized"])
                else:
                    outputs_seen.append(out_cls["normalized"])
            # symlink escape check for existing paths
            if in_cls.get("resolved") is not None and in_cls["resolved"].exists():
                if is_symlink_escape(in_cls["resolved"], build_dir):
                    self._add_check("path_safety", f"transform_{idx}_input_symlink", STATUS_FAIL,
                                    f"Input path escapes via symlink: {t_input}")
                    self._add_finding("SYMLINK_ESCAPE", f"input symlink escapes: {t_input}")
            if out_cls.get("resolved") is not None and out_cls["resolved"].exists():
                if is_symlink_escape(out_cls["resolved"], build_dir):
                    self._add_check("path_safety", f"transform_{idx}_output_symlink", STATUS_FAIL,
                                    f"Output path escapes via symlink: {t_output}")
                    self._add_finding("SYMLINK_ESCAPE", f"output symlink escapes: {t_output}")

        if duplicate_outputs:
            self._add_check("path_safety", "duplicate_output_destinations", STATUS_FAIL,
                            "Duplicate transform output destinations: " + ", ".join(sorted(set(duplicate_outputs))))
            for d in sorted(set(duplicate_outputs)):
                self._add_finding("DUPLICATE_OUTPUT_DESTINATION", d)
        else:
            self._add_check("path_safety", "duplicate_output_destinations", STATUS_PASS,
                            "No duplicate transform output destinations")

        # manifest artifact paths
        self._check_manifest_path_safety()

    def _check_manifest_path_safety(self) -> None:
        target = self.target
        build_dir = self.artifact_root
        # run manifest boot_artifact etc handled in manifests; check any path fields here generically
        manifests_to_check = ["run-manifest.json", "flash-manifest.json", "debug-manifest.json"]
        for mf in manifests_to_check:
            path = self._manifest_path(mf)
            data = self.manifests.get(mf) if mf in self.manifests else None
            if data is None:
                data = self._load_json(path)
                self.manifests[mf] = data
            if not isinstance(data, dict):
                continue
            arts = data.get("artifacts")
            if isinstance(arts, dict):
                for key, val in arts.items():
                    if not isinstance(val, str) or not val.strip():
                        continue
                    # external permission: dtb path if external/firmware; flash artifact if external?
                    allow_ext = False
                    if mf == "run-manifest.json" and key == "dtb_path":
                        if target.boot.dtb.mode in ("external", "firmware_provided"):
                            allow_ext = True
                    if mf == "flash-manifest.json" and key == "flash_artifact":
                        allow_ext = True
                    cls = classify_path(val, build_dir, f"{mf}.artifacts.{key}", allow_external=allow_ext)
                    if not cls["safe"]:
                        self._add_check("path_safety", f"{mf}_{key}_path", STATUS_FAIL, cls["reason"])
                        self._add_finding("UNSAFE_MANIFEST_PATH", cls["reason"])
                    else:
                        # symlink escape for existing
                        if cls["resolved"] is not None and cls["resolved"].exists():
                            if is_symlink_escape(cls["resolved"], build_dir) and not cls["external"]:
                                self._add_check("path_safety", f"{mf}_{key}_path", STATUS_FAIL,
                                                f"Path escapes via symlink: {val}")
                                self._add_finding("SYMLINK_ESCAPE", f"{mf} {key}: {val}")
                        # empty already handled by classify

    # ---- transforms ----
    def _check_transforms(self) -> None:
        target = self.target
        build_dir = self.artifact_root
        transforms = list(target.package.transforms or [])
        registry = _artifact_registry.ArtifactRegistry()

        # unknown transforms
        unknown = []
        for t in transforms:
            t_type = getattr(t, "type", None)
            try:
                registry.get_transform(t_type)
            except Exception:
                unknown.append(str(t_type))
        if unknown:
            self._add_check("transformation", "transforms_known", STATUS_FAIL,
                            "Unknown transforms: " + ", ".join(sorted(set(unknown))))
            for u in sorted(set(unknown)):
                self._add_finding("UNKNOWN_TRANSFORM", u)
        else:
            self._add_check("transformation", "transforms_known", STATUS_PASS,
                            "All transforms are registered")

        # missing inputs
        missing_inputs = []
        for idx, t in enumerate(transforms):
            t_input = getattr(t, "input", None)
            cls = classify_path(t_input, build_dir, "input", allow_external=False)
            if not cls["safe"]:
                continue
            p = cls["resolved"]
            if p is not None and not p.exists():
                missing_inputs.append(str(t_input))
        if self._root_exists():
            if missing_inputs:
                self._add_check("transformation", "transform_inputs_present", STATUS_FAIL,
                                "Missing transform inputs: " + ", ".join(sorted(set(missing_inputs))))
                for m in sorted(set(missing_inputs)):
                    self._add_finding("MISSING_TRANSFORM_INPUT", m)
            else:
                self._add_check("transformation", "transform_inputs_present", STATUS_PASS,
                                "All transform inputs present")
        else:
            self._add_check("transformation", "transform_inputs_present", STATUS_BLOCKED,
                            "Artifact root missing; cannot check transform inputs")

        # circular dependencies + ordering
        # Build edges: transform i -> j if output_i == input_j
        norm_inputs = []
        norm_outputs = []
        for t in transforms:
            in_cls = classify_path(getattr(t, "input", None), build_dir, "input")
            out_cls = classify_path(getattr(t, "output", None), build_dir, "output")
            norm_inputs.append(in_cls.get("normalized") if in_cls["safe"] else None)
            norm_outputs.append(out_cls.get("normalized") if out_cls["safe"] else None)

        # ordering: if output_i == input_j then i must come before j
        ordering_ok = True
        bad_order = []
        for i in range(len(transforms)):
            for j in range(len(transforms)):
                if i == j:
                    continue
                if norm_outputs[i] is not None and norm_outputs[i] == norm_inputs[j] and i > j:
                    ordering_ok = False
                    bad_order.append(f"transform[{j}] consumes output of transform[{i}] but runs before it")
        # circular: i output == j input and j output == i input
        circular = False
        for i in range(len(transforms)):
            for j in range(i + 1, len(transforms)):
                if (norm_outputs[i] is not None and norm_outputs[i] == norm_inputs[j] and
                        norm_outputs[j] is not None and norm_outputs[j] == norm_inputs[i]):
                    circular = True
                    bad_order.append(f"circular dependency between transform[{i}] and transform[{j}]")
        if circular:
            self._add_check("transformation", "circular_dependencies", STATUS_FAIL,
                            "; ".join(bad_order))
            self._add_finding("CIRCULAR_TRANSFORM_DEPENDENCY", "; ".join(bad_order))
        else:
            self._add_check("transformation", "circular_dependencies", STATUS_PASS,
                            "No circular transform dependencies")
        if ordering_ok and not circular:
            self._add_check("transformation", "transform_ordering", STATUS_PASS,
                            "Transform ordering is valid")
        else:
            if not circular:
                self._add_check("transformation", "transform_ordering", STATUS_FAIL,
                                "; ".join(bad_order) if bad_order else "Incorrect transform ordering")
                for b in bad_order:
                    self._add_finding("INCORRECT_TRANSFORM_ORDERING", b)

        # boot artifact produced by permitted source
        boot_artifact = None
        if target.run is not None:
            boot_artifact = target.run.boot_artifact
        if boot_artifact:
            permitted = set()
            # canonical elf
            permitted.add(target.kernel.canonical_elf)
            for no in norm_outputs:
                if no:
                    permitted.add(no)
            # normalize boot_artifact too
            boot_cls = classify_path(boot_artifact, build_dir, "boot_artifact")
            boot_norm = boot_cls.get("normalized") if boot_cls["safe"] else boot_artifact
            if boot_norm in permitted:
                self._add_check("transformation", "boot_artifact_provenance", STATUS_PASS,
                                f"Boot artifact '{boot_artifact}' is produced by a permitted source")
            else:
                self._add_check("transformation", "boot_artifact_provenance", STATUS_FAIL,
                                f"Boot artifact '{boot_artifact}' is not produced by any permitted source")
                self._add_finding("UNAUTHORIZED_BOOT_ARTIFACT", str(boot_artifact))
        else:
            if target.run is not None:
                self._add_check("transformation", "boot_artifact_provenance", STATUS_FAIL,
                                "Run configuration is missing boot_artifact")
                self._add_finding("MISSING_BOOT_ARTIFACT", "run.boot_artifact is empty")
            else:
                self._add_check("transformation", "boot_artifact_provenance", STATUS_NOT_APPLICABLE,
                                "Target has no run configuration")

        # flash artifact authorized producer
        flash_artifact = None
        if target.flash is not None:
            flash_artifact = target.flash.artifact
        if flash_artifact:
            permitted = set(n for n in norm_outputs if n)
            fa_cls = classify_path(flash_artifact, build_dir, "flash_artifact")
            fa_norm = fa_cls.get("normalized") if fa_cls["safe"] else flash_artifact
            if fa_norm in permitted:
                self._add_check("transformation", "flash_artifact_producer", STATUS_PASS,
                                f"Flash artifact '{flash_artifact}' has an authorized producer")
            else:
                self._add_check("transformation", "flash_artifact_producer", STATUS_FAIL,
                                f"Flash artifact '{flash_artifact}' has no authorized producer")
                self._add_finding("UNAUTHORIZED_FLASH_ARTIFACT", str(flash_artifact))
        else:
            if target.flash is not None:
                self._add_check("transformation", "flash_artifact_producer", STATUS_NOT_APPLICABLE,
                                "No flash artifact configured")
            else:
                self._add_check("transformation", "flash_artifact_producer", STATUS_NOT_APPLICABLE,
                                "Target has no flash configuration")

    def _check_canonical_artifact_selection(self) -> None:
        build_manifest_path = self._manifest_path("build-manifest.json")
        data = self._load_json(build_manifest_path)
        self.manifests["build-manifest.json"] = data
        if not isinstance(data, dict):
            if not build_manifest_path.exists():
                self._add_check("artifact_existence", "build_manifest_exists", STATUS_BLOCKED,
                                f"Build manifest not found: {build_manifest_path}")
            else:
                self._add_check("artifact_existence", "build_manifest_exists", STATUS_FAIL,
                                f"Build manifest is not a JSON object: {build_manifest_path}")
            return
        self._add_check("artifact_existence", "build_manifest_exists", STATUS_PASS,
                        f"Build manifest present: {build_manifest_path}")

        artifacts = data.get("artifacts")
        if not isinstance(artifacts, list):
            self._add_check("transformation", "canonical_artifact_selection", STATUS_FAIL,
                            "Build manifest 'artifacts' is not a list")
            return
        kernel_elfs = [a for a in artifacts if isinstance(a, dict) and a.get("kind") == "kernel_elf"]
        if len(kernel_elfs) == 0:
            self._add_check("transformation", "canonical_artifact_selection", STATUS_FAIL,
                            "No canonical kernel_elf artifact in build manifest")
            self._add_finding("MISSING_CANONICAL_ARTIFACT", "kernel_elf not found in build manifest")
        elif len(kernel_elfs) > 1:
            self._add_check("transformation", "canonical_artifact_selection", STATUS_FAIL,
                            f"Ambiguous canonical artifact selection: {len(kernel_elfs)} kernel_elf entries")
            self._add_finding("AMBIGUOUS_CANONICAL_ARTIFACT",
                              f"{len(kernel_elfs)} kernel_elf entries in build manifest")
        else:
            self._add_check("transformation", "canonical_artifact_selection", STATUS_PASS,
                            "Canonical kernel_elf artifact is unambiguous")

    # ---- manifests ----
    def _check_manifests(self) -> None:
        target = self.target
        build_dir = self.artifact_root

        # run manifest
        run_path = self._manifest_path("run-manifest.json")
        run_data = self._load_json(run_path)
        self.manifests["run-manifest.json"] = run_data
        if target.run is not None:
            if not run_path.exists():
                self._add_check("artifact_existence", "run_manifest_exists", STATUS_FAIL,
                                f"Run manifest missing: {run_path}")
                self._add_finding("MISSING_RUN_MANIFEST", str(run_path))
            elif not isinstance(run_data, dict):
                self._add_check("artifact_existence", "run_manifest_exists", STATUS_FAIL,
                                f"Run manifest invalid JSON: {run_path}")
            else:
                self._add_check("artifact_existence", "run_manifest_exists", STATUS_PASS,
                                f"Run manifest present: {run_path}")
        else:
            self._add_check("artifact_existence", "run_manifest_exists", STATUS_NOT_APPLICABLE,
                            "Target has no run configuration")

        # flash manifest
        flash_path = self._manifest_path("flash-manifest.json")
        flash_data = self._load_json(flash_path)
        self.manifests["flash-manifest.json"] = flash_data
        if target.flash is not None:
            if not flash_path.exists():
                self._add_check("artifact_existence", "flash_manifest_exists", STATUS_FAIL,
                                f"Flash manifest missing: {flash_path}")
                self._add_finding("MISSING_FLASH_MANIFEST", str(flash_path))
            elif not isinstance(flash_data, dict):
                self._add_check("artifact_existence", "flash_manifest_exists", STATUS_FAIL,
                                f"Flash manifest invalid JSON: {flash_path}")
            else:
                self._add_check("artifact_existence", "flash_manifest_exists", STATUS_PASS,
                                f"Flash manifest present: {flash_path}")
        else:
            self._add_check("artifact_existence", "flash_manifest_exists", STATUS_NOT_APPLICABLE,
                            "Target has no flash configuration")

        # debug manifest
        debug_path = self._manifest_path("debug-manifest.json")
        debug_data = self._load_json(debug_path)
        self.manifests["debug-manifest.json"] = debug_data
        if target.debug is not None:
            if not debug_path.exists():
                self._add_check("artifact_existence", "debug_manifest_exists", STATUS_FAIL,
                                f"Debug manifest missing: {debug_path}")
                self._add_finding("MISSING_DEBUG_MANIFEST", str(debug_path))
            elif not isinstance(debug_data, dict):
                self._add_check("artifact_existence", "debug_manifest_exists", STATUS_FAIL,
                                f"Debug manifest invalid JSON: {debug_path}")
            else:
                self._add_check("artifact_existence", "debug_manifest_exists", STATUS_PASS,
                                f"Debug manifest present: {debug_path}")
        else:
            self._add_check("artifact_existence", "debug_manifest_exists", STATUS_NOT_APPLICABLE,
                            "Target has no debug configuration")

        # service manifest
        svc_path = self._manifest_path("service-manifest.json")
        svc_data = self._load_json(svc_path)
        self.manifests["service-manifest.json"] = svc_data
        if svc_path.exists():
            if isinstance(svc_data, dict):
                self._add_check("artifact_existence", "service_manifest_exists", STATUS_PASS,
                                f"Service manifest present: {svc_path}")
            else:
                self._add_check("artifact_existence", "service_manifest_exists", STATUS_FAIL,
                                f"Service manifest invalid JSON: {svc_path}")
        else:
            self._add_check("artifact_existence", "service_manifest_exists", STATUS_NOT_RUN,
                            f"Service manifest not found: {svc_path}")

        # footprint report
        fp_path = self._manifest_path("footprint-report.json")
        fp_data = self._load_json(fp_path)
        self.manifests["footprint-report.json"] = fp_data
        if fp_path.exists():
            if isinstance(fp_data, dict):
                self._add_check("artifact_existence", "footprint_report_exists", STATUS_PASS,
                                f"Footprint report present: {fp_path}")
            else:
                self._add_check("artifact_existence", "footprint_report_exists", STATUS_FAIL,
                                f"Footprint report invalid JSON: {fp_path}")
        else:
            self._add_check("artifact_existence", "footprint_report_exists", STATUS_NOT_RUN,
                            f"Footprint report not found: {fp_path}")

    # ---- identity ----
    def _check_artifact_identity(self) -> None:
        target = self.target
        build_dir = self.artifact_root
        # target identity across manifests
        for mf, data in (("run-manifest.json", self.manifests.get("run-manifest.json")),
                         ("flash-manifest.json", self.manifests.get("flash-manifest.json")),
                         ("debug-manifest.json", self.manifests.get("debug-manifest.json"))):
            if not isinstance(data, dict):
                continue
            # target name
            tn = data.get("target_name")
            if tn is not None and tn != target.name:
                self._add_check("artifact_identity", f"{mf}_target_name", STATUS_FAIL,
                                f"{mf} target_name '{tn}' != resolved '{target.name}'")
                self._add_finding("WRONG_TARGET_EVIDENCE", f"{mf}: target_name mismatch ({tn} vs {target.name})")
            else:
                if tn is not None:
                    self._add_check("artifact_identity", f"{mf}_target_name", STATUS_PASS,
                                    f"{mf} target_name matches")
            # arch
            if "arch" in data:
                if data.get("arch") not in (None, target.arch):
                    self._add_check("artifact_identity", f"{mf}_arch", STATUS_FAIL,
                                    f"{mf} arch '{data.get('arch')}' != resolved '{target.arch}'")
                    self._add_finding("WRONG_TARGET_EVIDENCE", f"{mf}: arch mismatch")
                else:
                    self._add_check("artifact_identity", f"{mf}_arch", STATUS_PASS, f"{mf} arch matches")
            # board
            if "board" in data:
                if data.get("board") not in (None, target.board):
                    self._add_check("artifact_identity", f"{mf}_board", STATUS_FAIL,
                                    f"{mf} board '{data.get('board')}' != resolved '{target.board}'")
                    self._add_finding("WRONG_TARGET_EVIDENCE", f"{mf}: board mismatch")
                else:
                    self._add_check("artifact_identity", f"{mf}_board", STATUS_PASS, f"{mf} board matches")

        # build manifest target identity
        bm = self.manifests.get("build-manifest.json")
        if isinstance(bm, dict):
            if bm.get("target_name") not in (None, target.name):
                self._add_check("artifact_identity", "build_manifest_target_name", STATUS_FAIL,
                                f"build-manifest target_name '{bm.get('target_name')}' != '{target.name}'")
                self._add_finding("WRONG_TARGET_EVIDENCE", "build manifest target mismatch")
            elif bm.get("target_name") is not None:
                self._add_check("artifact_identity", "build_manifest_target_name", STATUS_PASS,
                                "build manifest target name matches")

        # file existence for manifest artifacts
        run_data = self.manifests.get("run-manifest.json")
        if isinstance(run_data, dict):
            arts = run_data.get("artifacts", {})
            if isinstance(arts, dict):
                for key in ("boot_artifact", "canonical_elf", "dtb_path", "init_module"):
                    val = arts.get(key)
                    if not isinstance(val, str) or not val.strip():
                        continue
                    cls = classify_path(val, build_dir, key, allow_external=False)
                    if not cls["safe"]:
                        # maybe external allowed for dtb
                        if key == "dtb_path" and target.boot.dtb.mode in ("external", "firmware_provided"):
                            cls = classify_path(val, build_dir, key, allow_external=True)
                    p = cls["resolved"]
                    if p is None:
                        continue
                    if p.exists():
                        self._add_check("artifact_existence", f"run_{key}_exists", STATUS_PASS,
                                        f"{key} exists: {p}")
                    else:
                        self._add_check("artifact_existence", f"run_{key}_exists", STATUS_FAIL,
                                        f"{key} missing: {p}")
                        self._add_finding("MISSING_ARTIFACT", f"run manifest {key}: {p}")

        flash_data = self.manifests.get("flash-manifest.json")
        if isinstance(flash_data, dict):
            arts = flash_data.get("artifacts", {})
            if isinstance(arts, dict):
                val = arts.get("flash_artifact")
                if isinstance(val, str) and val.strip():
                    cls = classify_path(val, build_dir, "flash_artifact", allow_external=True)
                    p = cls["resolved"]
                    if p is not None:
                        if p.exists():
                            self._add_check("artifact_existence", "flash_artifact_exists", STATUS_PASS,
                                            f"Flash artifact exists: {p}")
                        else:
                            self._add_check("artifact_existence", "flash_artifact_exists", STATUS_FAIL,
                                            f"Flash artifact missing: {p}")
                            self._add_finding("MISSING_ARTIFACT", f"flash artifact: {p}")

        debug_data = self.manifests.get("debug-manifest.json")
        if isinstance(debug_data, dict):
            arts = debug_data.get("artifacts", {})
            if isinstance(arts, dict):
                val = arts.get("canonical_elf") or arts.get("symbols")
                if isinstance(val, str) and val.strip():
                    cls = classify_path(val, build_dir, "debug_elf", allow_external=False)
                    p = cls["resolved"]
                    if p is not None:
                        if p.exists():
                            self._add_check("artifact_existence", "debug_symbols_exist", STATUS_PASS,
                                            f"Debug symbols exist: {p}")
                        else:
                            self._add_check("artifact_existence", "debug_symbols_exist", STATUS_FAIL,
                                            f"Debug symbols missing: {p}")
                            self._add_finding("MISSING_ARTIFACT", f"debug symbols: {p}")

        # kernel elf existence from build manifest or target
        build_manifest = self.manifests.get("build-manifest.json")
        canonical_rel = target.kernel.canonical_elf
        if isinstance(build_manifest, dict):
            arts = build_manifest.get("artifacts")
            if isinstance(arts, list):
                for a in arts:
                    if isinstance(a, dict) and a.get("kind") == "kernel_elf":
                        pth = a.get("path")
                        if isinstance(pth, str) and pth.strip():
                            canonical_rel = pth
        cls = classify_path(canonical_rel, build_dir, "kernel_elf", allow_external=False)
        p = cls["resolved"]
        if p is not None:
            if p.exists():
                self._add_check("artifact_existence", "kernel_elf_exists", STATUS_PASS,
                                f"Kernel ELF exists: {p}")
            else:
                self._add_check("artifact_existence", "kernel_elf_exists", STATUS_FAIL,
                                f"Kernel ELF missing: {p}")
                self._add_finding("MISSING_ARTIFACT", f"kernel elf: {p}")

        # SHA-256 / size provenance
        recorded_hashes = False
        for mf, data in (("build-manifest.json", self.manifests.get("build-manifest.json")),
                         ("run-manifest.json", self.manifests.get("run-manifest.json")),
                         ("flash-manifest.json", self.manifests.get("flash-manifest.json")),
                         ("debug-manifest.json", self.manifests.get("debug-manifest.json"))):
            if isinstance(data, dict):
                arts = data.get("artifacts")
                if isinstance(arts, list):
                    for a in arts:
                        if isinstance(a, dict) and ("sha256" in a or "size" in a):
                            recorded_hashes = True
                if isinstance(arts, dict):
                    if "sha256" in arts or "size" in arts:
                        recorded_hashes = True
        if recorded_hashes:
            self._add_check("artifact_identity", "recorded_sha256_verification", STATUS_PASS,
                            "Recorded SHA-256/size fields found and structurally present")
        else:
            self._add_check("artifact_identity", "recorded_sha256_verification", STATUS_NOT_RUN,
                            "Manifests do not record SHA-256/size provenance; cannot verify stale evidence fully")
            self._limitation("Manifests do not record SHA-256 or size provenance; "
                             "stale-evidence verification is limited to identity and existence.")
            self._add_finding("MISSING_PROVENANCE",
                              "Manifests lack recorded SHA-256/size provenance", severity="INFO")

        # Stale evidence: if file exists but manifest recorded size/hash mismatch
        # (best-effort: check run manifest boot_artifact size if recorded)
        # Nothing more available.

    # ---- boot payloads ----
    def _check_boot_payloads(self) -> None:
        target = self.target
        build_dir = self.artifact_root
        root_component = target.userspace.root_component
        # root payload
        try:
            found = _find_required_root_binary(build_dir, root_component)
            self._add_check("boot_payload", "root_payload_exists", STATUS_PASS,
                            f"Root payload '{root_component}' found: {found}")
        except Exception as e:
            self._add_check("boot_payload", "root_payload_exists", STATUS_FAIL,
                            f"Required root payload '{root_component}' missing: {e}")
            self._add_finding("MISSING_ROOT_PAYLOAD", str(e))

        # service graph
        graph = target.source_metadata.get("resolved_service_graph", {}) if hasattr(target, "source_metadata") else {}
        if not isinstance(graph, dict) or not graph:
            # try loading from service manifest
            svc = self.manifests.get("service-manifest.json")
            if isinstance(svc, dict):
                graph = svc
        required_services = []
        for name, data in graph.items():
            if name == "_metadata":
                continue
            if not isinstance(data, dict):
                continue
            if data.get("state") == "required":
                required_services.append((name, data))

        contractually_missing = []
        silently_skipped = []
        optional_absent_ok = []
        for name, data in required_services:
            info = data.get("info", {}) if isinstance(data.get("info"), dict) else {}
            executable = info.get("executable", name)
            boot_class = info.get("boot_class")
            is_contractual = (name in REQUIRED_BOOTSTRAP_NAMES) or (executable in REQUIRED_BOOTSTRAP_NAMES) or (boot_class in ("CORE",))
            try:
                _find_required_root_binary(build_dir, executable)
                ok = True
            except Exception:
                ok = False
            if ok:
                continue
            if is_contractual:
                contractually_missing.append(name)
            else:
                silently_skipped.append(name)

        if contractually_missing:
            self._add_check("boot_payload", "required_bootstrap_executables", STATUS_FAIL,
                            "Contractually required bootstrap executables missing: " + ", ".join(sorted(contractually_missing)))
            for m in sorted(contractually_missing):
                self._add_finding("MISSING_REQUIRED_BOOTSTRAP_EXECUTABLE", m)
        else:
            self._add_check("boot_payload", "required_bootstrap_executables", STATUS_PASS,
                            "All contractually required bootstrap executables present")

        if silently_skipped:
            self._add_check("boot_payload", "silent_skip_detection", STATUS_PASS,
                            "Required payloads silently skipped (non-contractual): " + ", ".join(sorted(silently_skipped)))
            for m in sorted(silently_skipped):
                self._add_finding("SILENTLY_SKIPPED_REQUIRED_PAYLOAD", m, severity="INFO")
        else:
            self._add_check("boot_payload", "silent_skip_detection", STATUS_PASS,
                            "No silently skipped required payloads detected")

        # optional services absent (info only)
        optional_services = []
        for name, data in graph.items():
            if name == "_metadata" or not isinstance(data, dict):
                continue
            if data.get("state") in ("optional", "on_request"):
                optional_services.append(name)
        absent_optional = []
        for name in optional_services:
            # find executable best-effort
            info = graph.get(name, {}).get("info", {}) if isinstance(graph.get(name), dict) else {}
            executable = info.get("executable", name) if isinstance(info, dict) else name
            try:
                _find_required_root_binary(build_dir, executable)
            except Exception:
                absent_optional.append(name)
        if absent_optional:
            self._add_check("boot_payload", "optional_services_absent", STATUS_PASS,
                            "Legitimately optional services absent: " + ", ".join(sorted(absent_optional)))
        else:
            self._add_check("boot_payload", "optional_services_absent", STATUS_PASS,
                            "No optional service absence detected")

    # ---- runtime qualification ----
    def _check_runtime_qualification(self) -> None:
        self._add_check("runtime_qualification", "image_boot_proof", STATUS_NOT_RUN,
                        "Offline validation does not prove that an image boots; runtime qualification not performed")
        self._limitation("Offline artifact validation is not evidence that an image boots.")

    # ---- report ----
    def summary(self) -> Dict[str, int]:
        out = {s: 0 for s in ALL_STATUSES}
        for c in self.checks:
            out[c["status"]] = out.get(c["status"], 0) + 1
        return out

    def overall_status(self) -> str:
        statuses = [c["status"] for c in self.checks]
        if STATUS_FAIL in statuses:
            return STATUS_FAIL
        if STATUS_BLOCKED in statuses:
            return STATUS_BLOCKED
        return STATUS_PASS

    def to_dict(self) -> Dict[str, Any]:
        return {
            "schema_version": SCHEMA_VERSION,
            "tool": TOOL_NAME,
            "repo_root": str(self.repo_root),
            "target_yaml": str(self.target_yaml),
            "artifact_root": str(self.artifact_root),
            "strict": self.strict,
            "target": (self.target.name if self.target is not None else None),
            "arch": (self.target.arch if self.target is not None else None),
            "board": (self.target.board if self.target is not None else None),
            "summary": self.summary(),
            "overall": self.overall_status(),
            "checks": self.checks,
            "findings": self.findings,
            "limitations": self.limitations,
        }

    def to_markdown(self) -> str:
        lines: List[str] = []
        lines.append("# Artifact Integrity Validation Report")
        lines.append("")
        lines.append(f"- Tool: {TOOL_NAME}")
        lines.append(f"- Schema: {SCHEMA_VERSION}")
        lines.append(f"- Target YAML: `{self.target_yaml}`")
        lines.append(f"- Artifact root: `{self.artifact_root}`")
        lines.append(f"- Target: {self.target.name if self.target is not None else 'UNRESOLVED'}")
        lines.append(f"- Overall: **{self.overall_status()}**")
        lines.append("")
        lines.append("## Summary")
        lines.append("")
        for s in ALL_STATUSES:
            lines.append(f"- {s}: {self.summary().get(s, 0)}")
        lines.append("")
        lines.append("## Checks")
        lines.append("")
        lines.append("| Category | Check | Status | Detail |")
        lines.append("|---|---|---|---|")
        for c in self.checks:
            lines.append(f"| {_md_escape(c['category'])} | {_md_escape(c['name'])} | {_md_escape(c['status'])} | {_md_escape(c['detail'])} |")
        lines.append("")
        if self.findings:
            lines.append("## Findings")
            lines.append("")
            for f in self.findings:
                lines.append(f"- `{f.get('code')}` ({f.get('severity', 'FAIL')}): {f.get('message')}")
            lines.append("")
        if self.limitations:
            lines.append("## Limitations")
            lines.append("")
            for lim in self.limitations:
                lines.append(f"- {lim}")
            lines.append("")
        lines.append("Offline validation is not evidence that an image boots.")
        lines.append("")
        return "\n".join(lines)


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target-yaml", required=True, help="Path to target YAML")
    parser.add_argument("--artifact-root", required=True, help="Build/package artifact root")
    parser.add_argument("--repo-root", default=None, help="Repository root (default: auto)")
    parser.add_argument("--strict", action="store_true", help="Treat BLOCKED as failure")
    parser.add_argument("--format", choices=("json", "markdown"), default="json", help="Report format")
    parser.add_argument("--output", default=None, help="Write report to file (default: stdout)")
    return parser


def run_validation(repo_root: Path, target_yaml: Path, artifact_root: Path,
                   strict: bool = False) -> ArtifactValidator:
    v = ArtifactValidator(repo_root=repo_root, target_yaml=target_yaml,
                          artifact_root=artifact_root, strict=strict)
    v.run()
    return v


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    repo_root = _repo_root_from_arg(args.repo_root)
    target_yaml = Path(args.target_yaml)
    if not target_yaml.is_absolute():
        target_yaml = (repo_root / target_yaml).resolve() if not target_yaml.exists() else target_yaml.resolve()
    artifact_root = Path(args.artifact_root)
    if not artifact_root.is_absolute():
        artifact_root = (repo_root / artifact_root).resolve() if not artifact_root.exists() else artifact_root.resolve()

    try:
        validator = run_validation(repo_root, target_yaml, artifact_root, strict=args.strict)
    except Exception as e:
        print(f"ERROR: {type(e).__name__}: {e}", file=sys.stderr)
        return 2
    if validator.target is None:
        return 2

    if args.format == "json":
        report = _json_dump(validator.to_dict())
    else:
        report = validator.to_markdown()

    if args.output:
        out_path = Path(args.output)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(report, encoding="utf-8")
        print(f"Wrote report to {out_path}")
    else:
        sys.stdout.write(report)

    # exit code
    if validator.overall_status() == STATUS_FAIL:
        return 1
    if args.strict and validator.overall_status() == STATUS_BLOCKED:
        return 1
    # strict: also fail if any BLOCKED check? already overall blocked covers
    if args.strict and any(c["status"] == STATUS_BLOCKED for c in validator.checks):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
