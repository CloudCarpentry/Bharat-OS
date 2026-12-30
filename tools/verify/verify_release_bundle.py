#!/usr/bin/env python3
"""Standalone verifier for a Bharat-OS release evidence bundle (FB-007F).

Verifies bundle integrity after packaging: missing/modified/mismatched evidence
files, SHA256SUMS completeness, path safety, manifest consistency, bundled
product and provenance identity, artifact hashes, qualification readiness and
optional deterministic ZIP archives.

Exit codes:
    0: bundle integrity verified (and strict gate passed if --strict)
    1: integrity mismatch, corrupt archive or strict-gate failure
    2: fatal CLI, input or filesystem error
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import os
import re
import sys
import zipfile
from pathlib import Path, PurePosixPath
from typing import Any, Dict, List, Optional, Sequence, Tuple

try:
    from tools.verify import generate_release_bundle as grb
    from tools.verify import generate_product_sbom as gps
    from tools.verify import generate_sbom as gs
except ImportError:  # direct script execution
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.verify import generate_release_bundle as grb
    from tools.verify import generate_product_sbom as gps
    from tools.verify import generate_sbom as gs

TOOL_NAME = "verify_release_bundle.py"
TOOL_VERSION = "1.0.0"
REPORT_SCHEMA = "bharat-os.release-bundle-verification.v1"
MAX_JSON_BYTES = 64 * 1024 * 1024
MAX_FILE_BYTES = 64 * 1024 * 1024

INTEGRITY = "integrity"
STRICT = "strict"


class InputError(Exception):
    pass


def _read_bytes_bounded(path: Path, label: str, limit: int = MAX_FILE_BYTES) -> bytes:
    if not path.is_file():
        raise InputError(f"{label} is not a regular file: '{path}'")
    if path.stat().st_size > limit:
        raise InputError(f"{label} exceeds {limit} byte limit: '{path}'")
    try:
        return path.read_bytes()
    except OSError as exc:
        raise InputError(f"cannot read {label} '{path}': {exc}") from exc


def _load_json(path: Path, label: str) -> Any:
    try:
        return json.loads(_read_bytes_bounded(path, label).decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise InputError(f"cannot parse {label} '{path}': {exc}") from exc


def _normalize_relative(value: Any, field: str) -> str:
    try:
        return grb.normalize_relative_path(value, field)
    except ValueError as exc:
        raise InputError(str(exc)) from exc


def _finding(findings: List[Dict[str, Any]], code: str, severity: str, message: str, *, path: Optional[str] = None) -> None:
    item: Dict[str, Any] = {"code": code, "severity": severity, "message": message}
    if path is not None:
        item["path"] = path
    if item not in findings:
        findings.append(item)


def _walk_bundle(bundle_dir: Path) -> Tuple[List[str], List[Dict[str, Any]]]:
    files: List[str] = []
    findings: List[Dict[str, Any]] = []
    for dirpath, dirnames, filenames in os.walk(bundle_dir, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for name in list(dirnames):
            candidate = Path(dirpath) / name
            if candidate.is_symlink():
                rel = candidate.relative_to(bundle_dir).as_posix()
                _finding(findings, "UNSAFE_SYMLINK", INTEGRITY, f"bundle contains a symlinked directory: '{rel}'", path=rel)
                dirnames.remove(name)
        for name in filenames:
            candidate = Path(dirpath) / name
            rel = candidate.relative_to(bundle_dir).as_posix()
            if candidate.is_symlink():
                _finding(findings, "UNSAFE_SYMLINK", INTEGRITY, f"bundle contains a symlink: '{rel}'", path=rel)
                continue
            if not candidate.is_file():
                _finding(findings, "UNSAFE_BUNDLE_FILE", INTEGRITY, f"bundle contains a non-regular file: '{rel}'", path=rel)
                continue
            try:
                normalized = _normalize_relative(rel, "bundle file")
            except InputError as exc:
                _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc), path=rel)
                continue
            files.append(normalized)
    return sorted(set(files)), findings


def verify_bundle(
    bundle_dir: Path,
    repo_root: Optional[Path] = None,
    zip_path: Optional[Path] = None,
    strict: bool = False,
) -> Dict[str, Any]:
    findings: List[Dict[str, Any]] = []
    bundle_dir = bundle_dir.resolve(strict=False)
    if not bundle_dir.exists() or not bundle_dir.is_dir():
        raise InputError(f"bundle directory does not exist or is not a directory: '{bundle_dir}'")
    if bundle_dir.is_symlink():
        raise InputError(f"bundle directory must not be a symlink: '{bundle_dir}'")

    all_files, walk_findings = _walk_bundle(bundle_dir)
    findings.extend(walk_findings)

    # Required files.
    for required in grb.REQUIRED_BUNDLE_FILES:
        if required not in all_files:
            _finding(findings, "MISSING_REQUIRED_FILE", INTEGRITY, f"required evidence file is missing: '{required}'", path=required)

    # Parse SHA256SUMS.
    sha_entries: Dict[str, str] = {}
    sha_file = bundle_dir / "SHA256SUMS"
    if sha_file.exists() and sha_file.is_file():
        try:
            text = sha_file.read_text(encoding="utf-8")
        except OSError as exc:
            _finding(findings, "SHA256SUMS_UNREADABLE", INTEGRITY, f"cannot read SHA256SUMS: {exc}")
            text = ""
        for line_number, raw_line in enumerate(text.splitlines(), 1):
            if not raw_line.strip():
                continue
            match = re.match(r"^([0-9a-fA-F]{64}) [ *](.+)$", raw_line)
            if not match:
                _finding(
                    findings,
                    "SHA256SUMS_MALFORMED",
                    INTEGRITY,
                    f"SHA256SUMS line {line_number} is malformed: '{raw_line}'",
                )
                continue
            digest, raw_path = match.group(1).lower(), match.group(2)
            try:
                normalized = _normalize_relative(raw_path, "SHA256SUMS path")
            except InputError as exc:
                _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc), path=raw_path)
                continue
            if normalized in sha_entries:
                _finding(findings, "SHA256SUMS_DUPLICATE_ENTRY", INTEGRITY, f"SHA256SUMS contains a duplicate entry: '{normalized}'", path=normalized)
                continue
            sha_entries[normalized] = digest

    # Every bundle file except SHA256SUMS must appear in SHA256SUMS.
    for rel_path in all_files:
        if rel_path == "SHA256SUMS":
            continue
        if rel_path not in sha_entries:
            _finding(findings, "MISSING_FROM_SHA256SUMS", INTEGRITY, f"bundle file is missing from SHA256SUMS: '{rel_path}'", path=rel_path)
    # Every SHA256SUMS entry must exist and match.
    for rel_path, expected in sorted(sha_entries.items()):
        target = bundle_dir / PurePosixPath(*rel_path.split("/"))
        if rel_path not in all_files:
            _finding(findings, "MISSING_EVIDENCE_FILE", INTEGRITY, f"SHA256SUMS references a missing file: '{rel_path}'", path=rel_path)
            continue
        actual = hashlib.sha256(_read_bytes_bounded(target, rel_path, MAX_FILE_BYTES)).hexdigest()
        if actual != expected:
            _finding(findings, "EVIDENCE_HASH_MISMATCH", INTEGRITY, f"SHA-256 mismatch for '{rel_path}': expected {expected}, actual {actual}", path=rel_path)

    # Parse RELEASE-MANIFEST.json.
    manifest_path = bundle_dir / "RELEASE-MANIFEST.json"
    manifest: Optional[Dict[str, Any]] = None
    if manifest_path.exists() and manifest_path.is_file():
        try:
            manifest = _load_json(manifest_path, "RELEASE-MANIFEST.json")
        except InputError as exc:
            _finding(findings, "RELEASE_MANIFEST_UNREADABLE", INTEGRITY, str(exc), path="RELEASE-MANIFEST.json")
        if manifest is not None and not isinstance(manifest, dict):
            _finding(findings, "RELEASE_MANIFEST_SCHEMA_INVALID", INTEGRITY, "RELEASE-MANIFEST.json root must be a JSON object", path="RELEASE-MANIFEST.json")
            manifest = None
        if isinstance(manifest, dict) and manifest.get("schema_version") != grb.MANIFEST_SCHEMA_VERSION:
            _finding(findings, "RELEASE_MANIFEST_SCHEMA_INVALID", INTEGRITY, f"unsupported schema_version {manifest.get('schema_version')!r}", path="RELEASE-MANIFEST.json")

    required_manifest_fields = (
        "schema_version",
        "generated_at",
        "synthetic_fixture",
        "release",
        "artifacts",
        "distributed_artifacts",
        "components",
        "licenses",
        "evidence_files",
        "qualification",
        "conflicts",
        "unresolved_licensing_obligations",
    )
    if isinstance(manifest, dict):
        for field_name in required_manifest_fields:
            if field_name not in manifest:
                _finding(findings, "RELEASE_MANIFEST_MISSING_FIELD", INTEGRITY, f"RELEASE-MANIFEST.json is missing field '{field_name}'", path="RELEASE-MANIFEST.json")

    # Manifest internal consistency.
    product_manifest: Optional[Dict[str, Any]] = None
    product_manifest_path = bundle_dir / "provenance" / "product-manifest.json"
    if product_manifest_path.exists() and product_manifest_path.is_file():
        try:
            product_manifest = _load_json(product_manifest_path, "product-manifest.json")
        except InputError as exc:
            _finding(findings, "PRODUCT_MANIFEST_UNREADABLE", INTEGRITY, str(exc), path="provenance/product-manifest.json")

    product_evidence: Optional[Dict[str, Any]] = None
    product_evidence_path = bundle_dir / "sbom" / "product-evidence.json"
    if product_evidence_path.exists() and product_evidence_path.is_file():
        try:
            product_evidence = _load_json(product_evidence_path, "product-evidence.json")
        except InputError as exc:
            _finding(findings, "PRODUCT_EVIDENCE_UNREADABLE", INTEGRITY, str(exc), path="sbom/product-evidence.json")

    # Validate other JSON files parse.
    for rel_path in (
        "sbom/product.spdx.json",
        "provenance/source-provenance.json",
        "security/vulnerability-report.json",
        "qualification/test-results.json",
        "qualification/footprint-report.json",
        "qualification/release-readiness.json",
    ):
        target = bundle_dir / PurePosixPath(*rel_path.split("/"))
        if target.exists() and target.is_file():
            try:
                _load_json(target, rel_path)
            except InputError as exc:
                _finding(findings, "BUNDLED_JSON_INVALID", INTEGRITY, str(exc), path=rel_path)

    # SPDX schema validation.
    spdx_path = bundle_dir / "sbom" / "product.spdx.json"
    if spdx_path.exists() and spdx_path.is_file():
        try:
            spdx_doc = _load_json(spdx_path, "product.spdx.json")
            errors = gs.validate_spdx_document(spdx_doc)
            for error in errors:
                _finding(findings, "SPDX_INVALID", INTEGRITY, f"product SPDX validation error: {error}", path="sbom/product.spdx.json")
        except InputError as exc:
            _finding(findings, "SPDX_INVALID", INTEGRITY, str(exc), path="sbom/product.spdx.json")

    if isinstance(manifest, dict):
        # evidence_files checks.
        evidence_files = manifest.get("evidence_files")
        if isinstance(evidence_files, list):
            seen_evidence = set()
            for entry in evidence_files:
                if not isinstance(entry, dict):
                    _finding(findings, "RELEASE_MANIFEST_INVALID_FIELD", INTEGRITY, "evidence_files entry must be an object", path="RELEASE-MANIFEST.json")
                    continue
                try:
                    rel = _normalize_relative(entry.get("path"), "evidence file path")
                except InputError as exc:
                    _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc))
                    continue
                if rel in ("RELEASE-MANIFEST.json", "SHA256SUMS"):
                    _finding(findings, "RELEASE_MANIFEST_SELF_HASH", INTEGRITY, f"evidence_files must not include '{rel}'", path=rel)
                    continue
                if rel in seen_evidence:
                    _finding(findings, "EVIDENCE_FILE_DUPLICATE", INTEGRITY, f"duplicate evidence_files entry: '{rel}'", path=rel)
                    continue
                seen_evidence.add(rel)
                target = bundle_dir / PurePosixPath(*rel.split("/"))
                if rel not in all_files:
                    _finding(findings, "MISSING_EVIDENCE_FILE", INTEGRITY, f"evidence_files references a missing file: '{rel}'", path=rel)
                    continue
                actual = hashlib.sha256(_read_bytes_bounded(target, rel, MAX_FILE_BYTES)).hexdigest()
                expected = entry.get("sha256")
                if isinstance(expected, str) and expected.lower() != actual:
                    _finding(findings, "EVIDENCE_HASH_MISMATCH", INTEGRITY, f"SHA-256 mismatch for '{rel}': expected {expected}, actual {actual}", path=rel)
                size = entry.get("size_bytes")
                if isinstance(size, int) and not isinstance(size, bool):
                    if size != target.stat().st_size:
                        _finding(findings, "EVIDENCE_SIZE_MISMATCH", INTEGRITY, f"size mismatch for '{rel}': expected {size}, actual {target.stat().st_size}", path=rel)
            # Every bundle file except manifest and SHA256SUMS must be listed.
            expected_evidence = {p for p in all_files if p not in ("RELEASE-MANIFEST.json", "SHA256SUMS")}
            for missing in sorted(expected_evidence - seen_evidence):
                _finding(findings, "UNLISTED_EVIDENCE_FILE", INTEGRITY, f"bundle file is not listed in evidence_files: '{missing}'", path=missing)

        release = manifest.get("release") if isinstance(manifest.get("release"), dict) else {}
        artifacts = manifest.get("artifacts")
        if isinstance(artifacts, list):
            for art in artifacts:
                if not isinstance(art, dict):
                    continue
                raw_path = art.get("path")
                if not isinstance(raw_path, str):
                    continue
                try:
                    rel = _normalize_relative(raw_path, "artifact path")
                except InputError as exc:
                    _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc), path=raw_path)
                    continue
                # Verify artifact against repository if available.
                if repo_root is not None:
                    target = repo_root / PurePosixPath(*rel.split("/"))
                    if not target.exists() or not target.is_file():
                        _finding(findings, "ARTIFACT_MISSING", INTEGRITY, f"distributed artifact is missing: '{rel}'", path=rel)
                        continue
                    expected_sha = art.get("sha256")
                    actual_sha = hashlib.sha256(_read_bytes_bounded(target, rel, MAX_FILE_BYTES)).hexdigest()
                    if isinstance(expected_sha, str) and expected_sha.lower() != actual_sha:
                        _finding(findings, "ARTIFACT_CHECKSUM_MISMATCH", INTEGRITY, f"artifact SHA-256 mismatch for '{rel}': expected {expected_sha}, actual {actual_sha}", path=rel)
                    expected_size = art.get("size_bytes")
                    if isinstance(expected_size, int) and not isinstance(expected_size, bool):
                        if expected_size != target.stat().st_size:
                            _finding(findings, "ARTIFACT_SIZE_MISMATCH", INTEGRITY, f"artifact size mismatch for '{rel}': expected {expected_size}, actual {target.stat().st_size}", path=rel)
                # Verify artifact metadata against bundled product manifest.
                if isinstance(product_manifest, dict):
                    pm_artifacts = product_manifest.get("artifacts")
                    pm_record = None
                    if isinstance(pm_artifacts, list):
                        for item in pm_artifacts:
                            if isinstance(item, dict) and item.get("path") == raw_path:
                                pm_record = item
                                break
                    if pm_record is not None:
                        if isinstance(art.get("expected_sha256"), str) and pm_record.get("sha256") != art.get("expected_sha256"):
                            _finding(findings, "ARTIFACT_METADATA_MISMATCH", INTEGRITY, f"artifact expected checksum differs from product manifest for '{rel}'", path=rel)
                        if isinstance(art.get("expected_size_bytes"), int) and not isinstance(art.get("expected_size_bytes"), bool):
                            if pm_record.get("size_bytes") != art.get("expected_size_bytes"):
                                _finding(findings, "ARTIFACT_METADATA_MISMATCH", INTEGRITY, f"artifact expected size differs from product manifest for '{rel}'", path=rel)
                if art.get("verified") is False:
                    _finding(findings, "PRODUCT_EVIDENCE_ARTIFACT_UNVERIFIED", INTEGRITY, f"product evidence did not verify artifact '{rel}'", path=rel)

        # Product manifest identity and source revision.
        if isinstance(product_manifest, dict):
            try:
                expected_identity = gps._product_identity_sha256(product_manifest)
            except Exception:
                expected_identity = None
            if isinstance(release, dict):
                if isinstance(expected_identity, str) and release.get("product_identity_sha256") != expected_identity:
                    _finding(findings, "PRODUCT_IDENTITY_MISMATCH", INTEGRITY, "product identity SHA-256 does not match the bundled product manifest", path="provenance/product-manifest.json")
                if release.get("configuration_sha256") != product_manifest.get("provenance", {}).get("configuration_sha256"):
                    _finding(findings, "CONFIGURATION_MISMATCH", INTEGRITY, "configuration SHA-256 does not match the bundled product manifest", path="provenance/product-manifest.json")
                if release.get("source_revision", {}).get("manifest_commit") != product_manifest.get("provenance", {}).get("commit"):
                    _finding(findings, "SOURCE_REVISION_MISMATCH", INTEGRITY, "source commit does not match the bundled product manifest", path="provenance/product-manifest.json")
                pm_product = product_manifest.get("product") if isinstance(product_manifest.get("product"), dict) else {}
                if isinstance(release.get("product"), dict):
                    for key in ("name", "pack", "board", "architecture", "memory_model", "execution_profile", "personality", "runtime_model", "target_name"):
                        if release["product"].get(key) != pm_product.get(key):
                            _finding(findings, "PRODUCT_IDENTITY_MISMATCH", INTEGRITY, f"product {key} does not match the bundled product manifest", path="provenance/product-manifest.json")
            if product_manifest.get("product", {}).get("name") is None:
                _finding(findings, "PRODUCT_IDENTITY_MISSING", INTEGRITY, "bundled product manifest has no product name", path="provenance/product-manifest.json")
            if product_manifest.get("product_identity_sha256") is None:
                _finding(findings, "PRODUCT_IDENTITY_MISSING", INTEGRITY, "bundled product manifest has no product identity SHA-256", path="provenance/product-manifest.json")

        # Product evidence consistency.
        if isinstance(product_evidence, dict):
            if product_evidence.get("product", {}).get("product_identity_sha256") != release.get("product_identity_sha256"):
                _finding(findings, "PRODUCT_EVIDENCE_MISMATCH", INTEGRITY, "product evidence identity does not match the release manifest", path="sbom/product-evidence.json")
            if product_evidence.get("product", {}).get("build_configuration_sha256") != release.get("configuration_sha256"):
                _finding(findings, "PRODUCT_EVIDENCE_MISMATCH", INTEGRITY, "product evidence configuration SHA-256 does not match the release manifest", path="sbom/product-evidence.json")
            if product_evidence.get("synthetic_fixture") is not manifest.get("synthetic_fixture"):
                _finding(findings, "PRODUCT_EVIDENCE_MISMATCH", INTEGRITY, "synthetic_fixture flag differs between evidence and release manifest", path="sbom/product-evidence.json")
            if product_evidence.get("verification", {}).get("artifact_verification") != "PASS":
                _finding(findings, "PRODUCT_EVIDENCE_ARTIFACT_UNVERIFIED", INTEGRITY, "product evidence did not verify all declared artifacts", path="sbom/product-evidence.json")
            # Product evidence assessment time should match release generation time.
            if product_evidence.get("assessment_time") != manifest.get("generated_at"):
                _finding(findings, "INCONSISTENT_ASSESSMENT_TIME", INTEGRITY, "product evidence assessment time does not match release generation time", path="sbom/product-evidence.json")

        # Vulnerability report consistency.
        vuln_path = bundle_dir / "security" / "vulnerability-report.json"
        vuln_report = None
        if vuln_path.exists() and vuln_path.is_file():
            try:
                vuln_report = _load_json(vuln_path, "vulnerability-report.json")
            except InputError:
                vuln_report = None
        if isinstance(vuln_report, dict):
            if vuln_report.get("assessment_time") not in (None, manifest.get("generated_at")):
                _finding(findings, "STALE_VULNERABILITY_EVIDENCE", STRICT, "vulnerability report assessment time does not match release generation time", path="security/vulnerability-report.json")
            db = vuln_report.get("advisory_database")
            if isinstance(db, dict) and db.get("status") not in (None, "OK"):
                _finding(findings, "ADVISORY_DATABASE_NOT_OK", STRICT, f"local advisory database status is {db.get('status')}", path="security/vulnerability-report.json")
            if isinstance(vuln_report, dict) and vuln_report.get("status") == "NOT_RUN":
                _finding(findings, "VULNERABILITY_ASSESSMENT_NOT_RUN", STRICT, "vulnerability assessment was not run", path="security/vulnerability-report.json")

        # Product evidence vulnerability assessment preservation checks.
        if isinstance(product_evidence, dict):
            va = product_evidence.get("vulnerability_assessment") or {}
            focused = va.get("focused_tf_psa_crypto_1_2_0") or {}
            va_summary = va.get("summary") or {}
            if focused.get("product_suppression_applied") is True:
                _finding(findings, "ADVISORY_SUPPRESSION_DETECTED", INTEGRITY, "TF-PSA-Crypto 1.2.0 advisory suppression is applied", path="sbom/product-evidence.json")
            if va_summary.get("tf_psa_crypto_1_2_0_suppressed") is True:
                _finding(findings, "ADVISORY_SUPPRESSION_DETECTED", INTEGRITY, "TF-PSA-Crypto 1.2.0 advisory suppression is reported", path="sbom/product-evidence.json")

        # License attribution checks.
        licenses = manifest.get("licenses") if isinstance(manifest, dict) else None
        license_bundle_paths: set[str] = set()
        if isinstance(licenses, list):
            for entry in licenses:
                if not isinstance(entry, dict):
                    continue
                try:
                    rel = _normalize_relative(entry.get("bundle_path"), "license bundle path")
                except InputError as exc:
                    _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc))
                    continue
                license_bundle_paths.add(rel)
                target = bundle_dir / PurePosixPath(*rel.split("/"))
                if rel not in all_files:
                    _finding(findings, "MISSING_LICENSE_FILE", INTEGRITY, f"licensed file is missing from the bundle: '{rel}'", path=rel)
                    continue
                actual = hashlib.sha256(_read_bytes_bounded(target, rel, MAX_FILE_BYTES)).hexdigest()
                if isinstance(entry.get("sha256"), str) and entry["sha256"].lower() != actual:
                    _finding(findings, "LICENSE_HASH_MISMATCH", INTEGRITY, f"license file SHA-256 mismatch: '{rel}'", path=rel)
                if isinstance(entry.get("size_bytes"), int) and not isinstance(entry.get("size_bytes"), bool):
                    if entry["size_bytes"] != target.stat().st_size:
                        _finding(findings, "LICENSE_SIZE_MISMATCH", INTEGRITY, f"license file size mismatch: '{rel}'", path=rel)
        # Any file under LICENSES not attributed in manifest.
        for rel in all_files:
            if rel.startswith("LICENSES/"):
                if rel not in license_bundle_paths:
                    _finding(findings, "UNATTRIBUTED_LICENSE_FILE", INTEGRITY, f"license file is not attributed in RELEASE-MANIFEST.json: '{rel}'", path=rel)
        components = manifest.get("components") if isinstance(manifest, dict) else None
        if isinstance(components, list):
            for comp in components:
                if not isinstance(comp, dict):
                    continue
                component_path = comp.get("component")
                for bundle_rel in comp.get("license_bundle_files", []) or []:
                    try:
                        normalized = _normalize_relative(bundle_rel, "component license file")
                    except InputError as exc:
                        _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc))
                        continue
                    if normalized not in license_bundle_paths:
                        _finding(findings, "LICENSE_ATTRIBUTION_MISMATCH", INTEGRITY, f"component {component_path!r} references an unlisted license file: '{normalized}'", path=normalized)
                if isinstance(component_path, str):
                    # Verify attribution appears in THIRD-PARTY-NOTICES.txt.
                    notices_path = bundle_dir / "THIRD-PARTY-NOTICES.txt"
                    if notices_path.exists() and notices_path.is_file():
                        try:
                            notices_text = notices_path.read_text(encoding="utf-8")
                        except OSError:
                            notices_text = ""
                        if f"Component: {component_path}" not in notices_text:
                            _finding(findings, "MISSING_ATTRIBUTION_IN_NOTICES", INTEGRITY, f"component is missing from THIRD-PARTY-NOTICES.txt: '{component_path}'", path="THIRD-PARTY-NOTICES.txt")

        # Readiness consistency.
        readiness_path = bundle_dir / "qualification" / "release-readiness.json"
        readiness = None
        if readiness_path.exists() and readiness_path.is_file():
            try:
                readiness = _load_json(readiness_path, "release-readiness.json")
            except InputError:
                readiness = None
        if isinstance(readiness, dict) and isinstance(manifest, dict):
            qual = manifest.get("qualification") if isinstance(manifest.get("qualification"), dict) else {}
            if readiness.get("overall_status") != qual.get("overall_status"):
                _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "release-readiness overall status does not match RELEASE-MANIFEST", path="qualification/release-readiness.json")
            if readiness.get("synthetic_fixture") != manifest.get("synthetic_fixture"):
                _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "synthetic_fixture flag differs between readiness and release manifest", path="qualification/release-readiness.json")
            if readiness.get("certification") is not False:
                _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "release readiness must not claim certification", path="qualification/release-readiness.json")
            if readiness.get("commercial_compliance_conclusion") is not False:
                _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "release readiness must not claim commercial compliance", path="qualification/release-readiness.json")
            if readiness.get("strict_violations") != qual.get("strict_violations"):
                _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "strict violations differ between readiness and release manifest", path="qualification/release-readiness.json")
            # readiness gates must match manifest gates.
            r_gates = readiness.get("gates")
            m_gates = qual.get("gates")
            if isinstance(r_gates, list) and isinstance(m_gates, list):
                if len(r_gates) != len(m_gates):
                    _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, "gate count differs between readiness and release manifest", path="qualification/release-readiness.json")
                else:
                    for rg, mg in zip(r_gates, m_gates):
                        if rg.get("id") != mg.get("id") or rg.get("status") != mg.get("status"):
                            _finding(findings, "READINESS_INCONSISTENT", INTEGRITY, f"gate {rg.get('id')!r} differs between readiness and release manifest", path="qualification/release-readiness.json")
                            break

        # Source revision against current repository, if provided.
        if repo_root is not None and isinstance(release, dict):
            cur_commit, cur_dirty = gps._git_state(repo_root)
            expected_commit = release.get("source_revision", {}).get("manifest_commit")
            if cur_commit is not None and isinstance(expected_commit, str) and expected_commit != cur_commit:
                _finding(findings, "SOURCE_REVISION_MISMATCH", STRICT, f"bundle commit {expected_commit} does not match current repository HEAD {cur_commit}", path="RELEASE-MANIFEST.json")
            if cur_dirty is True:
                _finding(findings, "REPOSITORY_DIRTY", STRICT, "current repository working tree is dirty", path="RELEASE-MANIFEST.json")
            # Recompute configuration fingerprint if build directory exists.
            pm_build_dir = None
            if isinstance(product_manifest, dict):
                pm_exec = product_manifest.get("execution") if isinstance(product_manifest.get("execution"), dict) else {}
                if isinstance(pm_exec.get("build_dir"), str):
                    try:
                        build_dir, _ = gps._resolve_repo_path(pm_exec["build_dir"], repo_root, "execution.build_dir")
                        pm_build_dir = build_dir
                    except gps.PathSafetyError:
                        pm_build_dir = None
            if pm_build_dir is not None and pm_build_dir.is_dir():
                computed = gps._compute_configuration_sha256(pm_build_dir)
                if computed is not None and computed.lower() != str(release.get("configuration_sha256") or "").lower():
                    _finding(findings, "CONFIGURATION_MISMATCH", STRICT, f"build directory configuration fingerprint {computed} does not match bundle", path="RELEASE-MANIFEST.json")
            if release.get("source_revision", {}).get("dirty_tree") is True:
                _finding(findings, "DIRTY_TREE", STRICT, "release bundle records a dirty source tree", path="RELEASE-MANIFEST.json")

        # Synthetic evidence is a strict-only finding (labelled synthetic is still integrity-valid).
        if isinstance(manifest, dict) and manifest.get("synthetic_fixture") is True:
            _finding(findings, "SYNTHETIC_EVIDENCE_NOT_GENUINE", STRICT, "bundle is built from clearly labelled synthetic fixture data, not genuine product evidence", path="RELEASE-MANIFEST.json")

        # Version unknown.
        if isinstance(manifest, dict) and manifest.get("release", {}).get("product", {}).get("version") == grb.UNKNOWN:
            _finding(findings, "RELEASE_VERSION_UNKNOWN", STRICT, "release version is UNKNOWN", path="RELEASE-MANIFEST.json")

        # Readiness overall status and strict gate checks.
        if isinstance(manifest, dict):
            qual = manifest.get("qualification") if isinstance(manifest.get("qualification"), dict) else {}
            if qual.get("overall_status") != "PASS":
                _finding(findings, "RELEASE_READINESS_NOT_PASS", STRICT, f"release readiness overall status is {qual.get('overall_status')}", path="qualification/release-readiness.json")
            for gate in qual.get("gates", []) if isinstance(qual.get("gates"), list) else []:
                if isinstance(gate, dict) and gate.get("status") != grb.PASS:
                    _finding(findings, "QUALIFICATION_GATE_NOT_PASS", STRICT, f"qualification gate {gate.get('id')} is {gate.get('status')}", path="qualification/release-readiness.json")
            if qual.get("strict_violations"):
                _finding(findings, "STRICT_VIOLATIONS_RECORDED", STRICT, "release bundle records strict-mode violations", path="qualification/release-readiness.json")

    # ZIP verification.
    zip_report: Dict[str, Any] = {"checked": False, "path": None, "findings": []}
    if zip_path is not None:
        zip_report["checked"] = True
        zip_report["path"] = str(zip_path)
        if not zip_path.exists() or not zip_path.is_file():
            _finding(findings, "ZIP_MISSING", INTEGRITY, f"ZIP archive does not exist: '{zip_path}'", path=str(zip_path))
        else:
            try:
                with zipfile.ZipFile(zip_path, "r") as zf:
                    bad = zf.testzip()
                    if bad is not None:
                        _finding(findings, "ARCHIVE_CORRUPT", INTEGRITY, f"ZIP archive CRC failure in entry '{bad}'", path=str(zip_path))
                    names = zf.namelist()
                    normalized_names = []
                    for name in names:
                        candidate = name.replace("\\", "/")
                        if candidate.endswith("/"):
                            continue
                        try:
                            normalized = _normalize_relative(candidate, "archive entry")
                        except InputError as exc:
                            _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc), path=name)
                            continue
                        info = zf.getinfo(name)
                        mode = (info.external_attr >> 16) & 0o170000
                        if mode == 0o120000:
                            _finding(findings, "UNSAFE_SYMLINK", INTEGRITY, f"ZIP archive contains a symlink entry: '{name}'", path=name)
                            continue
                        prefix = grb.ZIP_TOP_LEVEL + "/"
                        if candidate.startswith(prefix):
                            rel = candidate[len(prefix):]
                        elif candidate in all_files:
                            rel = candidate
                        else:
                            _finding(findings, "ARCHIVE_LAYOUT_MISMATCH", INTEGRITY, f"ZIP entry has an unexpected path: '{name}'", path=name)
                            continue
                        try:
                            rel = _normalize_relative(rel, "archive entry")
                        except InputError as exc:
                            _finding(findings, "UNSAFE_PATH", INTEGRITY, str(exc), path=name)
                            continue
                        if rel in normalized_names:
                            _finding(findings, "ARCHIVE_DUPLICATE_ENTRY", INTEGRITY, f"ZIP archive contains a duplicate entry: '{rel}'", path=rel)
                            continue
                        normalized_names.append(rel)
                        try:
                            data = zf.read(info)
                        except (zipfile.BadZipFile, RuntimeError, OSError) as exc:
                            _finding(findings, "ARCHIVE_CORRUPT", INTEGRITY, f"cannot read ZIP entry '{name}': {exc}", path=name)
                            continue
                        if rel in all_files:
                            expected_bytes = (bundle_dir / PurePosixPath(*rel.split("/"))).read_bytes()
                            if data != expected_bytes:
                                _finding(findings, "ARCHIVE_CONTENT_MISMATCH", INTEGRITY, f"ZIP entry differs from bundle file: '{rel}'", path=rel)
                    # Compare entry set against bundle file set.
                    zip_set = set(normalized_names)
                    bundle_set = set(all_files)
                    for missing in sorted(bundle_set - zip_set):
                        _finding(findings, "ARCHIVE_CONTENT_MISMATCH", INTEGRITY, f"ZIP archive is missing bundle file: '{missing}'", path=missing)
                    for extra in sorted(zip_set - bundle_set):
                        _finding(findings, "ARCHIVE_CONTENT_MISMATCH", INTEGRITY, f"ZIP archive contains an extra file: '{extra}'", path=extra)
            except (zipfile.BadZipFile, OSError) as exc:
                _finding(findings, "ARCHIVE_CORRUPT", INTEGRITY, f"ZIP archive is corrupt or unreadable: {exc}", path=str(zip_path))

    # Deduplicate findings while preserving order.
    unique_findings: List[Dict[str, Any]] = []
    for item in findings:
        if item not in unique_findings:
            unique_findings.append(item)
    integrity_findings = [item for item in unique_findings if item["severity"] == INTEGRITY]
    strict_findings = [item for item in unique_findings if item["severity"] == STRICT]
    integrity_ok = not integrity_findings
    strict_ok = integrity_ok and not strict_findings
    if strict:
        exit_code = 0 if strict_ok else 1
    else:
        exit_code = 0 if integrity_ok else 1

    report = {
        "report_schema": REPORT_SCHEMA,
        "tool": {"name": TOOL_NAME, "version": TOOL_VERSION},
        "bundle": str(bundle_dir),
        "zip": zip_report,
        "strict_mode": strict,
        "integrity_verified": integrity_ok,
        "strict_passed": strict_ok,
        "findings": sorted(unique_findings, key=lambda x: (x["severity"], x["code"], x.get("path") or "", x["message"])),
        "integrity_findings": sorted(integrity_findings, key=lambda x: (x["code"], x.get("path") or "", x["message"])),
        "strict_findings": sorted(strict_findings, key=lambda x: (x["code"], x.get("path") or "", x["message"])),
        "summary": {
            "file_count": len(all_files),
            "integrity_finding_count": len(integrity_findings),
            "strict_finding_count": len(strict_findings),
            "exit_code": exit_code,
        },
    }
    return report


def _human_summary(report: Dict[str, Any]) -> str:
    lines = [
        "Bharat-OS Release Bundle Verification",
        "=====================================",
        f"Bundle: {report['bundle']}",
        f"Files checked: {report['summary']['file_count']}",
        f"Integrity verified: {str(report['integrity_verified']).lower()}",
        f"Strict mode: {str(report['strict_mode']).lower()} | Strict passed: {str(report['strict_passed']).lower()}",
        f"Integrity findings: {report['summary']['integrity_finding_count']}",
        f"Strict findings: {report['summary']['strict_finding_count']}",
        f"Exit code: {report['summary']['exit_code']}",
    ]
    if report["zip"].get("checked"):
        lines.append(f"ZIP archive: {report['zip'].get('path')} checked")
    if report["findings"]:
        lines.append("")
        lines.append("Findings:")
        for finding in report["findings"]:
            path = f" ({finding['path']})" if finding.get("path") else ""
            lines.append(f"  [{finding['severity']}] {finding['code']}{path}: {finding['message']}")
    return "\n".join(lines) + "\n"


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify a Bharat-OS release evidence bundle after packaging. Offline only."
    )
    parser.add_argument("--bundle", required=True, help="Release evidence bundle directory.")
    parser.add_argument("--zip", help="Optional deterministic ZIP archive to verify alongside the bundle.")
    parser.add_argument(
        "--repo-root",
        help="Repository root used to verify distributed artifact hashes. Defaults to the bundle parent directory.",
    )
    parser.add_argument("--output", help="Write the JSON report to a file instead of standard output.")
    parser.add_argument("--strict", action="store_true", help="Fail on incomplete, conflicting or stale required evidence.")
    parser.add_argument("--quiet", action="store_true", help="Do not print the human-readable summary to stderr.")
    args = parser.parse_args(argv)
    try:
        bundle_raw = args.bundle.replace("\\", "/")
        bundle_dir = Path(bundle_raw)
        if not bundle_dir.is_absolute():
            bundle_dir = Path.cwd() / bundle_dir
        bundle_dir = bundle_dir.resolve(strict=False)
        repo_root = None
        if args.repo_root:
            repo_candidate = Path(args.repo_root.replace("\\", "/"))
            if not repo_candidate.exists() or not repo_candidate.is_dir():
                raise InputError(f"repository root does not exist or is not a directory: '{args.repo_root}'")
            repo_root = repo_candidate.resolve()
        else:
            repo_root = bundle_dir.parent
        zip_path = None
        if args.zip:
            zip_raw = args.zip.replace("\\", "/")
            zip_path = Path(zip_raw)
            if not zip_path.is_absolute():
                zip_path = Path.cwd() / zip_path
            zip_path = zip_path.resolve(strict=False)
        report = verify_bundle(bundle_dir, repo_root=repo_root, zip_path=zip_path, strict=bool(args.strict))
        text = json.dumps(report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"
        if args.output:
            out_path = Path(args.output)
            if not out_path.is_absolute():
                out_path = (repo_root or bundle_dir.parent) / out_path
            out_path.parent.mkdir(parents=True, exist_ok=True)
            out_path.write_text(text, encoding="utf-8", newline="\n")
        else:
            sys.stdout.write(text)
        if not args.quiet:
            sys.stderr.write(_human_summary(report))
        return int(report["summary"]["exit_code"])
    except InputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2
    except OSError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
