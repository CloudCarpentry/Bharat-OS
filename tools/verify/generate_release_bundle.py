#!/usr/bin/env python3
"""Deterministic offline release evidence and attribution packager (FB-007F).

Builds a release evidence bundle for a Bharat-OS product from existing
supply-chain tooling:

- ``generate_product_sbom.py`` (FB-007E) supplies the product-specific SPDX
  SBOM and inclusion evidence.
- ``license_inventory.py`` (FB-007) supplies license and attribution evidence.
- ``source_provenance.py`` (FB-007B/007C) supplies provenance evidence.
- ``vulnerability_report.py`` (FB-007D) supplies the offline advisory report.

The tool is read-only with respect to the product builder, third-party
sources, kernel and CI. It never invents a license, copyright holder, product
version or compliance conclusion. Missing evidence is never reported as PASS.
Exit codes:
    0: bundle generated; no integrity conflict (non-strict mode may contain
       explicitly labelled PARTIAL/NOT_RUN/BLOCKED/synthetic results).
    1: integrity conflict or strict-mode violation.
    2: fatal CLI, input, schema or path-safety error.
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import stat
import sys
import zipfile
from pathlib import Path, PurePosixPath
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

try:
    from tools.verify import generate_product_sbom as gps
    from tools.verify import generate_sbom as gs
    from tools.verify import license_inventory as li
    from tools.verify import source_provenance as sp
    from tools.verify import vulnerability_report as vr
except ImportError:  # direct script execution
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.verify import generate_product_sbom as gps
    from tools.verify import generate_sbom as gs
    from tools.verify import license_inventory as li
    from tools.verify import source_provenance as sp
    from tools.verify import vulnerability_report as vr


TOOL_NAME = "generate_release_bundle.py"
TOOL_VERSION = "1.0.0"
MANIFEST_SCHEMA_VERSION = 1
READINESS_SCHEMA = "bharat-os.release-readiness.v1"
REPORT_SCHEMA = "bharat-os.release-bundle.v1"
ZIP_TOP_LEVEL = "release-evidence"
DEFAULT_LICENSE_DIR = "third_party"
DEFAULT_OUTPUT_DIR = "release-evidence"
MAX_JSON_BYTES = 64 * 1024 * 1024
MAX_LICENSE_FILE_BYTES = 4 * 1024 * 1024

PASS = "PASS"
FAIL = "FAIL"
BLOCKED = "BLOCKED"
NOT_RUN = "NOT_RUN"
PARTIAL = "PARTIAL"
UNKNOWN = "UNKNOWN"
ALL_GATE_STATUSES = (PASS, FAIL, BLOCKED, NOT_RUN, PARTIAL, UNKNOWN)

GATE_IDS = (
    "build",
    "packaging",
    "product_sbom_completeness",
    "dependency_provenance",
    "vulnerability_assessment",
    "host_testing",
    "qemu_testing",
    "real_hardware_testing",
    "memory_and_resource_budgets",
    "licensing_review",
)

REQUIRED_BUNDLE_FILES = (
    "RELEASE-MANIFEST.json",
    "RELEASE-NOTES.md",
    "THIRD-PARTY-NOTICES.txt",
    "SHA256SUMS",
    "sbom/product.spdx.json",
    "sbom/product-evidence.json",
    "provenance/source-provenance.json",
    "provenance/product-manifest.json",
    "security/vulnerability-report.json",
    "qualification/test-results.json",
    "qualification/footprint-report.json",
    "qualification/release-readiness.json",
)

NON_DISTRIBUTED_ARTIFACT_KINDS = frozenset(
    {
        "build_manifest",
        "run_manifest",
        "pack_report",
        "footprint_report",
        "service_manifest",
        "kernel_map",
        "artifact_map",
    }
)

DISCLAIMER = (
    "This release evidence bundle is factual repository and build evidence only. "
    "It is not a legal compliance conclusion, certification or commercial "
    "compliance statement, and it does not prove the absence of vulnerabilities."
)

SYNTHETIC_NOTE = (
    "This bundle is built from clearly labelled synthetic fixture data. It is not "
    "genuine product build evidence and real product qualification is BLOCKED."
)

REVIEW_FINDING_CODES = frozenset(
    {
        "MULTIPLE_LICENSE_FILES",
        "COMPOUND_LICENSE_EXPRESSION",
        "MULTIPLE_DECLARED_LICENSES",
        "LICENSE_EVIDENCE_MISSING",
        "LICENSE_ID_UNKNOWN",
        "VERSION_UNKNOWN",
        "SOURCE_UNKNOWN",
        "REVISION_UNKNOWN",
        "METADATA_INVALID",
        "SYMLINK_ESCAPES_REPO",
        "BROKEN_SYMLINK",
        "SCAN_ERROR",
    }
)

UNSAFE_FINDING_CODES = frozenset({"SYMLINK_ESCAPES_REPO", "BROKEN_SYMLINK", "SCAN_ERROR"})

_WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")
_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
_COPYRIGHT_LINE_RE = re.compile(r"(?im)^\s*(copyright(?:\s*\(c\))?\s+\S.*|©.*)$")
TEST_STATUS_ALIASES = {
    "NOT_TESTED": NOT_RUN,
    "SKIPPED": NOT_RUN,
    "NOT_RUN": NOT_RUN,
    "NOT_VERIFIED": NOT_RUN,
    "SYNTHETIC": PARTIAL,
    "VERIFIED": PASS,
    "PASSED": PASS,
    "FAILED": FAIL,
    "ERROR": FAIL,
}


class InputError(Exception):
    """Fatal CLI, input, schema or path-safety error. Exit code 2."""


# ---------------------------------------------------------------------------
# Small deterministic helpers and path safety
# ---------------------------------------------------------------------------


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def canonical_json(value: Any) -> str:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def json_text(value: Any) -> str:
    return json.dumps(value, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def normalize_relative_path(value: Any, field: str = "path") -> str:
    """Normalize a repository/bundle relative path to POSIX form.

    Backslashes from Windows manifests are accepted. Absolute paths, drive
    prefixes, NUL bytes and ``..`` traversal are rejected.
    """
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f"{field}: path must be a non-empty string")
    text = value.strip().replace("\\", "/")
    if "\x00" in text:
        raise ValueError(f"{field}: path contains NUL byte")
    if text.startswith("//") or text.startswith("/") or _WINDOWS_DRIVE_RE.match(text):
        raise ValueError(f"{field}: absolute path is not permitted: '{value}'")
    parts = [part for part in text.split("/") if part not in ("", ".")]
    if any(part == ".." for part in parts):
        raise ValueError(f"{field}: path traversal is not permitted: '{value}'")
    if not parts:
        raise ValueError(f"{field}: path is empty: '{value}'")
    return PurePosixPath(*parts).as_posix()


def _is_within(child: Path, root: Path) -> bool:
    try:
        child.resolve(strict=False).relative_to(root.resolve(strict=False))
        return True
    except ValueError:
        return False


def resolve_repo_input(raw: Any, repo_root: Path, label: str, *, must_exist: bool = True) -> Tuple[Path, str]:
    """Resolve a CLI/input path inside the repository root without following escapes."""
    if not isinstance(raw, str) or not raw.strip():
        raise InputError(f"{label}: path must be a non-empty string")
    text = raw.strip()
    norm = text.replace("\\", "/")
    if "\x00" in norm:
        raise InputError(f"{label}: path contains NUL byte")
    if norm.startswith("//") or norm.startswith("/") or _WINDOWS_DRIVE_RE.match(norm):
        candidate = Path(text)
        if not candidate.is_absolute():
            raise InputError(f"{label}: invalid absolute path: '{raw}'")
        if ".." in norm.split("/"):
            raise InputError(f"{label}: path traversal is not permitted: '{raw}'")
    else:
        parts = [part for part in norm.split("/") if part not in ("", ".")]
        if any(part == ".." for part in parts):
            raise InputError(f"{label}: path traversal is not permitted: '{raw}'")
        if not parts:
            raise InputError(f"{label}: path is empty: '{raw}'")
        candidate = repo_root / PurePosixPath(*parts)
    root = repo_root.resolve()
    resolved = candidate.resolve(strict=False)
    if not _is_within(resolved, root):
        raise InputError(f"{label}: path escapes repository root: '{raw}'")
    try:
        rel = resolved.relative_to(root).as_posix()
    except ValueError as exc:
        raise InputError(f"{label}: path escapes repository root: '{raw}'") from exc
    if not rel or rel == ".":
        raise InputError(f"{label}: path resolves to repository root: '{raw}'")
    if must_exist and not resolved.exists():
        raise InputError(f"{label}: path does not exist: '{raw}'")
    return resolved, rel


def resolve_safe_repo_path(raw: Any, repo_root: Path, field: str) -> Tuple[Path, str]:
    """Resolve a manifest/evidence relative path; raise InputError on unsafe paths."""
    try:
        rel = normalize_relative_path(raw, field)
    except ValueError as exc:
        raise InputError(str(exc)) from exc
    root = repo_root.resolve()
    resolved = (root / PurePosixPath(*rel.split("/"))).resolve(strict=False)
    if not _is_within(resolved, root):
        raise InputError(f"{field}: path escapes repository root: '{raw}'")
    return resolved, rel


def _resolve_output_dir(raw: str, repo_root: Path) -> Path:
    path, _rel = resolve_repo_input(raw, repo_root, "--output-dir", must_exist=False)
    if path.exists():
        if path.is_symlink() or not path.is_dir():
            raise InputError(f"--output-dir must be a directory and not a symlink: '{raw}'")
        if any(path.iterdir()):
            raise InputError(
                f"--output-dir already exists and is not empty; refusing to overwrite: '{raw}'"
            )
    # Refuse an existing symlink anywhere between repo root and the output dir.
    root = repo_root.resolve()
    current = root
    for part in path.relative_to(root).parts:
        current = current / part
        if current.exists() and current.is_symlink():
            raise InputError(f"--output-dir path contains a symlink: '{raw}'")
    return path


def _read_bytes_bounded(path: Path, label: str, limit: int) -> bytes:
    try:
        if not path.is_file():
            raise InputError(f"{label} is not a regular file: '{path}'")
        if path.stat().st_size > limit:
            raise InputError(f"{label} exceeds {limit} byte limit: '{path}'")
        return path.read_bytes()
    except OSError as exc:
        raise InputError(f"cannot read {label} '{path}': {exc}") from exc


def _load_json_file(path: Path, label: str, limit: int = MAX_JSON_BYTES) -> Any:
    data = _read_bytes_bounded(path, label, limit)
    try:
        return json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise InputError(f"cannot parse {label} '{path}': {exc}") from exc


def _append_finding(findings: List[Dict[str, str]], code: str, message: str, *, scope: str = "") -> None:
    item = {"code": code, "message": message}
    if scope:
        item["scope"] = scope
    if item not in findings:
        findings.append(item)


def _normalize_test_status(value: Any) -> Tuple[str, Optional[str]]:
    if isinstance(value, dict):
        value = value.get("status")
    if value is None:
        return UNKNOWN, "status is missing"
    if not isinstance(value, str) or not value.strip():
        return UNKNOWN, f"invalid status value: {value!r}"
    key = value.strip().upper().replace("-", "_")
    mapped = TEST_STATUS_ALIASES.get(key, key)
    if mapped not in ALL_GATE_STATUSES:
        return UNKNOWN, f"unrecognized status '{value}' treated as UNKNOWN"
    return mapped, None


def _map_manifest_qualification(value: Any, label: str) -> Tuple[str, str]:
    if value is None:
        return UNKNOWN, f"manifest qualification.{label} is missing"
    if not isinstance(value, str) or not value.strip():
        return UNKNOWN, f"manifest qualification.{label} is not a string"
    raw = value.strip()
    upper = raw.upper()
    if upper == "SYNTHETIC":
        return PARTIAL, f"manifest qualification.{label} is SYNTHETIC (not real qualification evidence)"
    mapped = TEST_STATUS_ALIASES.get(upper, upper)
    if mapped in ALL_GATE_STATUSES:
        return mapped, f"manifest qualification.{label} reports {raw}"
    return UNKNOWN, f"manifest qualification.{label} reports unrecognized status '{raw}'"


# ---------------------------------------------------------------------------
# License, attribution and provenance evidence
# ---------------------------------------------------------------------------


def _extract_copyright_lines(text: str) -> List[str]:
    lines: List[str] = []
    for match in _COPYRIGHT_LINE_RE.finditer(text):
        line = " ".join(match.group(1).split())
        if line and len(line) <= 400 and line not in lines:
            lines.append(line)
    return sorted(lines)


def _collect_license_evidence(
    repo_root: Path,
    license_dir_raw: str,
    product_evidence: Dict[str, Any],
    product_manifest: Dict[str, Any],
) -> Tuple[Dict[str, Any], Dict[str, bytes], Dict[str, Any]]:
    """Run existing FB-007 inventory and build license/attribution records."""
    license_dir_path, license_dir_rel = resolve_repo_input(
        license_dir_raw, repo_root, "--license-dir", must_exist=False
    )
    if not license_dir_path.exists() or not license_dir_path.is_dir():
        raise InputError(f"--license-dir does not exist or is not a directory: '{license_dir_raw}'")
    try:
        inventory_report, had_scanner_error = li.run_inventory(repo_root, [license_dir_rel])
    except li.ScannerError as exc:
        raise InputError(f"license inventory failed: {exc}") from exc
    if had_scanner_error and not inventory_report.get("components"):
        raise InputError("license inventory reported scanner errors and found no components")

    unsafe_findings: List[Dict[str, Any]] = []
    for finding in inventory_report.get("top_level_findings", []):
        if finding.get("code") in UNSAFE_FINDING_CODES:
            unsafe_findings.append(finding)
    for comp in inventory_report.get("components", []):
        for finding in comp.get("findings", []):
            if finding.get("code") in UNSAFE_FINDING_CODES:
                entry = dict(finding)
                entry["component"] = comp.get("path")
                unsafe_findings.append(entry)

    classifications = {
        c["component"]: c
        for c in product_evidence.get("component_classifications", [])
        if isinstance(c, dict) and isinstance(c.get("component"), str)
    }
    inventory_by_path: Dict[str, Dict[str, Any]] = {
        c["path"]: c for c in inventory_report.get("components", []) if isinstance(c.get("path"), str)
    }
    all_component_paths = sorted(set(classifications) | set(inventory_by_path))

    license_files_by_sha: Dict[str, Dict[str, Any]] = {}
    component_records: List[Dict[str, Any]] = []
    unresolved_obligations: List[Dict[str, Any]] = []
    license_conflicts: List[Dict[str, Any]] = []

    for comp_path in all_component_paths:
        inv = inventory_by_path.get(comp_path)
        cls = classifications.get(comp_path)
        if cls is not None:
            classification = str(cls.get("classification") or gps.UNKNOWN_STATUS)
            classification_reason = cls.get("classification_reason")
            name = cls.get("name")
            version = cls.get("version")
            repository_url = cls.get("repository_url")
            revision = cls.get("revision")
            linked_artifacts = list(cls.get("linked_artifacts", []))
            packaged_artifacts = list(cls.get("packaged_artifacts", []))
            compiled_artifacts = list(cls.get("compiled_artifacts", []))
        else:
            classification = gps.UNKNOWN_STATUS
            classification_reason = (
                "component exists in the license inventory but has no product-specific inclusion classification"
            )
            name = None
            version = None
            repository_url = None
            revision = None
            linked_artifacts = []
            packaged_artifacts = []
            compiled_artifacts = []

        resolved = (inv or {}).get("resolved", {}) if isinstance(inv, dict) else {}
        if not name:
            name = (resolved.get("name") or {}).get("value")
        if not version:
            version = (resolved.get("version") or {}).get("value")
        if not repository_url:
            repository_url = (resolved.get("repository_url") or {}).get("value")
        if not revision:
            revision = (resolved.get("revision") or {}).get("value")
        license_expression = (resolved.get("license_expression") or {}).get("value") or UNKNOWN

        component_license_refs: List[Dict[str, Any]] = []
        component_copyrights: List[str] = []
        source_license_paths: List[str] = []
        component_obligations: List[Dict[str, str]] = []

        for lf in (inv or {}).get("license_files", []) if isinstance(inv, dict) else []:
            raw_path = lf.get("path")
            try:
                resolved_license_path, rel_license_path = resolve_safe_repo_path(
                    raw_path, repo_root, f"license file for {comp_path}"
                )
            except InputError as exc:
                _append_finding(
                    license_conflicts,
                    "UNSAFE_LICENSE_PATH",
                    str(exc),
                    scope=f"component:{comp_path}",
                )
                continue
            if not resolved_license_path.is_file():
                _append_finding(
                    license_conflicts,
                    "LICENSE_FILE_MISSING",
                    f"license file recorded by inventory is missing: '{rel_license_path}'",
                    scope=f"component:{comp_path}",
                )
                continue
            try:
                if resolved_license_path.stat().st_size > MAX_LICENSE_FILE_BYTES:
                    raise InputError(
                        f"license file exceeds {MAX_LICENSE_FILE_BYTES} byte limit: '{rel_license_path}'"
                    )
                data = resolved_license_path.read_bytes()
            except (OSError, InputError) as exc:
                _append_finding(
                    license_conflicts,
                    "LICENSE_FILE_UNREADABLE",
                    str(exc),
                    scope=f"component:{comp_path}",
                )
                continue
            digest = sha256_bytes(data)
            recorded = str(lf.get("sha256") or "").lower()
            if recorded and recorded != digest:
                _append_finding(
                    license_conflicts,
                    "LICENSE_FILE_HASH_MISMATCH",
                    f"license file '{rel_license_path}' SHA-256 {digest} does not match inventory digest {recorded}",
                    scope=f"component:{comp_path}",
                )
                continue
            entry = license_files_by_sha.get(digest)
            if entry is None:
                bundle_path = f"LICENSES/{digest[:16]}.txt"
                entry = {
                    "bundle_path": bundle_path,
                    "sha256": digest,
                    "size_bytes": len(data),
                    "data": data,
                    "original_filenames": set(),
                    "spdx_identifiers": set(),
                    "heuristic_matches": [],
                    "component_attributions": [],
                }
                license_files_by_sha[digest] = entry
            filename = lf.get("filename") or Path(rel_license_path).name
            entry["original_filenames"].add(str(filename))
            entry["spdx_identifiers"].update(str(x) for x in lf.get("spdx_identifiers", []))
            for hm in lf.get("heuristic_matches", []):
                if isinstance(hm, dict):
                    key = (hm.get("candidate_id"), hm.get("confidence"))
                    if not any(
                        (x.get("candidate_id"), x.get("confidence")) == key
                        for x in entry["heuristic_matches"]
                    ):
                        entry["heuristic_matches"].append(hm)
            attr = {
                "component": comp_path,
                "classification": classification,
                "source_path": rel_license_path,
                "filename": str(filename),
            }
            if attr not in entry["component_attributions"]:
                entry["component_attributions"].append(attr)
            component_copyrights.extend(
                _extract_copyright_lines(data.decode("utf-8", errors="replace"))
            )
            component_license_refs.append(
                {
                    "bundle_path": bundle_path,
                    "sha256": digest,
                    "size_bytes": len(data),
                    "source_path": rel_license_path,
                    "filename": str(filename),
                    "spdx_identifiers": sorted(str(x) for x in lf.get("spdx_identifiers", [])),
                    "heuristic_matches": lf.get("heuristic_matches", []),
                }
            )
            source_license_paths.append(rel_license_path)

        # Component-level review obligations from FB-007 statuses/findings.
        comp_statuses = list((inv or {}).get("statuses", [])) if isinstance(inv, dict) else []
        if not component_license_refs:
            code = "MISSING_LICENSE_EVIDENCE"
            message = f"{comp_path}: no local license or copyright file was discovered"
            if classification in (
                gps.LINKED,
                gps.PACKAGED,
                gps.COMPILED,
                gps.SELECTED_IN_PRODUCT_PLAN,
                gps.UNKNOWN_STATUS,
                gps.CONFLICTING_EVIDENCE,
            ):
                component_obligations.append({"code": code, "message": message})
        if li.STATUS_LICENSE_ID_UNKNOWN in comp_statuses and classification != gps.VERIFIED_EXCLUDED:
            component_obligations.append(
                {
                    "code": "LICENSE_ID_UNKNOWN",
                    "message": f"{comp_path}: no explicit SPDX license identifier or declared license expression",
                }
            )
        for finding in (inv or {}).get("findings", []) if isinstance(inv, dict) else []:
            code = str(finding.get("code") or "")
            if code in REVIEW_FINDING_CODES:
                message = str(finding.get("message") or "")
                item = {"code": code, "message": message}
                if item not in component_obligations:
                    component_obligations.append(item)

        for obligation in component_obligations:
            unresolved_obligations.append(
                {
                    "component": comp_path,
                    "classification": classification,
                    "code": obligation["code"],
                    "message": obligation["message"],
                }
            )

        component_license_refs.sort(key=lambda item: (item["bundle_path"], item["source_path"]))
        component_records.append(
            {
                "component": comp_path,
                "name": name,
                "version": version,
                "repository_url": repository_url,
                "revision": revision,
                "classification": classification,
                "classification_reason": classification_reason,
                "license_expression": license_expression,
                "license_bundle_files": sorted({item["bundle_path"] for item in component_license_refs}),
                "license_files": component_license_refs,
                "source_license_paths": sorted(set(source_license_paths)),
                "copyright_lines": sorted(set(component_copyrights)),
                "linked_artifacts": sorted(linked_artifacts),
                "packaged_artifacts": sorted(packaged_artifacts),
                "compiled_artifacts": sorted(compiled_artifacts),
                "unresolved_obligations": sorted(
                    {item["code"] for item in component_obligations}
                ),
            }
        )

    # Top-level unsafe findings become release conflicts and review obligations.
    for finding in unsafe_findings:
        code = str(finding.get("code") or "UNSAFE_SYMLINK")
        message = str(finding.get("message") or "")
        _append_finding(license_conflicts, code, message)
        unresolved_obligations.append(
            {
                "component": finding.get("component") or finding.get("source"),
                "classification": None,
                "code": code,
                "message": message,
            }
        )

    license_records: List[Dict[str, Any]] = []
    license_blobs: Dict[str, bytes] = {}
    for digest in sorted(license_files_by_sha):
        entry = license_files_by_sha[digest]
        bundle_path = entry["bundle_path"]
        license_blobs[bundle_path] = entry["data"]
        license_records.append(
            {
                "bundle_path": bundle_path,
                "sha256": digest,
                "size_bytes": entry["size_bytes"],
                "original_filenames": sorted(entry["original_filenames"]),
                "spdx_identifiers": sorted(entry["spdx_identifiers"]),
                "heuristic_matches": sorted(
                    entry["heuristic_matches"],
                    key=lambda item: (
                        str(item.get("candidate_id")),
                        str(item.get("confidence")),
                    ),
                ),
                "component_attributions": sorted(
                    entry["component_attributions"],
                    key=lambda item: (
                        item["component"],
                        item["source_path"],
                        item["filename"],
                    ),
                ),
            }
        )
    license_records.sort(key=lambda item: item["bundle_path"])

    unresolved_obligations.sort(
        key=lambda item: (
            str(item.get("component")),
            str(item.get("code")),
            str(item.get("message")),
        )
    )
    component_records.sort(key=lambda item: item["component"])
    license_conflicts.sort(key=lambda item: (item.get("code", ""), item.get("message", ""), item.get("scope", "")))

    info = {
        "inventory_report": inventory_report,
        "license_dir": license_dir_rel,
        "had_scanner_error": bool(had_scanner_error),
        "license_records": license_records,
        "components": component_records,
        "unresolved_obligations": unresolved_obligations,
        "conflicts": license_conflicts,
        "unsafe_findings": unsafe_findings,
    }
    return info, license_blobs, inventory_report


def _collect_provenance_evidence(
    repo_root: Path, provenance_dir_raw: str, archive_args: Sequence[str]
) -> Dict[str, Any]:
    prov_path, prov_rel = resolve_repo_input(
        provenance_dir_raw, repo_root, "--provenance-dir", must_exist=False
    )
    if not prov_path.exists() or not prov_path.is_dir():
        raise InputError(
            f"--provenance-dir does not exist or is not a directory: '{provenance_dir_raw}'"
        )
    mappings: List[Tuple[str, Path]] = []
    for raw in archive_args:
        if "=" not in raw:
            raise InputError(f"--source-archive must use COMPONENT=ARCHIVE_PATH: '{raw}'")
        comp_key, archive_raw = raw.split("=", 1)
        if not comp_key.strip():
            raise InputError(f"--source-archive component is empty: '{raw}'")
        archive_path, _rel = resolve_repo_input(archive_raw, repo_root, "--source-archive")
        if not archive_path.is_file():
            raise InputError(f"--source-archive file does not exist: '{archive_raw}'")
        mappings.append((comp_key.strip(), archive_path))
    try:
        report, had_execution_error, had_integrity_mismatch = sp.run_verification(
            repo_root, [prov_rel], mappings
        )
    except sp.ScannerError as exc:
        raise InputError(f"source provenance verification failed: {exc}") from exc
    return {
        "report": report,
        "had_execution_error": bool(had_execution_error),
        "had_integrity_mismatch": bool(had_integrity_mismatch),
        "directory": prov_rel,
    }


# ---------------------------------------------------------------------------
# Qualification evidence
# ---------------------------------------------------------------------------


def _normalize_qualification_input(
    repo_root: Path,
    raw_path: Optional[str],
    manifest: Dict[str, Any],
) -> Tuple[Dict[str, Any], Optional[Path], Optional[str]]:
    manifest_qual = manifest.get("qualification") if isinstance(manifest.get("qualification"), dict) else {}
    if raw_path is None:
        host_status, host_reason = NOT_RUN, "no host test evidence was supplied"
        qemu_mapped, qemu_reason = _map_manifest_qualification(manifest_qual.get("emulator"), "emulator")
        if qemu_mapped == PASS and manifest_qual.get("emulator") != "PASS":
            qemu_mapped = UNKNOWN
        hw_mapped, hw_reason = _map_manifest_qualification(manifest_qual.get("hardware"), "hardware")
        entries = {
            "host_testing": {"status": host_status, "reason": host_reason, "details": None},
            "qemu_testing": {"status": qemu_mapped, "reason": qemu_reason, "details": None},
            "real_hardware_testing": {"status": hw_mapped, "reason": hw_reason, "details": None},
        }
        normalized = {
            "schema_version": 1,
            "source": {"provided": False, "path": None, "sha256": None},
            "synthetic_fixture": bool(manifest.get("synthetic_fixture")),
            "entries": entries,
        }
        return normalized, None, None

    test_path, _rel = resolve_repo_input(raw_path, repo_root, "--test-results")
    if not test_path.is_file():
        raise InputError(f"--test-results is not a regular file: '{raw_path}'")
    raw_bytes = _read_bytes_bounded(test_path, "--test-results", MAX_JSON_BYTES)
    try:
        data = json.loads(raw_bytes.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise InputError(f"cannot parse --test-results '{raw_path}': {exc}") from exc
    if not isinstance(data, dict):
        raise InputError("--test-results JSON root must be an object")
    if "schema_version" in data and data.get("schema_version") not in (1, "1"):
        raise InputError(f"unsupported --test-results schema_version {data.get('schema_version')!r}")

    key_aliases = {
        "host_testing": ("host_testing", "host"),
        "qemu_testing": ("qemu_testing", "qemu", "emulator_testing"),
        "real_hardware_testing": ("real_hardware_testing", "hardware_testing", "hardware"),
    }
    entries: Dict[str, Any] = {}
    for canonical, aliases in key_aliases.items():
        present_key = next((key for key in aliases if key in data), None)
        if present_key is None:
            entries[canonical] = {
                "status": NOT_RUN,
                "reason": "not present in supplied test results evidence",
                "details": None,
            }
            continue
        raw_entry = data[present_key]
        status, reason = _normalize_test_status(raw_entry)
        details: Dict[str, Any] = {}
        if isinstance(raw_entry, dict):
            for key in ("command", "details", "timestamp", "notes", "evidence"):
                if key in raw_entry:
                    details[key] = raw_entry[key]
        elif isinstance(raw_entry, str):
            details["value"] = raw_entry
        entries[canonical] = {
            "status": status,
            "reason": reason or f"supplied test results report {status}",
            "details": details or None,
        }
    normalized = {
        "schema_version": 1,
        "source": {
            "provided": True,
            "path": _rel,
            "sha256": sha256_bytes(raw_bytes),
        },
        "synthetic_fixture": bool(data.get("synthetic_fixture")),
        "entries": entries,
    }
    return normalized, test_path, sha256_bytes(raw_bytes)


def _normalize_footprint_report(
    repo_root: Path, manifest: Dict[str, Any], product_evidence: Dict[str, Any]
) -> Dict[str, Any]:
    fp_input = product_evidence.get("inputs", {}).get("footprint_report") if isinstance(product_evidence.get("inputs"), dict) else None
    source_report: Any = None
    source_meta = {"provided": False, "path": None, "sha256": None}
    if isinstance(fp_input, dict) and fp_input.get("path"):
        path, rel = resolve_safe_repo_path(fp_input["path"], repo_root, "footprint report")
        if path.is_file():
            source_report = _load_json_file(path, "footprint report")
            source_meta = {
                "provided": True,
                "path": rel,
                "sha256": sha256_bytes(path.read_bytes()),
            }
    manifest_footprint = None
    if isinstance(manifest.get("resource_budgets"), dict):
        manifest_footprint = manifest["resource_budgets"]
    report_status = None
    report_problems: List[Any] = []
    if isinstance(source_report, dict):
        report_status = source_report.get("status")
        for key in ("problems", "errors"):
            value = source_report.get(key)
            if isinstance(value, list) and value:
                report_problems.extend(value)
    return {
        "schema_version": 1,
        "source": source_meta,
        "source_report_status": report_status,
        "source_report": source_report,
        "source_report_problems": report_problems,
        "manifest_resource_budgets": manifest_footprint,
        "manifest_qualification_footprint": (
            manifest.get("qualification", {}).get("footprint")
            if isinstance(manifest.get("qualification"), dict)
            else None
        ),
    }


def _build_vulnerability_evidence(
    repo_root: Path,
    repo_sbom_path: Path,
    advisories_arg: Optional[str],
    assessment_time: dt.datetime,
    max_age_days: int,
    product_evidence: Dict[str, Any],
) -> Tuple[Dict[str, Any], Optional[Dict[str, Any]]]:
    if advisories_arg is None:
        wrapper = {
            "schema_version": 1,
            "status": "NOT_RUN",
            "reason": "no local advisory input was supplied and no security/osv directory was found",
            "product_vulnerability_assessment": product_evidence.get("vulnerability_assessment"),
        }
        return wrapper, None
    try:
        report = vr.build_report(
            repo_root,
            str(repo_sbom_path),
            None,
            advisories_arg,
            assessment_time=assessment_time,
            max_age_days=max_age_days,
            strict=False,
        )
    except vr.InputError as exc:
        raise InputError(f"vulnerability assessment input error: {exc}") from exc
    return report, report


def _gate_vulnerability(
    product_evidence: Dict[str, Any], vr_report: Optional[Dict[str, Any]]
) -> Tuple[str, str, Dict[str, Any]]:
    assessment = product_evidence.get("vulnerability_assessment") or {}
    status = assessment.get("status")
    database = assessment.get("advisory_database") or {}
    db_status = database.get("status") if isinstance(database, dict) else None
    summary = assessment.get("summary") or {}
    counts = summary.get("potentially_affected_counts") or {}
    focused = assessment.get("focused_tf_psa_crypto_1_2_0") or {}
    evidence = {
        "assessment_status": status,
        "advisory_database_status": db_status,
        "potentially_affected_counts": counts,
        "tf_psa_crypto_1_2_0_assessed": summary.get("tf_psa_crypto_1_2_0_assessed"),
        "tf_psa_crypto_1_2_0_suppressed": summary.get("tf_psa_crypto_1_2_0_suppressed"),
        "product_suppression_applied": focused.get("product_suppression_applied"),
    }
    if status != "RUN":
        return NOT_RUN, str(assessment.get("not_run_reason") or "vulnerability assessment was not run"), evidence
    if db_status != vr.DATABASE_OK:
        return PARTIAL, f"local advisory database state is {db_status}; evidence is stale or incomplete", evidence
    confirmed_affected = int(counts.get("confirmed_present", 0))
    uncertain_affected = int(counts.get("uncertain_inclusion", 0))
    missing_affected = int(counts.get("missing_or_incomplete_evidence", 0))
    if confirmed_affected > 0:
        return FAIL, f"{confirmed_affected} confirmed-present component(s) are potentially affected by advisories", evidence
    if uncertain_affected > 0 or missing_affected > 0:
        return (
            PARTIAL,
            f"{uncertain_affected} uncertain-inclusion and {missing_affected} missing-evidence component(s) are potentially affected",
            evidence,
        )
    # Confirmed-present components with unknown/review-only comparison outcomes.
    confirmed_records = (assessment.get("buckets") or {}).get("confirmed_present", [])
    review_results = {
        "UNKNOWN_COMPONENT_IDENTITY",
        "UNKNOWN_VERSION",
        "UNSUPPORTED_VERSION_RANGE",
        "NEEDS_MANUAL_REVIEW",
    }
    review_count = sum(1 for r in confirmed_records if r.get("result") in review_results)
    if review_count > 0:
        return PARTIAL, f"{review_count} confirmed-present component(s) need manual advisory review", evidence
    return (
        PASS,
        "advisory database is fresh; no confirmed-present component is potentially affected; "
        "excluded or uncertain advisory records are retained and never suppressed",
        evidence,
    )


# ---------------------------------------------------------------------------
# Notices, release notes and readiness documents
# ---------------------------------------------------------------------------


CLASSIFICATION_HEADINGS = (
    (gps.LINKED, "LINKED - confirmed present in verified product artifacts"),
    (gps.PACKAGED, "PACKAGED - confirmed present as packaged component files"),
    (gps.COMPILED, "COMPILED - build evidence only; not proven linked or packaged"),
    (gps.SELECTED_IN_PRODUCT_PLAN, "SELECTED_IN_PRODUCT_PLAN - planned only; not present evidence"),
    (gps.VERIFIED_EXCLUDED, "VERIFIED_EXCLUDED - excluded by explicit or complete build evidence"),
    (gps.UNKNOWN_STATUS, "UNKNOWN - inclusion could not be determined"),
    (gps.CONFLICTING_EVIDENCE, "CONFLICTING_EVIDENCE - evidence conflicts exist"),
)


def _render_notices(
    *,
    timestamp: str,
    release: Dict[str, Any],
    synthetic_fixture: bool,
    component_records: List[Dict[str, Any]],
    license_records: List[Dict[str, Any]],
    unresolved_obligations: List[Dict[str, Any]],
) -> str:
    lines: List[str] = [
        "Bharat-OS Third-Party Notices and Attribution",
        "==============================================",
        f"Generated: {timestamp}",
        f"Product: {release['product'].get('name')} {release['product'].get('version')}",
        f"Product pack: {release['product'].get('pack')} | board: {release['product'].get('board')} | "
        f"architecture: {release['product'].get('architecture')} | memory model: {release['product'].get('memory_model')}",
        f"Source revision: {release.get('source_revision', {}).get('manifest_commit')} "
        f"(dirty tree: {str(release.get('source_revision', {}).get('dirty_tree')).lower()})",
        f"Synthetic fixture: {'yes' if synthetic_fixture else 'no'}",
        "",
        "DISCLAIMER: " + DISCLAIMER,
        "This file preserves factual attribution and license evidence. It does not determine",
        "license compatibility, legal obligations or compliance. Human review is required.",
        "",
    ]
    if synthetic_fixture:
        lines.extend(["SYNTHETIC EVIDENCE WARNING: " + SYNTHETIC_NOTE, ""])

    counts: Dict[str, int] = {}
    for comp in component_records:
        counts[comp["classification"]] = counts.get(comp["classification"], 0) + 1
    lines.append("Component classification summary:")
    for classification, _heading in CLASSIFICATION_HEADINGS:
        lines.append(f"  {classification}: {counts.get(classification, 0)}")
    lines.append(f"  Total components: {len(component_records)}")
    lines.append("")

    lines.append("UNRESOLVED LICENSING AND DISTRIBUTION OBLIGATIONS (human review required):")
    if unresolved_obligations:
        for item in unresolved_obligations:
            component = item.get("component") or "(repository)"
            lines.append(f"  - [{component}] {item.get('code')}: {item.get('message')}")
    else:
        lines.append("  None recorded by this tool. Human review of license texts is still required.")
    lines.append("")

    lines.append("COMPONENT ATTRIBUTION BY INCLUSION STATUS:")
    lines.append("")
    any_component = False
    for classification, heading in CLASSIFICATION_HEADINGS:
        group = [c for c in component_records if c["classification"] == classification]
        if not group:
            continue
        any_component = True
        lines.append(f"[{heading}]")
        for comp in group:
            lines.append(f"Component: {comp['component']}")
            lines.append(f"  Name: {comp.get('name') or UNKNOWN}")
            lines.append(f"  Version: {comp.get('version') or UNKNOWN}")
            lines.append(f"  Upstream repository: {comp.get('repository_url') or UNKNOWN}")
            lines.append(f"  Upstream revision: {comp.get('revision') or UNKNOWN}")
            lines.append(f"  Inventory license expression: {comp.get('license_expression') or UNKNOWN}")
            lines.append(f"  Inclusion evidence: {comp['classification']} - {comp.get('classification_reason') or ''}")
            if comp.get("license_files"):
                lines.append("  License files (original text preserved verbatim in the bundle):")
                for lf in comp["license_files"]:
                    lines.append(
                        f"    - {lf['bundle_path']} (source: {lf['source_path']}, "
                        f"sha256: {lf['sha256']}, bytes: {lf['size_bytes']})"
                    )
            else:
                lines.append("  License files: none discovered")
            if comp.get("copyright_lines"):
                lines.append("  Copyright statements (verbatim from license files):")
                for line in comp["copyright_lines"]:
                    lines.append(f"    - {line}")
            else:
                lines.append("  Copyright statements: none extracted from license files (not invented)")
            if comp.get("unresolved_obligations"):
                lines.append("  Review obligations: " + ", ".join(comp["unresolved_obligations"]))
            lines.append("")
        lines.append("")
    if not any_component:
        lines.extend(["  No components were known to the SBOM or license inventory.", ""])

    lines.append("DEDUPLICATED LICENSE TEXT INDEX:")
    if license_records:
        for record in license_records:
            components = ", ".join(
                f"{a['component']} ({a['classification']}; source {a['source_path']})"
                for a in record["component_attributions"]
            )
            lines.append(
                f"  - {record['bundle_path']} sha256={record['sha256']} bytes={record['size_bytes']} "
                f"original_names={', '.join(record['original_filenames'])} attributed_to=[{components}]"
            )
    else:
        lines.append("  No license files were collected.")
    lines.append("")
    lines.append(
        "Identical license file contents are stored once in LICENSES/ and attributed to every "
        "component that uses them. License texts are not altered."
    )
    return "\n".join(lines) + "\n"


def _render_release_notes(
    *,
    timestamp: str,
    release: Dict[str, Any],
    synthetic_fixture: bool,
    artifacts: List[Dict[str, Any]],
    distributed_artifacts: List[Dict[str, Any]],
    gates: List[Dict[str, Any]],
    overall_status: str,
    real_product_qualification: str,
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
    unresolved_obligations: List[Dict[str, Any]],
    bundle_relative_files: List[str],
) -> str:
    product = release["product"]
    lines: List[str] = [
        f"# Bharat-OS Release Notes - {product.get('name')} {product.get('version')}",
        "",
        f"Generated: {timestamp}",
        "",
    ]
    if synthetic_fixture:
        lines.extend([f"> **SYNTHETIC EVIDENCE WARNING:** {SYNTHETIC_NOTE}", ""])
    lines.extend(
        [
            "## Release identity",
            "",
            f"- Product name: {product.get('name')}",
            f"- Product version: {product.get('version')}",
            f"- Product pack: {product.get('pack')}",
            f"- Board: {product.get('board')}",
            f"- Architecture: {product.get('architecture')}",
            f"- Memory model: {product.get('memory_model')}",
            f"- Execution profile: {product.get('execution_profile')}",
            f"- Personality: {product.get('personality')}",
            f"- Runtime model: {product.get('runtime_model')}",
            f"- Target: {product.get('target_name')} ({product.get('target_yaml')})",
            f"- Release ID: {release.get('release_id')}",
            f"- Product identity SHA-256: {release.get('product_identity_sha256')}",
            f"- Configuration SHA-256: {release.get('configuration_sha256')}",
            f"- Source commit: {release.get('source_revision', {}).get('manifest_commit')}",
            f"- Dirty tree: {release.get('source_revision', {}).get('dirty_tree')}",
            "",
            "## Distributed artifacts",
            "",
        ]
    )
    if distributed_artifacts:
        for art in distributed_artifacts:
            lines.append(
                f"- `{art['path']}` (kind: {art.get('kind')}): {art.get('size_bytes')} bytes, "
                f"SHA-256 {art.get('sha256')}, verified: {str(bool(art.get('verified'))).lower()}"
            )
    else:
        lines.append("- No distributed artifacts are recorded in the product manifest.")
    lines.extend(["", "## Qualification summary", "", "| Gate | Status | Reason |", "|---|---|---|"])
    for gate in gates:
        reason = str(gate.get("reason") or "").replace("|", "\\|").replace("\n", " ")
        lines.append(f"| {gate['id']} | {gate['status']} | {reason} |")
    lines.extend(
        [
            "",
            f"- Overall qualification status: **{overall_status}**",
            f"- Real product qualification: **{real_product_qualification}**",
            "- Certification or commercial compliance conclusion: **none** (this tool does not certify)",
            "",
            "## Evidence bundle contents",
            "",
        ]
    )
    for rel_path in bundle_relative_files:
        lines.append(f"- `{rel_path}`")
    lines.extend(["", "## Conflicts, warnings and missing evidence", ""])
    lines.append(f"- Integrity conflicts: {len(conflicts)}")
    for item in conflicts:
        lines.append(f"  - {item.get('code')}: {item.get('message')}")
    lines.append(f"- Warnings: {len(warnings)}")
    for item in warnings:
        lines.append(f"  - {item.get('code')}: {item.get('message')}")
    lines.append(f"- Missing evidence: {len(missing_evidence)}")
    for item in missing_evidence:
        lines.append(f"  - {item.get('code')}: {item.get('message')}")
    lines.append(f"- Unresolved licensing/distribution obligations: {len(unresolved_obligations)}")
    for item in unresolved_obligations:
        lines.append(f"  - [{item.get('component')}] {item.get('code')}: {item.get('message')}")
    lines.extend(
        [
            "",
            "## Scope and limitations",
            "",
            f"- {DISCLAIMER}",
            "- The product SBOM lists only evidence-confirmed present components; full classifications, "
            "uncertainty, conflicts and licensing review items are preserved in the evidence files.",
            "- The TF-PSA-Crypto 1.2.0 advisory assessment is preserved from the existing offline matcher "
            "and is never suppressed by product name, profile, memory model or personality.",
            "- Release signing and private-key management are out of scope for this bundle.",
            "- Real product qualification is BLOCKED when genuine build outputs and hardware tests are unavailable.",
            "",
        ]
    )
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Main bundle generation
# ---------------------------------------------------------------------------


def generate_release_bundle(
    repo_root: Path,
    *,
    manifest_path: Path,
    repo_sbom_path: Path,
    output_dir: Path,
    release_version: Optional[str] = None,
    license_dir: str = DEFAULT_LICENSE_DIR,
    provenance_dir: Optional[str] = None,
    archive_args: Sequence[str] = (),
    evidence_file: Optional[Path] = None,
    test_results_path: Optional[Path] = None,
    advisories_arg: Optional[str] = None,
    max_age_days: int = vr.DEFAULT_MAX_ADVISORY_AGE_DAYS,
    assessment_time: dt.datetime,
    strict: bool = False,
    zip_output: Optional[Path] = None,
) -> Tuple[Dict[str, Any], List[str]]:
    repo_root = repo_root.resolve()
    manifest_rel = manifest_path.resolve().relative_to(repo_root).as_posix()
    sbom_rel = repo_sbom_path.resolve().relative_to(repo_root).as_posix()

    # Validate manifest presence and product identity before delegating.
    manifest_bytes = _read_bytes_bounded(manifest_path, "product manifest", MAX_JSON_BYTES)
    manifest_data = _load_json_file(manifest_path, "product manifest")
    if not isinstance(manifest_data, dict):
        raise InputError("product manifest root must be a JSON object")
    product_block = manifest_data.get("product")
    if not isinstance(product_block, dict) or not product_block:
        raise InputError("missing product identity: product manifest has no product object")
    for field_name in (
        "name",
        "pack",
        "board",
        "architecture",
        "memory_model",
        "execution_profile",
        "personality",
        "runtime_model",
        "target_yaml",
        "target_name",
    ):
        if not isinstance(product_block.get(field_name), str) or not product_block[field_name].strip():
            raise InputError(f"missing product identity field: product.{field_name}")
    if manifest_data.get("schema_version") != 1:
        raise InputError(
            f"unsupported product manifest schema_version {manifest_data.get('schema_version')!r}; expected 1"
        )

    # Reuse FB-007E for product SBOM and inclusion evidence.
    try:
        spdx_document, product_evidence, spdx_meta, product_exit_code = gps.assess_product(
            repo_root,
            manifest_path,
            repo_sbom_path,
            evidence_file=evidence_file,
            advisories_arg=advisories_arg,
            assessment_time=assessment_time,
            max_age_days=max_age_days,
            strict=False,
            spdx_output_display="sbom/product.spdx.json",
            evidence_output_display="sbom/product-evidence.json",
        )
    except gps.InputError as exc:
        raise InputError(f"product SBOM assessment failed: {exc}") from exc
    except vr.InputError as exc:
        raise InputError(f"vulnerability assessment failed: {exc}") from exc
    spdx_text = gs.serialize_sbom(spdx_document)

    # License inventory and attribution evidence.
    license_info, license_blobs, inventory_report = _collect_license_evidence(
        repo_root, license_dir, product_evidence, manifest_data
    )

    # Provenance evidence.
    provenance_info = _collect_provenance_evidence(
        repo_root, provenance_dir or license_dir, archive_args
    )

    # Vulnerability report from existing FB-007D matcher.
    vr_report, _ = _build_vulnerability_evidence(
        repo_root,
        repo_sbom_path,
        advisories_arg,
        assessment_time,
        max_age_days,
        product_evidence,
    )
    # Validate the TF-PSA advisory is never suppressed, even if inputs are modified.
    focused = (product_evidence.get("vulnerability_assessment") or {}).get("focused_tf_psa_crypto_1_2_0") or {}
    va_summary = (product_evidence.get("vulnerability_assessment") or {}).get("summary") or {}
    if focused.get("product_suppression_applied") is True or va_summary.get("tf_psa_crypto_1_2_0_suppressed") is True:
        raise InputError("TF-PSA-Crypto 1.2.0 advisory suppression was detected; refusing to package evidence")

    # Test results and qualification evidence.
    test_results_doc, _test_path, _test_sha = _normalize_qualification_input(
        repo_root, str(test_results_path) if test_results_path is not None else None, manifest_data
    )
    # resolve_repo_input needs raw path relative; test_results_path is already resolved absolute,
    # so handle it directly by re-deriving the relative path.
    if test_results_path is not None:
        rel_test = test_results_path.resolve().relative_to(repo_root).as_posix()
        test_results_doc, _tp, _ts = _normalize_qualification_input(repo_root, rel_test, manifest_data)

    footprint_doc = _normalize_footprint_report(repo_root, manifest_data, product_evidence)

    manifest_qual = manifest_data.get("qualification") if isinstance(manifest_data.get("qualification"), dict) else {}
    provenance_report = provenance_info["report"]
    provenance_statuses = sorted(
        {
            str(c.get("verification_status"))
            for c in provenance_report.get("components", [])
            if isinstance(c, dict)
        }
    )

    # Release conflicts combine FB-007E conflicts and release-specific safety conflicts.
    product_conflicts = list(product_evidence.get("verification", {}).get("conflicts", []))
    product_warnings = list(product_evidence.get("verification", {}).get("warnings", []))
    missing_evidence = list(product_evidence.get("verification", {}).get("missing_evidence", []))
    release_conflicts: List[Dict[str, Any]] = []
    for item in product_conflicts:
        release_conflicts.append({"code": item.get("code"), "message": item.get("message"), "scope": item.get("scope")})
    for item in license_info["conflicts"]:
        release_conflicts.append({"code": item.get("code"), "message": item.get("message"), "scope": item.get("scope")})
    for comp in provenance_report.get("components", []):
        for finding in comp.get("findings", []):
            if finding.get("code") in UNSAFE_FINDING_CODES:
                release_conflicts.append(
                    {
                        "code": finding.get("code"),
                        "message": finding.get("message"),
                        "scope": f"component:{comp.get('path')}",
                    }
                )
    # dedupe
    _seen_conflicts = set()
    deduped_conflicts: List[Dict[str, Any]] = []
    for item in release_conflicts:
        key = (item.get("code"), item.get("message"), item.get("scope"))
        if key not in _seen_conflicts:
            _seen_conflicts.add(key)
            deduped_conflicts.append(item)
    release_conflicts = sorted(
        deduped_conflicts,
        key=lambda x: (str(x.get("code")), str(x.get("message")), str(x.get("scope") or "")),
    )

    # Qualification gates.
    gates: List[Dict[str, Any]] = []
    product_summary = product_evidence.get("summary", {})
    verification = product_evidence.get("verification", {})

    # 1. Build gate.
    build_base, build_reason = _map_manifest_qualification(manifest_qual.get("build"), "build")
    if product_summary.get("conflicting") or verification.get("artifact_verification") != PASS:
        build_status, build_reason = FAIL, "product artifact or manifest verification failed; see product-evidence.json"
    elif verification.get("build_evidence_complete") is not True:
        build_status = FAIL if build_base == FAIL else PARTIAL
        build_reason = f"{build_reason}; product build evidence is incomplete (see product-evidence.json)"
    else:
        build_status = build_base
    gates.append(
        {
            "id": "build",
            "status": build_status,
            "reason": build_reason,
            "evidence": {
                "inventory_status": product_summary.get("inventory_status"),
                "artifact_verification": verification.get("artifact_verification"),
                "build_evidence_complete": verification.get("build_evidence_complete"),
            },
        }
    )

    # 2. Packaging gate.
    package_base, package_reason = _map_manifest_qualification(manifest_qual.get("package"), "package")
    pack_conflict = any(
        str(item.get("code", "")).startswith("PACK_") or item.get("code") in ("ARTIFACT_MISSING", "ARTIFACT_CHECKSUM_MISMATCH")
        for item in product_conflicts
    )
    if pack_conflict:
        package_status, package_reason = FAIL, "packaging or artifact evidence conflicts were detected"
    else:
        package_status = package_base
    gates.append(
        {
            "id": "packaging",
            "status": package_status,
            "reason": package_reason,
            "evidence": {"manifest_qualification": manifest_qual.get("package")},
        }
    )

    # 3. Product-specific SBOM completeness gate.
    inv_status = product_summary.get("inventory_status")
    if inv_status == gps.EXACT_VERIFIED:
        sbom_status = PASS
        sbom_reason = "product-specific SBOM evidence is EXACT_VERIFIED for the supplied artifacts"
    elif inv_status == gps.CONFLICTING_EVIDENCE:
        sbom_status = FAIL
        sbom_reason = "product-specific SBOM evidence has conflicts"
    elif inv_status == gps.PLANNED_ONLY:
        sbom_status = PARTIAL
        sbom_reason = "planned-only component catalogue; not an exact binary inventory"
    elif inv_status == gps.PARTIAL:
        sbom_status = PARTIAL
        sbom_reason = "product-specific SBOM evidence is partial, incomplete or uncertain"
    else:
        sbom_status = UNKNOWN
        sbom_reason = f"product inventory status is {inv_status or UNKNOWN}"
    gates.append(
        {
            "id": "product_sbom_completeness",
            "status": sbom_status,
            "reason": sbom_reason,
            "evidence": {
                "inventory_status": inv_status,
                "classification_counts": product_summary.get("classification_counts"),
            },
        }
    )

    # 4. Dependency provenance gate.
    prov_summary = provenance_report.get("summary", {})
    if provenance_info["had_execution_error"]:
        prov_status, prov_reason = BLOCKED, "source provenance verification reported execution errors"
    elif provenance_info["had_integrity_mismatch"]:
        prov_status, prov_reason = FAIL, "source provenance integrity mismatch was detected"
    elif any(item.get("code") in UNSAFE_FINDING_CODES for item in license_info["conflicts"]):
        prov_status, prov_reason = FAIL, "unsafe symlink or license path conflict was detected"
    elif int(prov_summary.get("component_count", 0)) == 0:
        prov_status, prov_reason = UNKNOWN, "no third-party component provenance metadata was discovered"
    elif all(
        status in (sp.VERIFICATION_TREE_CLEAN, sp.VERIFICATION_TREE_WITH_MODIFICATIONS)
        for status in provenance_statuses
    ):
        prov_status = PASS
        prov_reason = "all discovered components have verified local source tree provenance"
    elif any(
        status
        in (
            sp.VERIFICATION_ERROR,
            sp.VERIFICATION_PATCH_MISMATCH,
            sp.VERIFICATION_ARCHIVE_MISMATCH,
            sp.VERIFICATION_TREE_MISMATCH,
            sp.VERIFICATION_METADATA_INCOMPLETE,
            sp.VERIFICATION_PATCH_INCOMPLETE,
        )
        for status in provenance_statuses
    ):
        prov_status = FAIL
        prov_reason = "at least one component has failed or incomplete provenance verification"
    elif any(status == sp.VERIFICATION_UNVERIFIED for status in provenance_statuses) and all(
        status == sp.VERIFICATION_UNVERIFIED for status in provenance_statuses
    ):
        prov_status = PARTIAL
        prov_reason = "component provenance metadata exists but source verification was not performed"
    else:
        prov_status = PARTIAL
        prov_reason = (
            "component provenance verification is incomplete or archive-only "
            f"(statuses: {', '.join(provenance_statuses) or 'none'})"
        )
    gates.append(
        {
            "id": "dependency_provenance",
            "status": prov_status,
            "reason": prov_reason,
            "evidence": {
                "component_count": prov_summary.get("component_count"),
                "verification_statuses": provenance_statuses,
                "had_execution_error": provenance_info["had_execution_error"],
                "had_integrity_mismatch": provenance_info["had_integrity_mismatch"],
            },
        }
    )

    # 5. Vulnerability assessment gate.
    vuln_status, vuln_reason, vuln_evidence = _gate_vulnerability(product_evidence, vr_report)
    gates.append(
        {
            "id": "vulnerability_assessment",
            "status": vuln_status,
            "reason": vuln_reason,
            "evidence": vuln_evidence,
        }
    )

    # 6-8. Host, QEMU and real-hardware testing gates.
    test_entries = test_results_doc["entries"]
    for gate_id, entry_key in (
        ("host_testing", "host_testing"),
        ("qemu_testing", "qemu_testing"),
        ("real_hardware_testing", "real_hardware_testing"),
    ):
        entry = test_entries.get(entry_key) or {"status": UNKNOWN, "reason": "missing test entry"}
        gates.append(
            {
                "id": gate_id,
                "status": entry["status"],
                "reason": entry.get("reason") or f"status {entry['status']}",
                "evidence": {
                    "source": test_results_doc.get("source"),
                    "details": entry.get("details"),
                },
            }
        )

    # 9. Memory and resource budgets gate.
    footprint_base, footprint_reason = _map_manifest_qualification(
        manifest_qual.get("footprint"), "footprint"
    )
    if footprint_base == FAIL:
        memory_status, memory_reason = FAIL, footprint_reason
    elif footprint_doc.get("source_report_problems"):
        memory_status, memory_reason = FAIL, "footprint report contains problems or errors"
    elif footprint_base == PASS:
        report_status = footprint_doc.get("source_report_status")
        if not footprint_doc.get("source", {}).get("provided"):
            memory_status, memory_reason = PARTIAL, "manifest reports footprint PASS but no footprint report was supplied"
        elif report_status in (PASS, "VERIFIED", "PASSED"):
            memory_status, memory_reason = PASS, "footprint report and manifest resource budgets are verified"
        else:
            memory_status, memory_reason = (
                PARTIAL,
                f"footprint report status is {report_status!r}; manifest claims {footprint_base}",
            )
    else:
        memory_status = footprint_base
        memory_reason = footprint_reason
        if footprint_doc.get("source_report_status") not in (None, PASS, "VERIFIED", "PASSED"):
            memory_status, memory_reason = (
                PARTIAL,
                f"{footprint_reason}; footprint report status is {footprint_doc.get('source_report_status')!r}",
            )
    gates.append(
        {
            "id": "memory_and_resource_budgets",
            "status": memory_status,
            "reason": memory_reason,
            "evidence": {
                "manifest_qualification_footprint": manifest_qual.get("footprint"),
                "footprint_report_status": footprint_doc.get("source_report_status"),
                "source_provided": footprint_doc.get("source", {}).get("provided"),
            },
        }
    )

    # 10. Licensing review gate.
    unresolved_obligations = license_info["unresolved_obligations"]
    if release_conflicts and any(
        item.get("code") in UNSAFE_FINDING_CODES or str(item.get("code", "")).startswith("LICENSE_FILE")
        for item in release_conflicts
    ):
        license_status = FAIL
        license_reason = "unsafe symlink, unsafe license path or license file integrity conflict was detected"
    elif license_info["had_scanner_error"]:
        license_status = BLOCKED
        license_reason = "license inventory reported scanner errors"
    elif not license_info["components"]:
        license_status = UNKNOWN
        license_reason = "no third-party components were discovered for licensing review"
    elif unresolved_obligations:
        license_status = PARTIAL
        license_reason = (
            f"{len(unresolved_obligations)} licensing or attribution review obligation(s) remain; "
            "human review is required"
        )
    else:
        license_status = PASS
        license_reason = (
            "license evidence is collected for all discovered components; factual evidence only, "
            "human legal review is still required"
        )
    gates.append(
        {
            "id": "licensing_review",
            "status": license_status,
            "reason": license_reason,
            "evidence": {
                "component_count": len(license_info["components"]),
                "license_file_count": len(license_info["license_records"]),
                "unresolved_obligation_count": len(unresolved_obligations),
            },
        }
    )

    gates.sort(key=lambda item: GATE_IDS.index(item["id"]))

    # Synthetic status sources.
    synthetic_sources: List[str] = []
    if manifest_data.get("synthetic_fixture") is True:
        synthetic_sources.append("product_manifest")
    if product_evidence.get("synthetic_fixture") is True:
        synthetic_sources.append("product_evidence")
    if test_results_doc.get("synthetic_fixture") is True:
        synthetic_sources.append("test_results")
    synthetic_fixture = bool(synthetic_sources)

    if any(gate["status"] == FAIL for gate in gates) or release_conflicts:
        overall_status = FAIL
    elif synthetic_fixture:
        overall_status = BLOCKED
    elif any(gate["status"] == BLOCKED for gate in gates):
        overall_status = BLOCKED
    elif any(gate["status"] != PASS for gate in gates):
        overall_status = PARTIAL
    else:
        overall_status = PASS

    real_product_qualification = BLOCKED if synthetic_fixture else overall_status
    release_ready = overall_status == PASS and not synthetic_fixture and not release_conflicts

    # Release version: explicit CLI, manifest product.version, or UNKNOWN.
    version_candidates = [release_version, product_block.get("version")]
    chosen_version = next(
        (str(c).strip() for c in version_candidates if isinstance(c, str) and c.strip()),
        UNKNOWN,
    )

    # Unsupported/excluded features are recorded, not treated as conflicts.
    excluded_components = manifest_data.get("excluded_components", [])
    unsupported_or_excluded: List[Dict[str, Any]] = []
    for comp in product_evidence.get("component_classifications", []):
        if comp.get("classification") == gps.VERIFIED_EXCLUDED:
            unsupported_or_excluded.append(
                {
                    "component": comp.get("component"),
                    "classification": gps.VERIFIED_EXCLUDED,
                    "classification_reason": comp.get("classification_reason"),
                    "confidence": comp.get("confidence"),
                    "manual_excluded_component_entries": sorted(
                        str(x) for x in excluded_components if isinstance(x, str)
                    )
                    if comp.get("component") in excluded_components
                    else [],
                }
            )
    unsupported_or_excluded.sort(key=lambda item: str(item.get("component")))

    timestamp = vr.format_timestamp(assessment_time)
    product_identity = product_evidence.get("product", {}).get("product_identity_sha256")
    configuration_sha = manifest_data.get("provenance", {}).get("configuration_sha256")
    source_revision = product_evidence.get("product", {}).get("source_revision", {})
    source_revision_manifest = {
        "manifest_commit": manifest_data.get("provenance", {}).get("commit"),
        "revision_state": source_revision.get("revision_state"),
        "current_repository_head": source_revision.get("current_repository_head"),
        "dirty_tree": manifest_data.get("provenance", {}).get("dirty_tree"),
        "dirty_tree_state": source_revision.get("dirty_tree_state"),
        "current_worktree_dirty": source_revision.get("current_worktree_dirty"),
    }

    artifacts: List[Dict[str, Any]] = []
    for art in verification.get("artifacts", []):
        if not isinstance(art, dict):
            continue
        artifacts.append(
            {
                "path": art.get("path"),
                "kind": art.get("kind"),
                "sha256": art.get("actual_sha256"),
                "expected_sha256": art.get("expected_sha256"),
                "size_bytes": art.get("actual_size_bytes"),
                "expected_size_bytes": art.get("size_bytes"),
                "verified": bool(art.get("verified")),
                "status": art.get("status"),
            }
        )
    artifacts.sort(key=lambda item: (str(item.get("path")), str(item.get("kind"))))

    distributed_artifacts = [
        art
        for art in artifacts
        if str(art.get("kind") or "") not in NON_DISTRIBUTED_ARTIFACT_KINDS
        and "map" not in str(art.get("kind") or "").lower()
    ]

    # Strict violations list.
    strict_violations: List[str] = []
    if synthetic_fixture:
        strict_violations.append("SYNTHETIC_EVIDENCE: " + SYNTHETIC_NOTE)
    if chosen_version == UNKNOWN:
        strict_violations.append("RELEASE_VERSION_UNKNOWN: product version is not supplied or declared")
    for gate in gates:
        if gate["status"] != PASS:
            strict_violations.append(f"GATE [{gate['id']}]: status {gate['status']} - {gate['reason']}")
    for item in release_conflicts:
        strict_violations.append(f"CONFLICT [{item.get('code')}]: {item.get('message')}")
    for item in product_warnings:
        strict_violations.append(f"WARNING [{item.get('code')}]: {item.get('message')}")
    for item in missing_evidence:
        strict_violations.append(f"MISSING_EVIDENCE [{item.get('code')}]: {item.get('message')}")
    for item in unresolved_obligations:
        strict_violations.append(
            f"LICENSING_REVIEW [{item.get('component')}]: {item.get('code')} - {item.get('message')}"
        )
    # preserve order, remove duplicates
    seen_viol = set()
    strict_violations = [
        v for v in strict_violations if not (v in seen_viol or seen_viol.add(v))
    ]

    if release_conflicts:
        exit_code = 1
    elif strict and strict_violations:
        exit_code = 1
    else:
        exit_code = 0

    # Release identity and ID.
    release_product = {
        "name": product_block.get("name"),
        "version": chosen_version,
        "pack": product_block.get("pack"),
        "board": product_block.get("board"),
        "architecture": product_block.get("architecture"),
        "memory_model": product_block.get("memory_model"),
        "execution_profile": product_block.get("execution_profile"),
        "personality": product_block.get("personality"),
        "runtime_model": product_block.get("runtime_model"),
        "target_yaml": product_block.get("target_yaml"),
        "target_name": product_block.get("target_name"),
        "build_mode": product_block.get("build_mode"),
    }
    release_identity_payload = {
        "product": release_product,
        "product_identity_sha256": product_identity,
        "configuration_sha256": configuration_sha,
        "source_revision": source_revision_manifest,
        "artifacts": [
            {"path": a.get("path"), "kind": a.get("kind"), "sha256": a.get("sha256"), "size_bytes": a.get("size_bytes")}
            for a in artifacts
        ],
        "synthetic_fixture": synthetic_fixture,
    }
    release_id = sha256_bytes(canonical_json(release_identity_payload).encode("utf-8"))[:32]
    release = {
        "release_id": release_id,
        "product": release_product,
        "product_identity_sha256": product_identity,
        "configuration_sha256": configuration_sha,
        "source_revision": source_revision_manifest,
        "target_sha256": manifest_data.get("provenance", {}).get("target_sha256"),
        "pack_sha256": manifest_data.get("provenance", {}).get("pack_sha256"),
        "plan_sha256": manifest_data.get("provenance", {}).get("plan_sha256"),
        "pack_result_sha256": manifest_data.get("provenance", {}).get("pack_result_sha256"),
        "timestamp": timestamp,
        "timestamp_unix": int(assessment_time.timestamp()),
    }

    # Readiness document.
    readiness: Dict[str, Any] = {
        "schema_version": 1,
        "report_schema": READINESS_SCHEMA,
        "tool": {"name": TOOL_NAME, "version": TOOL_VERSION},
        "generated_at": timestamp,
        "synthetic_fixture": synthetic_fixture,
        "synthetic_fixture_sources": sorted(synthetic_sources),
        "synthetic_fixture_note": SYNTHETIC_NOTE if synthetic_fixture else None,
        "disclaimer": DISCLAIMER,
        "certification": False,
        "commercial_compliance_conclusion": False,
        "release_id": release_id,
        "product": release_product,
        "product_identity_sha256": product_identity,
        "configuration_sha256": configuration_sha,
        "source_revision": source_revision_manifest,
        "overall_status": overall_status,
        "real_product_qualification": real_product_qualification,
        "real_product_qualification_reason": (
            SYNTHETIC_NOTE
            if synthetic_fixture
            else (
                "all qualification gates must be PASS with no conflicts or warnings"
                if overall_status != PASS
                else "all qualification gates are PASS for the supplied genuine evidence"
            )
        ),
        "release_ready": release_ready,
        "gates": gates,
        "required_gates_for_strict_mode": list(GATE_IDS),
        "blocking_reasons": [
            f"{gate['id']}: {gate['status']} - {gate['reason']}"
            for gate in gates
            if gate["status"] != PASS
        ],
        "conflicts": release_conflicts,
        "warnings": sorted(product_warnings, key=lambda x: (str(x.get("code")), str(x.get("message")))),
        "missing_evidence": sorted(
            missing_evidence, key=lambda x: (str(x.get("code")), str(x.get("message")))
        ),
        "unsupported_or_excluded_features": unsupported_or_excluded,
        "licensing_review": {
            "status": license_status,
            "reason": license_reason,
            "disclaimer": (
                "Licensing review is factual evidence collection only and is not a legal compliance "
                "conclusion. Human review is required."
            ),
            "license_directory": license_info["license_dir"],
            "component_count": len(license_info["components"]),
            "license_file_count": len(license_info["license_records"]),
            "unresolved_obligations": unresolved_obligations,
        },
        "advisory_preservation": {
            "tf_psa_crypto_1_2_0_assessed": va_summary.get("tf_psa_crypto_1_2_0_assessed"),
            "tf_psa_crypto_1_2_0_suppressed": va_summary.get("tf_psa_crypto_1_2_0_suppressed"),
            "product_suppression_applied": focused.get("product_suppression_applied"),
            "focused_report": focused,
            "note": (
                "TF-PSA-Crypto 1.2.0 advisory assessment is preserved from FB-007D and never "
                "suppressed because of product name, memory model, execution profile or personality."
            ),
        },
        "strict_mode": strict,
        "strict_violations": strict_violations,
        "exit_code": exit_code,
        "exit_code_policy": (
            "0: no integrity conflict and (non-strict or fully passing strict evidence); "
            "1: integrity conflict or strict-mode violation; 2: fatal input/schema/path error."
        ),
    }

    # Assemble bundle files (deterministic order and bytes).
    files: Dict[str, bytes] = {}
    files["sbom/product.spdx.json"] = spdx_text.encode("utf-8")
    files["sbom/product-evidence.json"] = json_text(product_evidence).encode("utf-8")
    files["provenance/source-provenance.json"] = sp.format_json(provenance_report).encode("utf-8")
    files["provenance/license-inventory.json"] = li.format_json(inventory_report).encode("utf-8")
    files["provenance/product-manifest.json"] = manifest_bytes
    files["security/vulnerability-report.json"] = json_text(vr_report).encode("utf-8")
    files["qualification/test-results.json"] = json_text(test_results_doc).encode("utf-8")
    files["qualification/footprint-report.json"] = json_text(footprint_doc).encode("utf-8")
    files["qualification/release-readiness.json"] = json_text(readiness).encode("utf-8")
    for rel_path, blob in license_blobs.items():
        files[rel_path] = blob

    # Fixed bundle file list for release notes and manifest (exclude self/SHA256SUMS).
    content_paths = sorted(files) + ["THIRD-PARTY-NOTICES.txt", "RELEASE-NOTES.md"]
    content_paths = sorted(set(content_paths))
    files["THIRD-PARTY-NOTICES.txt"] = _render_notices(
        timestamp=timestamp,
        release=release,
        synthetic_fixture=synthetic_fixture,
        component_records=license_info["components"],
        license_records=license_info["license_records"],
        unresolved_obligations=unresolved_obligations,
    ).encode("utf-8")
    files["RELEASE-NOTES.md"] = _render_release_notes(
        timestamp=timestamp,
        release=release,
        synthetic_fixture=synthetic_fixture,
        artifacts=artifacts,
        distributed_artifacts=distributed_artifacts,
        gates=gates,
        overall_status=overall_status,
        real_product_qualification=real_product_qualification,
        conflicts=release_conflicts,
        warnings=product_warnings,
        missing_evidence=missing_evidence,
        unresolved_obligations=unresolved_obligations,
        bundle_relative_files=content_paths,
    ).encode("utf-8")

    evidence_files = [
        {
            "path": rel_path,
            "sha256": sha256_bytes(files[rel_path]),
            "size_bytes": len(files[rel_path]),
        }
        for rel_path in sorted(files)
        if rel_path not in ("RELEASE-MANIFEST.json", "SHA256SUMS")
    ]

    release_manifest: Dict[str, Any] = {
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "report_schema": REPORT_SCHEMA,
        "tool": {"name": TOOL_NAME, "version": TOOL_VERSION},
        "generated_at": timestamp,
        "disclaimer": DISCLAIMER,
        "synthetic_fixture": synthetic_fixture,
        "synthetic_fixture_sources": sorted(synthetic_sources),
        "synthetic_fixture_note": SYNTHETIC_NOTE if synthetic_fixture else None,
        "release": release,
        "artifacts": artifacts,
        "distributed_artifacts": distributed_artifacts,
        "components": license_info["components"],
        "licenses": license_info["license_records"],
        "evidence_files": evidence_files,
        "qualification": {
            "overall_status": overall_status,
            "real_product_qualification": real_product_qualification,
            "release_ready": release_ready,
            "certification": False,
            "commercial_compliance_conclusion": False,
            "gates": gates,
            "strict_mode": strict,
            "strict_violations": strict_violations,
            "exit_code": exit_code,
        },
        "conflicts": release_conflicts,
        "unresolved_licensing_obligations": unresolved_obligations,
    }
    files["RELEASE-MANIFEST.json"] = json_text(release_manifest).encode("utf-8")

    # SHA256SUMS covers every bundle file except SHA256SUMS itself.
    sha_lines = []
    for rel_path in sorted(files):
        sha_lines.append(f"{sha256_bytes(files[rel_path])}  {rel_path}")
    files["SHA256SUMS"] = ("\n".join(sha_lines) + "\n").encode("utf-8")

    # Write bundle: output dir is fresh/empty and inside repo root.
    try:
        output_dir.mkdir(parents=True, exist_ok=True)
        for rel_path in sorted(files):
            normalized = normalize_relative_path(rel_path, "bundle file")
            target = output_dir / PurePosixPath(*normalized.split("/"))
            if not _is_within(target, output_dir):
                raise InputError(f"bundle file path escapes output directory: '{rel_path}'")
            if target.exists():
                raise InputError(f"refusing to overwrite existing bundle file: '{rel_path}'")
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(files[rel_path])
        licenses_dir = output_dir / "LICENSES"
        licenses_dir.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise InputError(f"cannot write release evidence bundle: {exc}") from exc

    # Optional deterministic ZIP.
    if zip_output is not None:
        if zip_output.exists():
            raise InputError(f"refusing to overwrite existing archive: '{zip_output}'")
        try:
            _write_deterministic_zip(zip_output, files, assessment_time)
        except OSError as exc:
            raise InputError(f"cannot write deterministic ZIP archive: {exc}") from exc

    return release_manifest, sorted(files)


def _zip_date_time(assessment_time: dt.datetime) -> Tuple[int, int, int, int, int, int]:
    value = assessment_time.astimezone(dt.timezone.utc)
    year = max(1980, value.year)
    return (year, value.month, value.day, value.hour, value.minute, value.second)


def _write_deterministic_zip(
    zip_path: Path, files: Dict[str, bytes], assessment_time: dt.datetime
) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    date_time = _zip_date_time(assessment_time)
    with zipfile.ZipFile(
        zip_path,
        mode="w",
        compression=zipfile.ZIP_DEFLATED,
        compresslevel=9,
    ) as zf:
        for rel_path in sorted(files):
            normalized = normalize_relative_path(rel_path, "archive entry")
            info = zipfile.ZipInfo(f"{ZIP_TOP_LEVEL}/{normalized}", date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3  # Unix
            info.external_attr = (stat.S_IFREG | 0o644) << 16
            info.extra = b""
            zf.writestr(info, files[rel_path], compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)


# ---------------------------------------------------------------------------
# Human summary and CLI
# ---------------------------------------------------------------------------


def format_summary(report: Dict[str, Any], output_dir_display: str, zip_display: Optional[str], zip_sha: Optional[str]) -> str:
    release = report.get("release", {})
    product = release.get("product", {})
    qual = report.get("qualification", {})
    lines = [
        "Bharat-OS Release Evidence and Attribution Bundle",
        "=================================================",
        f"Product: {product.get('name')} {product.get('version')} (pack: {product.get('pack')}, board: {product.get('board')})",
        f"Architecture / memory model: {product.get('architecture')} / {product.get('memory_model')}",
        f"Execution profile / personality / runtime: {product.get('execution_profile')} / {product.get('personality')} / {product.get('runtime_model')}",
        f"Release ID: {release.get('release_id')}",
        f"Source commit: {release.get('source_revision', {}).get('manifest_commit')} "
        f"(state: {release.get('source_revision', {}).get('revision_state')}, dirty: {release.get('source_revision', {}).get('dirty_tree')})",
        f"Configuration SHA-256: {release.get('configuration_sha256')}",
        f"Synthetic fixture: {'yes' if report.get('synthetic_fixture') else 'no'}",
        "",
        f"Overall qualification status: {qual.get('overall_status')}",
        f"Real product qualification: {qual.get('real_product_qualification')}",
        "",
        "Qualification gates:",
    ]
    for gate in qual.get("gates", []):
        lines.append(f"  {gate['id']}: {gate['status']}")
    lines.extend(
        [
            "",
            f"Artifacts verified: {sum(1 for a in report.get('artifacts', []) if a.get('verified'))}/{len(report.get('artifacts', []))}",
            f"Distributed artifacts: {len(report.get('distributed_artifacts', []))}",
            f"Components: {len(report.get('components', []))} | License files (deduplicated): {len(report.get('licenses', []))}",
            f"Unresolved licensing obligations: {len(report.get('unresolved_licensing_obligations', []))}",
            f"Integrity conflicts: {len(report.get('conflicts', []))}",
            f"Strict mode: {qual.get('strict_mode')} | Strict violations: {len(qual.get('strict_violations', []))}",
            f"Exit code: {qual.get('exit_code')}",
            "",
            f"Bundle directory: {output_dir_display}",
        ]
    )
    if zip_display:
        lines.append(f"ZIP archive: {zip_display} (SHA-256 {zip_sha})")
    lines.append("Scope note: " + DISCLAIMER)
    return "\n".join(lines) + "\n"


def build_argument_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Generate a deterministic offline release evidence and attribution bundle for a "
            "Bharat-OS product. Reuses existing SBOM, license, provenance and vulnerability tooling. "
            "No network access is performed."
        )
    )
    parser.add_argument(
        "--repo-root",
        default=str(Path(__file__).resolve().parents[2]),
        help="Repository root override (default: inferred from this script).",
    )
    parser.add_argument("--manifest", required=True, help="Product manifest JSON inside the repository root.")
    parser.add_argument(
        "--repository-sbom",
        required=True,
        help="Repository-level SPDX 2.3 SBOM JSON inside the repository root.",
    )
    parser.add_argument(
        "--output-dir",
        default=DEFAULT_OUTPUT_DIR,
        help=f"Release evidence output directory inside the repository root (default: {DEFAULT_OUTPUT_DIR}). "
        "It must not exist or must be empty.",
    )
    parser.add_argument(
        "--release-version",
        help="Release version override. Defaults to product.version in the manifest, otherwise UNKNOWN.",
    )
    parser.add_argument(
        "--license-dir",
        default=DEFAULT_LICENSE_DIR,
        help="Repository-relative directory scanned by the existing license inventory (default: third_party).",
    )
    parser.add_argument(
        "--provenance-dir",
        help="Repository-relative directory scanned by the existing provenance verifier (default: --license-dir).",
    )
    parser.add_argument(
        "--source-archive",
        action="append",
        default=[],
        help="Optional COMPONENT=ARCHIVE_PATH mapping passed to the existing provenance verifier. May repeat.",
    )
    parser.add_argument("--evidence-file", help="Optional supplemental evidence JSON for FB-007E.")
    parser.add_argument(
        "--test-results",
        help="Optional test results JSON with host_testing, qemu_testing and real_hardware_testing evidence.",
    )
    parser.add_argument(
        "--advisories",
        help="Optional local OSV advisory file or directory inside the repository root. Defaults to security/osv when present.",
    )
    parser.add_argument(
        "--max-advisory-age-days",
        type=int,
        default=vr.DEFAULT_MAX_ADVISORY_AGE_DAYS,
        help="Advisory database freshness limit in days (existing FB-007D policy).",
    )
    parser.add_argument(
        "--now",
        help="Deterministic timestamp in RFC3339 format. SOURCE_DATE_EPOCH is honored when --now is omitted.",
    )
    parser.add_argument(
        "--zip",
        action="store_true",
        help="Also write a deterministic ZIP archive of the bundle.",
    )
    parser.add_argument(
        "--zip-output",
        help="ZIP archive output path inside the repository root (implies --zip). Default: beside the output directory.",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit 1 on any non-PASS gate, synthetic evidence, warning, missing evidence, unresolved obligation or conflict.",
    )
    parser.add_argument("--quiet", action="store_true", help="Do not print the human-readable summary to stderr.")
    return parser


def _write_json_output(path_str: str, text: str, repo_root: Path) -> Path:
    path = Path(path_str)
    if not path.is_absolute():
        path = repo_root / path
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
    except OSError as exc:
        raise InputError(f"cannot write output '{path_str}': {exc}") from exc
    return path


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_argument_parser()
    args = parser.parse_args(argv)
    try:
        repo_arg = Path(args.repo_root)
        if not repo_arg.exists() or not repo_arg.is_dir():
            raise InputError(f"repository root does not exist or is not a directory: '{args.repo_root}'")
        repo_root = repo_arg.resolve()
        assessment_time = vr.resolve_assessment_time(args.now)
        if args.max_advisory_age_days < 0:
            raise InputError("--max-advisory-age-days must be zero or greater")

        manifest_path, _ = resolve_repo_input(args.manifest, repo_root, "--manifest")
        repo_sbom_path, _ = resolve_repo_input(args.repository_sbom, repo_root, "--repository-sbom")
        evidence_file = (
            resolve_repo_input(args.evidence_file, repo_root, "--evidence-file")[0]
            if args.evidence_file
            else None
        )
        test_results_path = (
            resolve_repo_input(args.test_results, repo_root, "--test-results")[0]
            if args.test_results
            else None
        )
        output_dir = _resolve_output_dir(args.output_dir, repo_root)
        output_dir_display = output_dir.relative_to(repo_root).as_posix()

        zip_requested = bool(args.zip or args.zip_output)
        zip_path: Optional[Path] = None
        if zip_requested:
            if args.zip_output:
                zip_path, _ = resolve_repo_input(args.zip_output, repo_root, "--zip-output", must_exist=False)
            else:
                zip_path = output_dir.parent / (output_dir.name + ".zip")
                if not _is_within(zip_path, repo_root):
                    raise InputError("default ZIP output path escapes repository root")
                zip_path = zip_path.resolve(strict=False)
            if zip_path.exists():
                raise InputError(f"refusing to overwrite existing archive: '{args.zip_output or zip_path}'")
            if _is_within(zip_path, output_dir):
                raise InputError("--zip-output must not be inside --output-dir")

        advisories_arg: Optional[str] = None
        if args.advisories is not None:
            advisories_arg = args.advisories
        elif (repo_root / "security" / "osv").exists():
            advisories_arg = "security/osv"

        manifest, written_files = generate_release_bundle(
            repo_root,
            manifest_path=manifest_path,
            repo_sbom_path=repo_sbom_path,
            output_dir=output_dir,
            release_version=args.release_version,
            license_dir=args.license_dir,
            provenance_dir=args.provenance_dir,
            archive_args=list(args.source_archive or []),
            evidence_file=evidence_file,
            test_results_path=test_results_path,
            advisories_arg=advisories_arg,
            max_age_days=args.max_advisory_age_days,
            assessment_time=assessment_time,
            strict=bool(args.strict),
            zip_output=zip_path,
        )
        zip_sha = sha256_bytes(zip_path.read_bytes()) if zip_path and zip_path.is_file() else None
        zip_display = zip_path.relative_to(repo_root).as_posix() if zip_path else None
        if not args.quiet:
            sys.stderr.write(
                format_summary(manifest, output_dir_display, zip_display, zip_sha)
            )
        return int(manifest.get("qualification", {}).get("exit_code", 0))
    except InputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2
    except vr.InputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
