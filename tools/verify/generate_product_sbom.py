#!/usr/bin/env python3
"""Deterministic offline product-specific SPDX 2.3 SBOM and evidence report.

FB-007E / BH-DEL-011B.  This tool extends the repository-level source SBOM
(FB-007) with verified Bharat-OS product-level build and packaging evidence.
It is intentionally read-only with respect to the product builder, pack
resolver and third-party sources.  Inclusion is claimed only when supporting
build/packaging evidence exists and is internally consistent.
"""

from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path, PurePosixPath
from typing import Any, Dict, Iterable, List, Optional, Sequence, Set, Tuple

try:
    from tools.verify import generate_sbom as gs
    from tools.verify import vulnerability_report as vr
except ImportError:  # direct script execution
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.verify import generate_sbom as gs
    from tools.verify import vulnerability_report as vr


TOOL_NAME = "generate_product_sbom.py"
TOOL_VERSION = "1.0.0"
REPORT_SCHEMA = "bharat-os.product-sbom-evidence.v1"
SPDX_VERSION = "SPDX-2.3"
DOCUMENT_ID = "SPDXRef-DOCUMENT"
REPOSITORY_URL = "https://github.com/CloudCarpentry/Bharat-OS"
NOASSERTION = "NOASSERTION"
UNKNOWN = "UNKNOWN"
MAX_JSON_BYTES = 64 * 1024 * 1024

# Component inclusion classifications (Step 3).
SELECTED_IN_PRODUCT_PLAN = "SELECTED_IN_PRODUCT_PLAN"
COMPILED = "COMPILED"
LINKED = "LINKED"
PACKAGED = "PACKAGED"
VERIFIED_EXCLUDED = "VERIFIED_EXCLUDED"
UNKNOWN_STATUS = "UNKNOWN"
CONFLICTING_EVIDENCE = "CONFLICTING_EVIDENCE"
ALL_CLASSIFICATIONS = (
    SELECTED_IN_PRODUCT_PLAN,
    COMPILED,
    LINKED,
    PACKAGED,
    VERIFIED_EXCLUDED,
    UNKNOWN_STATUS,
    CONFLICTING_EVIDENCE,
)

# Product inventory statuses.
EXACT_VERIFIED = "EXACT_VERIFIED"
PARTIAL = "PARTIAL"
PLANNED_ONLY = "PLANNED_ONLY"
INVENTORY_CONFLICTING = "CONFLICTING_EVIDENCE"

DISCLAIMER = (
    "Evidence-based product dependency assessment, not a legal compliance "
    "certificate and not a guarantee that no vulnerability exists. Inclusion "
    "is limited to the supplied build/packaging evidence and verified artifacts."
)

# Same LLD map token pattern used by tools/pack_resolver/image.py (read-only reuse
# of the established evidence syntax, with lenient reporting of unknown objects).
_LINKED_OBJECT = re.compile(
    r"(?:^|[\s/])(?:lib([\w.+-]+)\.a\(([^)\s]+)\)|"
    r"((?:[\w.+-]+/)*CMakeFiles/\S+?\.(?:obj|o)))(?=[:)\s]|$)",
    re.MULTILINE,
)

_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")


class InputError(Exception):
    """Fatal CLI/input/schema error.  Exit code 2."""


class PathSafetyError(ValueError):
    """A declared repository-relative path is unsafe or escapes the repo."""


# ---------------------------------------------------------------------------
# Small deterministic helpers
# ---------------------------------------------------------------------------


def _canonical_json(value: Any) -> str:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_text(text: str) -> str:
    return _sha256_bytes(text.encode("utf-8"))


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _display_path(path: Path, repo_root: Path) -> str:
    try:
        return path.resolve().relative_to(repo_root.resolve()).as_posix() or "."
    except (OSError, ValueError):
        return path.as_posix()


def _json_safe(value: Any) -> Any:
    """Convert sets and Path objects so output stays JSON-serializable."""
    if isinstance(value, dict):
        return {str(k): _json_safe(v) for k, v in sorted(value.items(), key=lambda kv: str(kv[0]))}
    if isinstance(value, (list, tuple)):
        return [_json_safe(v) for v in value]
    if isinstance(value, (set, frozenset)):
        return sorted((_json_safe(v) for v in value), key=_canonical_json)
    if isinstance(value, Path):
        return value.as_posix()
    return value


def _dedupe_sorted_dicts(items: Iterable[Dict[str, Any]]) -> List[Dict[str, Any]]:
    unique = {_canonical_json(_json_safe(item)): _json_safe(item) for item in items}
    return [unique[key] for key in sorted(unique)]


def _dedupe_strings(values: Iterable[str]) -> List[str]:
    return sorted({str(v) for v in values if isinstance(v, str) and v})


def _append_unique(records: List[Dict[str, Any]], record: Dict[str, Any], *, sort_key: str = "code") -> None:
    if record not in records:
        records.append(record)
        records.sort(key=lambda item: (str(item.get(sort_key, "")), str(item.get("message", ""))))


def _read_json(path: Path, label: str, *, fatal: bool = True) -> Optional[Any]:
    try:
        if not path.is_file():
            raise InputError(f"{label} does not exist or is not a regular file: '{path}'")
        if path.stat().st_size > MAX_JSON_BYTES:
            raise InputError(f"{label} exceeds {MAX_JSON_BYTES} byte limit: '{path}'")
        text = path.read_text(encoding="utf-8")
        return json.loads(text)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        if fatal:
            raise InputError(f"cannot load {label} '{path}': {exc}") from exc
        return None


def _resolve_repo_path(
    raw: Any,
    repo_root: Path,
    field: str,
    *,
    allow_absolute_inside_repo: bool = True,
) -> Tuple[Path, str]:
    """Resolve a manifest/evidence path safely inside the repository root."""
    if not isinstance(raw, str) or not raw.strip():
        raise PathSafetyError(f"{field}: path must be a non-empty string")
    text = raw.strip()
    norm = text.replace("\\", "/")
    if norm.startswith("//") or norm.startswith("/") or re.match(r"^[A-Za-z]:", norm):
        if not allow_absolute_inside_repo:
            raise PathSafetyError(f"{field}: absolute path not permitted: '{raw}'")
        candidate = Path(text)
        if not candidate.is_absolute():
            raise PathSafetyError(f"{field}: absolute path not permitted: '{raw}'")
        if ".." in norm.split("/"):
            raise PathSafetyError(f"{field}: path traversal is not permitted: '{raw}'")
        root = repo_root.resolve()
        resolved = candidate.resolve(strict=False)
        try:
            rel = resolved.relative_to(root).as_posix()
        except ValueError as exc:
            raise PathSafetyError(f"{field}: path escapes repository root: '{raw}'") from exc
        if not rel or rel == ".":
            raise PathSafetyError(f"{field}: path resolves to repository root: '{raw}'")
        return resolved, rel
    parts = [part for part in norm.split("/") if part not in ("", ".")]
    if any(part == ".." for part in parts):
        raise PathSafetyError(f"{field}: path traversal is not permitted: '{raw}'")
    if not parts:
        raise PathSafetyError(f"{field}: path is empty: '{raw}'")
    posix = PurePosixPath(*parts).as_posix()
    root = repo_root.resolve()
    resolved = (root / posix).resolve(strict=False)
    try:
        rel = resolved.relative_to(root).as_posix()
    except ValueError as exc:
        raise PathSafetyError(f"{field}: path escapes repository root: '{raw}'") from exc
    if not rel or rel == ".":
        raise PathSafetyError(f"{field}: path resolves to repository root: '{raw}'")
    return resolved, rel


def _resolve_cli_input(raw: str, repo_root: Path, label: str) -> Path:
    path = Path(raw)
    if path.is_absolute():
        return path.resolve(strict=False)
    resolved = (repo_root / path).resolve(strict=False)
    try:
        resolved.relative_to(repo_root.resolve())
    except ValueError as exc:
        raise InputError(f"{label} path escapes repository root: '{raw}'") from exc
    return resolved


def _resolve_optional_file_path(
    raw: Any,
    repo_root: Path,
    field: str,
    issues: List[Dict[str, Any]],
    issue_code: str = "UNSAFE_PATH",
) -> Tuple[Optional[Path], Optional[str]]:
    try:
        return _resolve_repo_path(raw, repo_root, field)
    except PathSafetyError as exc:
        issues.append({"code": issue_code, "message": str(exc)})
        return None, None


# ---------------------------------------------------------------------------
# Git and configuration fingerprint helpers
# ---------------------------------------------------------------------------


def _git_state(repo_root: Path) -> Tuple[Optional[str], Optional[bool]]:
    if not (repo_root / ".git").exists():
        return None, None
    try:
        rev = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        status = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
    except (OSError, subprocess.SubprocessError):
        return None, None
    commit = rev.stdout.strip() if rev.returncode == 0 and rev.stdout.strip() else None
    dirty = bool(status.stdout.strip()) if status.returncode == 0 else None
    return commit, dirty


def _compute_configuration_sha256(build_dir: Path) -> Optional[str]:
    """Same formula as tools/product/manifest.py, kept local to avoid side effects."""
    cache = build_dir / "CMakeCache.txt"
    header = build_dir / "generated" / "include" / "bharat_config.h"
    if not cache.is_file() and not header.is_file():
        return None
    h = hashlib.sha256()
    if cache.is_file():
        text = cache.read_text(encoding="utf-8", errors="replace")
        entries = sorted(re.findall(r"^([A-Za-z0-9_]+:[A-Z]+=.*)$", text, re.MULTILINE))
        h.update("\n".join(entries).encode("utf-8"))
    h.update(b"\x00")
    if header.is_file():
        h.update(header.read_bytes())
    return h.hexdigest()


def _product_identity_sha256(manifest: Dict[str, Any]) -> str:
    product = manifest.get("product") if isinstance(manifest.get("product"), dict) else {}
    provenance = manifest.get("provenance") if isinstance(manifest.get("provenance"), dict) else {}
    payload = {
        "schema_version": 1,
        "product": product,
        "target_sha256": provenance.get("target_sha256"),
        "pack_sha256": provenance.get("pack_sha256"),
        "configuration_sha256": provenance.get("configuration_sha256"),
        "pack_result_sha256": provenance.get("pack_result_sha256"),
        "included_components": manifest.get("included_components", []),
        "excluded_components": manifest.get("excluded_components", []),
    }
    return _sha256_text(_canonical_json(payload))


# ---------------------------------------------------------------------------
# Inputs and manifest/artifact verification
# ---------------------------------------------------------------------------


def _load_manifest(path: Path) -> Dict[str, Any]:
    data = _read_json(path, "product manifest")
    if not isinstance(data, dict):
        raise InputError("product manifest root must be a JSON object")
    schema_version = data.get("schema_version")
    if schema_version != 1:
        raise InputError(
            f"unsupported product manifest schema_version {schema_version!r}; expected 1"
        )
    if not isinstance(data.get("product"), dict):
        raise InputError("product manifest must contain a 'product' object")
    if not isinstance(data.get("provenance"), dict):
        raise InputError("product manifest must contain a 'provenance' object")
    if not isinstance(data.get("artifacts"), list):
        raise InputError("product manifest must contain an 'artifacts' list")
    product = data["product"]
    for required in ("name", "pack", "board", "architecture", "memory_model"):
        if not isinstance(product.get(required), str) or not product[required].strip():
            raise InputError(f"product manifest product.{required} must be a non-empty string")
    return data


def _verify_manifest_and_artifacts(
    manifest: Dict[str, Any],
    repo_root: Path,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Tuple[List[Dict[str, Any]], Dict[str, Dict[str, Any]], str]:
    checks.append({"id": "manifest_schema", "status": "PASS", "message": "product manifest schema_version == 1"})

    expected_identity = manifest.get("product_identity_sha256")
    computed_identity = _product_identity_sha256(manifest)
    identity_matches = isinstance(expected_identity, str) and expected_identity == computed_identity
    if not identity_matches:
        _append_unique(
            conflicts,
            {
                "code": "PRODUCT_IDENTITY_MISMATCH",
                "message": (
                    f"manifest product_identity_sha256 {expected_identity!r} does not match "
                    f"recomputed identity {computed_identity}"
                ),
            },
        )
        checks.append({"id": "product_identity", "status": "FAIL", "message": "product identity mismatch"})
    else:
        checks.append({"id": "product_identity", "status": "PASS", "message": "product identity verified"})

    artifact_records: List[Dict[str, Any]] = []
    artifact_by_path: Dict[str, Dict[str, Any]] = {}
    seen_paths: Set[str] = set()
    for index, raw_artifact in enumerate(manifest.get("artifacts", [])):
        if not isinstance(raw_artifact, dict):
            _append_unique(
                conflicts,
                {
                    "code": "ARTIFACT_RECORD_INVALID",
                    "message": f"manifest artifacts[{index}] is not an object",
                },
            )
            continue
        kind = raw_artifact.get("kind")
        kind = kind if isinstance(kind, str) and kind.strip() else "artifact"
        raw_path = raw_artifact.get("path")
        try:
            resolved, rel = _resolve_repo_path(raw_path, repo_root, f"artifacts[{index}].path")
        except PathSafetyError as exc:
            _append_unique(
                conflicts,
                {"code": "UNSAFE_PATH", "message": str(exc)},
            )
            artifact_records.append(
                {
                    "path": raw_path if isinstance(raw_path, str) else "",
                    "kind": kind,
                    "exists": False,
                    "verified": False,
                    "status": "UNSAFE_PATH",
                    "expected_sha256": raw_artifact.get("sha256"),
                    "actual_sha256": None,
                    "size_bytes": raw_artifact.get("size_bytes"),
                    "actual_size_bytes": None,
                    "error": str(exc),
                }
            )
            continue
        if rel in seen_paths:
            _append_unique(
                conflicts,
                {
                    "code": "DUPLICATE_ARTIFACT_RECORD",
                    "message": f"manifest declares artifact path more than once: '{rel}'",
                },
            )
            continue
        seen_paths.add(rel)

        expected_sha = raw_artifact.get("sha256")
        expected_size = raw_artifact.get("size_bytes")
        exists = resolved.is_file()
        actual_sha: Optional[str] = None
        actual_size: Optional[int] = None
        status = "VERIFIED"
        errors: List[str] = []

        if exists:
            try:
                actual_sha = _sha256_file(resolved)
                actual_size = resolved.stat().st_size
            except OSError as exc:
                exists = False
                errors.append(f"cannot read artifact: {exc}")
        if not exists:
            status = "MISSING"
            errors.append(f"artifact file is missing: '{rel}'")
            _append_unique(
                conflicts,
                {"code": "ARTIFACT_MISSING", "message": f"declared product artifact is missing: '{rel}'"},
            )
        if not isinstance(expected_sha, str) or not _SHA256_RE.fullmatch(expected_sha.lower()):
            errors.append("manifest artifact sha256 is missing or not a valid SHA-256 digest")
            _append_unique(
                conflicts,
                {
                    "code": "ARTIFACT_CHECKSUM_MISSING",
                    "message": f"artifact '{rel}' has no valid expected SHA-256 in the manifest",
                },
            )
            if status == "VERIFIED":
                status = "CHECKSUM_INVALID"
        elif exists and actual_sha is not None and actual_sha.lower() != expected_sha.lower():
            errors.append(f"expected SHA-256 {expected_sha}, actual SHA-256 {actual_sha}")
            _append_unique(
                conflicts,
                {
                    "code": "ARTIFACT_CHECKSUM_MISMATCH",
                    "message": f"artifact '{rel}' SHA-256 mismatch: expected {expected_sha}, actual {actual_sha}",
                },
            )
            status = "CHECKSUM_MISMATCH"
        if expected_size is not None:
            if not isinstance(expected_size, int) or isinstance(expected_size, bool) or expected_size < 0:
                errors.append("manifest artifact size_bytes is not a non-negative integer")
                _append_unique(
                    conflicts,
                    {
                        "code": "ARTIFACT_SIZE_INVALID",
                        "message": f"artifact '{rel}' has invalid size_bytes in the manifest",
                    },
                )
                if status == "VERIFIED":
                    status = "SIZE_INVALID"
            elif exists and actual_size is not None and actual_size != expected_size:
                errors.append(f"expected size {expected_size} bytes, actual size {actual_size} bytes")
                _append_unique(
                    conflicts,
                    {
                        "code": "ARTIFACT_SIZE_MISMATCH",
                        "message": (
                            f"artifact '{rel}' size mismatch: expected {expected_size}, actual {actual_size}"
                        ),
                    },
                )
                status = "SIZE_MISMATCH"

        verified = status == "VERIFIED" and exists and actual_sha is not None and not errors
        record = {
            "path": rel,
            "kind": kind,
            "exists": exists,
            "verified": verified,
            "status": status,
            "expected_sha256": expected_sha,
            "actual_sha256": actual_sha,
            "size_bytes": expected_size,
            "actual_size_bytes": actual_size,
            "errors": sorted(errors),
            "metadata": raw_artifact.get("metadata") if isinstance(raw_artifact.get("metadata"), dict) else {},
        }
        artifact_records.append(record)
        artifact_by_path[rel] = record

    artifact_records.sort(key=lambda item: (item.get("path") or "", item.get("kind") or ""))
    verified_count = sum(1 for a in artifact_records if a.get("verified"))
    artifact_verification = "PASS" if artifact_records and verified_count == len(artifact_records) else "FAIL"
    checks.append(
        {
            "id": "artifact_checksums",
            "status": "PASS" if artifact_verification == "PASS" else "FAIL",
            "message": f"{verified_count}/{len(artifact_records)} product artifacts verified",
        }
    )
    if not artifact_records:
        _append_unique(
            missing_evidence,
            {"code": "PRODUCT_ARTIFACTS_MISSING", "message": "product manifest declares no artifacts"},
        )
    return artifact_records, artifact_by_path, artifact_verification


def _check_metadata_hashes(
    manifest: Dict[str, Any],
    repo_root: Path,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Dict[str, Any]:
    product = manifest["product"]
    provenance = manifest["provenance"]
    result: Dict[str, Any] = {}

    # Target YAML hash.
    target_result: Dict[str, Any] = {"path": None, "expected": provenance.get("target_sha256"), "actual": None, "state": "NOT_AVAILABLE"}
    target_raw = product.get("target_yaml")
    if isinstance(target_raw, str) and target_raw.strip():
        try:
            target_path, target_rel = _resolve_repo_path(target_raw, repo_root, "product.target_yaml")
            target_result["path"] = target_rel
            if target_path.is_file():
                target_result["actual"] = _sha256_file(target_path)
                expected = provenance.get("target_sha256")
                if not isinstance(expected, str) or not expected:
                    target_result["state"] = "MISSING_EXPECTED_HASH"
                    _append_unique(
                        missing_evidence,
                        {
                            "code": "TARGET_METADATA_HASH_MISSING",
                            "message": f"target metadata '{target_rel}' exists but provenance.target_sha256 is missing",
                        },
                    )
                elif str(expected).lower() == str(target_result["actual"]).lower():
                    target_result["state"] = "MATCH"
                else:
                    target_result["state"] = "MISMATCH"
                    _append_unique(
                        conflicts,
                        {
                            "code": "TARGET_METADATA_MISMATCH",
                            "message": (
                                f"target metadata '{target_rel}' SHA-256 mismatch: expected {expected}, "
                                f"actual {target_result['actual']}"
                            ),
                        },
                    )
            else:
                target_result["state"] = "FILE_MISSING"
                _append_unique(
                    missing_evidence,
                    {
                        "code": "TARGET_METADATA_MISSING",
                        "message": f"target metadata file is missing: '{target_rel}'",
                    },
                )
        except PathSafetyError as exc:
            target_result["state"] = "UNSAFE_PATH"
            _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
    else:
        target_result["state"] = "NOT_DECLARED"
        _append_unique(
            missing_evidence,
            {"code": "TARGET_METADATA_MISSING", "message": "product manifest does not declare product.target_yaml"},
        )
    result["target_metadata"] = target_result
    checks.append(
        {
            "id": "target_metadata",
            "status": "PASS" if target_result["state"] == "MATCH" else "FAIL",
            "message": f"target metadata hash state: {target_result['state']}",
        }
    )

    # Pack YAML hash.  Pack may be an ID (delivery/packs/<id>.yaml) or a repo path.
    pack_result: Dict[str, Any] = {"path": None, "expected": provenance.get("pack_sha256"), "actual": None, "state": "NOT_AVAILABLE"}
    pack_raw = product.get("pack")
    pack_candidates: List[Tuple[str, Any]] = []
    if isinstance(pack_raw, str) and pack_raw.strip():
        cleaned = pack_raw.strip().removesuffix(".yaml")
        pack_candidates.append((pack_raw, None))
        pack_candidates.append((f"delivery/packs/{cleaned}.yaml", None))
        pack_candidates.append((f"delivery/packs/{cleaned}", None))
    pack_path: Optional[Path] = None
    pack_rel: Optional[str] = None
    for candidate_raw, _ in pack_candidates:
        try:
            candidate_path, candidate_rel = _resolve_repo_path(candidate_raw, repo_root, "product.pack")
        except PathSafetyError:
            continue
        if candidate_path.is_file():
            pack_path, pack_rel = candidate_path, candidate_rel
            break
    if pack_path is not None and pack_rel is not None:
        pack_result["path"] = pack_rel
        pack_result["actual"] = _sha256_file(pack_path)
        expected = provenance.get("pack_sha256")
        if not isinstance(expected, str) or not expected:
            pack_result["state"] = "MISSING_EXPECTED_HASH"
            _append_unique(
                missing_evidence,
                {
                    "code": "PACK_METADATA_HASH_MISSING",
                    "message": f"pack metadata '{pack_rel}' exists but provenance.pack_sha256 is missing",
                },
            )
        elif str(expected).lower() == str(pack_result["actual"]).lower():
            pack_result["state"] = "MATCH"
        else:
            pack_result["state"] = "MISMATCH"
            _append_unique(
                conflicts,
                {
                    "code": "PACK_METADATA_MISMATCH",
                    "message": (
                        f"pack metadata '{pack_rel}' SHA-256 mismatch: expected {expected}, "
                        f"actual {pack_result['actual']}"
                    ),
                },
            )
    else:
        pack_result["state"] = "FILE_MISSING"
        _append_unique(
            missing_evidence,
            {
                "code": "PACK_METADATA_MISSING",
                "message": f"pack metadata file for product.pack {pack_raw!r} is missing",
            },
        )
    result["pack_metadata"] = pack_result
    checks.append(
        {
            "id": "pack_metadata",
            "status": "PASS" if pack_result["state"] == "MATCH" else "FAIL",
            "message": f"pack metadata hash state: {pack_result['state']}",
        }
    )
    return result


# ---------------------------------------------------------------------------
# Source revision, configuration, and standard build evidence consistency
# ---------------------------------------------------------------------------


def _check_revision_and_dirty(
    manifest: Dict[str, Any],
    repo_root: Path,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Dict[str, Any]:
    provenance = manifest["provenance"]
    expected_commit = provenance.get("commit")
    dirty_tree = provenance.get("dirty_tree")
    current_commit, current_dirty = _git_state(repo_root)
    state = "NOT_AVAILABLE_NO_GIT_REPOSITORY"
    if not isinstance(expected_commit, str) or not expected_commit.strip() or expected_commit == "unknown":
        state = "MANIFEST_REVISION_MISSING"
        _append_unique(
            missing_evidence,
            {
                "code": "SOURCE_REVISION_MISSING",
                "message": "product manifest provenance.commit is missing or 'unknown'",
            },
        )
    elif current_commit is not None:
        if expected_commit == current_commit:
            state = "MATCH"
        else:
            state = "MISMATCH"
            _append_unique(
                conflicts,
                {
                    "code": "SOURCE_REVISION_MISMATCH",
                    "message": (
                        f"product manifest commit {expected_commit} does not match current repository "
                        f"HEAD {current_commit}"
                    ),
                },
            )
    checks.append(
        {
            "id": "source_revision",
            "status": "PASS" if state in ("MATCH", "NOT_AVAILABLE_NO_GIT_REPOSITORY") else "FAIL",
            "message": (
                f"manifest commit {expected_commit!r}; current repo HEAD {current_commit!r}; state {state}"
            ),
        }
    )

    dirty_state = "UNKNOWN"
    if dirty_tree is True:
        dirty_state = "DIRTY"
        _append_unique(
            warnings,
            {
                "code": "DIRTY_TREE",
                "message": (
                    "product manifest records a dirty source tree; build artifacts cannot be tied "
                    "to a clean source revision"
                ),
            },
        )
    elif dirty_tree is False:
        dirty_state = "CLEAN"
    else:
        _append_unique(
            missing_evidence,
            {
                "code": "DIRTY_TREE_STATUS_MISSING",
                "message": "product manifest provenance.dirty_tree is missing or not boolean",
            },
        )
    checks.append(
        {
            "id": "dirty_tree",
            "status": "PASS" if dirty_state == "CLEAN" else "FAIL",
            "message": f"manifest dirty_tree state: {dirty_state}",
        }
    )
    return {
        "manifest_commit": expected_commit,
        "current_repository_head": current_commit,
        "current_worktree_dirty": current_dirty,
        "revision_state": state,
        "dirty_tree": dirty_tree,
        "dirty_tree_state": dirty_state,
    }


def _check_configuration(
    manifest: Dict[str, Any],
    repo_root: Path,
    supplemental: Dict[str, Any],
    build_dir: Optional[Path],
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Dict[str, Any]:
    expected = manifest["provenance"].get("configuration_sha256")
    computed = _compute_configuration_sha256(build_dir) if build_dir is not None else None
    supplemental_sha = supplemental.get("configuration_sha256")
    result = {
        "expected_sha256": expected,
        "computed_from_build_dir_sha256": computed,
        "build_dir": _display_path(build_dir, repo_root) if build_dir is not None else None,
        "state": "NOT_AVAILABLE",
    }
    if not isinstance(expected, str) or not expected:
        result["state"] = "MANIFEST_FINGERPRINT_MISSING"
        _append_unique(
            missing_evidence,
            {
                "code": "CONFIGURATION_FINGERPRINT_MISSING",
                "message": "product manifest provenance.configuration_sha256 is missing",
            },
        )
    elif supplemental_sha is not None and str(supplemental_sha).lower() != str(expected).lower():
        result["state"] = "MISMATCH"
        _append_unique(
            conflicts,
            {
                "code": "BUILD_CONFIGURATION_MISMATCH",
                "message": (
                    f"supplemental evidence configuration_sha256 {supplemental_sha} does not match "
                    f"manifest configuration_sha256 {expected}"
                ),
            },
        )
    elif computed is not None:
        result["state"] = "MATCH" if computed.lower() == str(expected).lower() else "MISMATCH"
        if result["state"] == "MISMATCH":
            _append_unique(
                conflicts,
                {
                    "code": "BUILD_CONFIGURATION_MISMATCH",
                    "message": (
                        f"build directory configuration fingerprint {computed} does not match "
                        f"manifest configuration_sha256 {expected}"
                    ),
                },
            )
    else:
        result["state"] = "NOT_AVAILABLE"
        _append_unique(
            missing_evidence,
            {
                "code": "CONFIGURATION_NOT_VERIFIABLE",
                "message": (
                    "no CMakeCache.txt or generated/include/bharat_config.h was found in the "
                    "declared build directory; configuration fingerprint could not be recomputed"
                ),
            },
        )
    checks.append(
        {
            "id": "configuration_fingerprint",
            "status": "PASS" if result["state"] == "MATCH" else "FAIL",
            "message": f"configuration fingerprint state: {result['state']}",
        }
    )
    return result


def _optional_json_from_source(
    path: Optional[Path],
    label: str,
    source: str,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Tuple[Optional[Path], Optional[Any]]:
    if path is None:
        return None, None
    if not path.is_file():
        _append_unique(
            missing_evidence,
            {"code": f"{label.upper()}_MISSING", "message": f"{label} file is missing: '{path.name}'"},
        )
        checks.append({"id": label, "status": "FAIL", "message": f"missing ({source})"})
        return path, None
    try:
        data = _read_json(path, label)
    except InputError as exc:
        _append_unique(
            conflicts,
            {"code": f"{label.upper()}_INVALID", "message": str(exc)},
        )
        checks.append({"id": label, "status": "FAIL", "message": f"invalid JSON ({source})"})
        return path, None
    if not isinstance(data, dict):
        _append_unique(
            conflicts,
            {"code": f"{label.upper()}_INVALID", "message": f"{label} root must be a JSON object"},
        )
        checks.append({"id": label, "status": "FAIL", "message": f"root not object ({source})"})
        return path, None
    checks.append({"id": label, "status": "PASS", "message": f"loaded from {source}"})
    return path, data


def _check_standard_build_evidence(
    manifest: Dict[str, Any],
    repo_root: Path,
    build_manifest_path: Optional[Path],
    build_manifest: Optional[Dict[str, Any]],
    run_manifest_path: Optional[Path],
    run_manifest: Optional[Dict[str, Any]],
    pack_report_path: Optional[Path],
    pack_report: Optional[Dict[str, Any]],
    footprint_report_path: Optional[Path],
    footprint_report: Optional[Dict[str, Any]],
    artifact_by_path: Dict[str, Dict[str, Any]],
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Dict[str, Any]:
    product = manifest["product"]
    provenance = manifest["provenance"]
    result: Dict[str, Any] = {
        "build_manifest": {"path": _display_path(build_manifest_path, repo_root) if build_manifest_path else None},
        "run_manifest": {"path": _display_path(run_manifest_path, repo_root) if run_manifest_path else None},
        "pack_report": {"path": _display_path(pack_report_path, repo_root) if pack_report_path else None},
        "footprint_report": {"path": _display_path(footprint_report_path, repo_root) if footprint_report_path else None},
    }

    def _resolve_reported_artifact(raw: Any, label: str) -> Optional[str]:
        if not isinstance(raw, str) or not raw.strip():
            return None
        try:
            _, rel = _resolve_repo_path(raw, repo_root, label)
        except PathSafetyError as exc:
            _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
            return None
        return rel

    # Build manifest.
    if isinstance(build_manifest, dict):
        bm_target = build_manifest.get("target_name")
        if isinstance(bm_target, str) and bm_target and product.get("target_name") and bm_target != product.get("target_name"):
            _append_unique(
                conflicts,
                {
                    "code": "BUILD_MANIFEST_TARGET_MISMATCH",
                    "message": (
                        f"build manifest target_name {bm_target!r} does not match product target_name "
                        f"{product.get('target_name')!r}"
                    ),
                },
            )
        bm_artifacts = build_manifest.get("artifacts")
        if isinstance(bm_artifacts, list):
            bm_paths: List[str] = []
            for idx, item in enumerate(bm_artifacts):
                if isinstance(item, str):
                    raw_path, raw_kind = item, None
                elif isinstance(item, dict):
                    raw_path, raw_kind = item.get("path"), item.get("kind")
                else:
                    _append_unique(
                        conflicts,
                        {
                            "code": "BUILD_MANIFEST_ARTIFACT_INVALID",
                            "message": f"build manifest artifacts[{idx}] is not a string or object",
                        },
                    )
                    continue
                rel = _resolve_reported_artifact(raw_path, f"build_manifest.artifacts[{idx}]")
                if rel is None:
                    continue
                bm_paths.append(rel)
                if rel not in artifact_by_path:
                    _append_unique(
                        conflicts,
                        {
                            "code": "BUILD_MANIFEST_ARTIFACT_NOT_IN_PRODUCT_MANIFEST",
                            "message": (
                                f"build manifest artifact '{rel}' is not declared in product manifest artifacts"
                            ),
                        },
                    )
                elif isinstance(raw_kind, str) and raw_kind and artifact_by_path[rel].get("kind") != raw_kind:
                    _append_unique(
                        conflicts,
                        {
                            "code": "BUILD_MANIFEST_ARTIFACT_KIND_MISMATCH",
                            "message": (
                                f"build manifest artifact '{rel}' kind {raw_kind!r} does not match "
                                f"product manifest kind {artifact_by_path[rel].get('kind')!r}"
                            ),
                        },
                    )
            result["build_manifest"]["artifacts"] = sorted(set(bm_paths))
        bm_build_dir = build_manifest.get("build_dir")
        if isinstance(bm_build_dir, str) and bm_build_dir.strip():
            try:
                _, bm_dir_rel = _resolve_repo_path(bm_build_dir, repo_root, "build_manifest.build_dir")
                declared_build_dir = manifest.get("execution", {}).get("build_dir") if isinstance(manifest.get("execution"), dict) else None
                if isinstance(declared_build_dir, str) and declared_build_dir.strip():
                    try:
                        _, declared_rel = _resolve_repo_path(declared_build_dir, repo_root, "execution.build_dir")
                        if bm_dir_rel != declared_rel:
                            _append_unique(
                                conflicts,
                                {
                                    "code": "BUILD_MANIFEST_BUILD_DIR_MISMATCH",
                                    "message": (
                                        f"build manifest build_dir '{bm_dir_rel}' does not match "
                                        f"manifest execution.build_dir '{declared_rel}'"
                                    ),
                                },
                            )
                    except PathSafetyError:
                        pass
            except PathSafetyError as exc:
                _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})

    # Run manifest.
    if isinstance(run_manifest, dict):
        rm_target = run_manifest.get("target_name")
        if isinstance(rm_target, str) and rm_target and product.get("target_name") and rm_target != product.get("target_name"):
            _append_unique(
                conflicts,
                {
                    "code": "RUN_MANIFEST_TARGET_MISMATCH",
                    "message": (
                        f"run manifest target_name {rm_target!r} does not match product target_name "
                        f"{product.get('target_name')!r}"
                    ),
                },
            )
        rm_arch = run_manifest.get("arch")
        if isinstance(rm_arch, str) and rm_arch and product.get("architecture") and rm_arch != product.get("architecture"):
            _append_unique(
                conflicts,
                {
                    "code": "RUN_MANIFEST_ARCH_MISMATCH",
                    "message": (
                        f"run manifest arch {rm_arch!r} does not match product architecture "
                        f"{product.get('architecture')!r}"
                    ),
                },
            )
        rm_board = run_manifest.get("board")
        if isinstance(rm_board, str) and rm_board and product.get("board") and rm_board != product.get("board"):
            _append_unique(
                conflicts,
                {
                    "code": "RUN_MANIFEST_BOARD_MISMATCH",
                    "message": (
                        f"run manifest board {rm_board!r} does not match product board {product.get('board')!r}"
                    ),
                },
            )
        rm_artifacts = run_manifest.get("artifacts")
        if isinstance(rm_artifacts, dict):
            for key in sorted(rm_artifacts):
                val = rm_artifacts[key]
                if not isinstance(val, str) or not val.strip():
                    continue
                if key in ("root_module_name", "module_name"):
                    continue
                rel = _resolve_reported_artifact(val, f"run_manifest.artifacts.{key}")
                if rel is not None and rel not in artifact_by_path:
                    _append_unique(
                        conflicts,
                        {
                            "code": "RUN_MANIFEST_ARTIFACT_NOT_IN_PRODUCT_MANIFEST",
                            "message": (
                                f"run manifest artifact '{key}' -> '{rel}' is not declared in product manifest artifacts"
                            ),
                        },
                    )

    # Pack report.
    if isinstance(pack_report, dict):
        pr_target = pack_report.get("target")
        if isinstance(pr_target, str) and pr_target and product.get("target_name") and pr_target != product.get("target_name"):
            _append_unique(
                conflicts,
                {
                    "code": "PACK_REPORT_TARGET_MISMATCH",
                    "message": (
                        f"pack report target {pr_target!r} does not match product target_name "
                        f"{product.get('target_name')!r}"
                    ),
                },
            )
        pr_pack = pack_report.get("pack")
        if isinstance(pr_pack, str) and pr_pack and product.get("pack") and pr_pack != product.get("pack"):
            _append_unique(
                conflicts,
                {
                    "code": "PACK_REPORT_PACK_MISMATCH",
                    "message": (
                        f"pack report pack {pr_pack!r} does not match product pack {product.get('pack')!r}"
                    ),
                },
            )
        machine = pack_report.get("machine") if isinstance(pack_report.get("machine"), dict) else {}
        if isinstance(machine.get("arch"), str) and product.get("architecture") and machine["arch"] != product.get("architecture"):
            _append_unique(
                conflicts,
                {
                    "code": "PACK_REPORT_ARCH_MISMATCH",
                    "message": (
                        f"pack report arch {machine['arch']!r} does not match product architecture "
                        f"{product.get('architecture')!r}"
                    ),
                },
            )
        if isinstance(machine.get("board"), str) and product.get("board") and machine["board"] != product.get("board"):
            _append_unique(
                conflicts,
                {
                    "code": "PACK_REPORT_BOARD_MISMATCH",
                    "message": (
                        f"pack report board {machine['board']!r} does not match product board {product.get('board')!r}"
                    ),
                },
            )
        pr_hash = pack_report.get("pack_result_sha256")
        expected_pr_hash = provenance.get("pack_result_sha256")
        if isinstance(pr_hash, str) and isinstance(expected_pr_hash, str) and pr_hash != expected_pr_hash:
            _append_unique(
                conflicts,
                {
                    "code": "PACK_RESULT_HASH_MISMATCH",
                    "message": (
                        f"pack report pack_result_sha256 {pr_hash} does not match manifest "
                        f"pack_result_sha256 {expected_pr_hash}"
                    ),
                },
            )
        problems = pack_report.get("problems")
        if isinstance(problems, list) and problems:
            _append_unique(
                conflicts,
                {
                    "code": "PACK_REPORT_PROBLEMS",
                    "message": "pack report contains packaging problems: " + "; ".join(str(p) for p in problems[:5]),
                },
            )
        sim_status = pack_report.get("simulation_status")
        if isinstance(sim_status, str):
            result["pack_report"]["simulation_status"] = sim_status

    # Footprint report (optional; if present must be consistent).
    if isinstance(footprint_report, dict):
        fp_target = footprint_report.get("target") or footprint_report.get("target_name")
        if isinstance(fp_target, str) and fp_target and product.get("target_name") and fp_target != product.get("target_name"):
            _append_unique(
                conflicts,
                {
                    "code": "FOOTPRINT_REPORT_TARGET_MISMATCH",
                    "message": (
                        f"footprint report target {fp_target!r} does not match product target_name "
                        f"{product.get('target_name')!r}"
                    ),
                },
            )
        fp_arch = footprint_report.get("arch")
        if isinstance(fp_arch, str) and fp_arch and product.get("architecture") and fp_arch != product.get("architecture"):
            _append_unique(
                conflicts,
                {
                    "code": "FOOTPRINT_REPORT_ARCH_MISMATCH",
                    "message": (
                        f"footprint report arch {fp_arch!r} does not match product architecture "
                        f"{product.get('architecture')!r}"
                    ),
                },
            )
    return result


# ---------------------------------------------------------------------------
# Compile commands, linker maps, archive members, supplemental evidence
# ---------------------------------------------------------------------------


def _safe_relative_label(raw: Any) -> Optional[str]:
    if not isinstance(raw, str) or not raw.strip():
        return None
    norm = raw.strip().replace("\\", "/")
    if norm.startswith("/") or norm.startswith("//") or re.match(r"^[A-Za-z]:", norm):
        return None
    parts = [p for p in norm.split("/") if p not in ("", ".")]
    if not parts or any(p == ".." for p in parts):
        return None
    return PurePosixPath(*parts).as_posix()


class _SourceIndex:
    """Maps linker-map object/archive-member tokens to repository source files."""

    def __init__(self, commands: List[Dict[str, Any]], repo_root: Path):
        self.repo_root = repo_root.resolve()
        self.by_output: Dict[str, str] = {}
        self.by_member: Dict[Tuple[str, str], str] = {}
        self.unresolved_commands: List[Dict[str, Any]] = []
        self.parsed_commands: List[Dict[str, Any]] = []
        for entry in commands:
            if not isinstance(entry, dict):
                continue
            source_rel, target_library, output = self._command_index(entry)
            if source_rel is None:
                self.unresolved_commands.append(
                    {
                        "file": entry.get("file"),
                        "output": entry.get("output"),
                        "directory": entry.get("directory"),
                    }
                )
                continue
            record = {
                "source": source_rel,
                "output": output,
                "target_library": target_library,
            }
            self.parsed_commands.append(record)
            if output:
                for key in self._output_keys(output):
                    self.by_output[key] = source_rel
                if target_library:
                    self.by_member[(target_library, Path(output.replace("\\", "/")).name)] = source_rel

    def _command_index(self, entry: Dict[str, Any]) -> Tuple[Optional[str], Optional[str], str]:
        raw_file = entry.get("file")
        raw_output = entry.get("output")
        output = raw_output if isinstance(raw_output, str) else ""
        directory_raw = entry.get("directory")
        directory = Path(directory_raw) if isinstance(directory_raw, str) and directory_raw else self.repo_root
        if not directory.is_absolute():
            directory = (self.repo_root / directory).resolve(strict=False)
        if not isinstance(raw_file, str) or not raw_file.strip():
            return None, None, output
        file_path = Path(raw_file)
        if not file_path.is_absolute():
            file_path = (directory / file_path).resolve(strict=False)
        else:
            file_path = file_path.resolve(strict=False)
        try:
            source_rel = file_path.relative_to(self.repo_root).as_posix()
        except ValueError:
            return None, None, output
        library = None
        match = re.search(r"CMakeFiles/([^/]+)\.dir/", output.replace("\\", "/"))
        if match:
            library = match.group(1)
        return source_rel, library, output.replace("\\", "/")

    def _output_keys(self, output: str) -> Set[str]:
        keys = {output}
        if not output:
            return keys
        try:
            abs_path = Path(output)
            if not abs_path.is_absolute():
                # Outputs are normally absolute or repo-relative inside the build dir.
                abs_path = (self.repo_root / abs_path).resolve(strict=False)
            else:
                abs_path = abs_path.resolve(strict=False)
            keys.add(abs_path.as_posix())
            try:
                keys.add(abs_path.relative_to(self.repo_root).as_posix())
            except ValueError:
                pass
        except OSError:
            pass
        marker = output.find("CMakeFiles/")
        if marker >= 0:
            keys.add(output[marker:])
        return keys

    def find(self, library: str, member: str, output: str) -> Optional[str]:
        if output:
            for key in self._output_keys(output):
                if key in self.by_output:
                    return self.by_output[key]
            marker = output.replace("\\", "/").find("CMakeFiles/")
            if marker >= 0 and output[marker:] in self.by_output:
                return self.by_output[output[marker:]]
        if library:
            member_name = Path(member.replace("\\", "/")).name
            found = self.by_member.get((library, member_name))
            if found:
                return found
        return None


def _load_compile_commands(
    path: Optional[Path],
    label_source: str,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> Tuple[Optional[Dict[str, Any]], List[Dict[str, Any]]]:
    if path is None:
        _append_unique(
            missing_evidence,
            {
                "code": "COMPILE_COMMANDS_MISSING",
                "message": "no compile_commands.json input was supplied or discovered",
            },
        )
        checks.append({"id": "compile_commands", "status": "FAIL", "message": "missing"})
        return None, []
    if not path.is_file():
        _append_unique(
            missing_evidence,
            {
                "code": "COMPILE_COMMANDS_MISSING",
                "message": f"compile commands file is missing: '{path.name}' ({label_source})",
            },
        )
        checks.append({"id": "compile_commands", "status": "FAIL", "message": f"missing ({label_source})"})
        return None, []
    try:
        raw = _read_json(path, "compile commands")
    except InputError as exc:
        _append_unique(
            conflicts,
            {"code": "COMPILE_COMMANDS_INVALID", "message": str(exc)},
        )
        checks.append({"id": "compile_commands", "status": "FAIL", "message": "invalid JSON"})
        return None, []
    if not isinstance(raw, list):
        _append_unique(
            conflicts,
            {
                "code": "COMPILE_COMMANDS_INVALID",
                "message": "compile commands JSON root must be an array",
            },
        )
        checks.append({"id": "compile_commands", "status": "FAIL", "message": "root not array"})
        return None, []
    commands = [entry for entry in raw if isinstance(entry, dict)]
    if len(commands) != len(raw):
        _append_unique(
            conflicts,
            {
                "code": "COMPILE_COMMANDS_INVALID",
                "message": "compile commands array contains non-object entries",
            },
        )
    meta = {
        "path": path.as_posix(),
        "entry_count": len(commands),
        "sha256": _sha256_file(path) if path.is_file() else None,
    }
    checks.append(
        {
            "id": "compile_commands",
            "status": "PASS" if len(commands) == len(raw) else "FAIL",
            "message": f"{len(commands)} compile command(s) loaded ({label_source})",
        }
    )
    return meta, commands


def _normalize_archive_member_mappings(
    supplemental: Dict[str, Any],
    repo_root: Path,
    components: List[Dict[str, Any]],
    artifact_by_path: Dict[str, Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    unresolved_evidence: List[Dict[str, Any]],
    lookup_component,
) -> Tuple[Dict[Tuple[str, str], Dict[str, Any]], List[Dict[str, Any]], List[Dict[str, Any]]]:
    """Return explicit member->component mappings, archive link evidence, compiled entries.

    Supplemental shape (optional):
      "archive_members": [
        {"archive": "libfoo.a", "artifact": "<final artifact path or archive path>",
         "members": [{"member": "foo.o", "component": "third_party/foo", "sources": [...]}]}
      ]
    """
    member_map: Dict[Tuple[str, str], Dict[str, Any]] = {}
    direct_link: List[Dict[str, Any]] = []
    direct_compiled: List[Dict[str, Any]] = []
    entries = supplemental.get("archive_members")
    if entries is None:
        return member_map, direct_link, direct_compiled
    if not isinstance(entries, list):
        _append_unique(
            conflicts,
            {"code": "EVIDENCE_INVALID", "message": "supplemental archive_members must be a list"},
        )
        return member_map, direct_link, direct_compiled

    for idx, entry in enumerate(entries):
        if not isinstance(entry, dict):
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": f"archive_members[{idx}] must be an object"},
            )
            continue
        archive_raw = entry.get("archive")
        archive_name = None
        if isinstance(archive_raw, str) and archive_raw.strip():
            archive_name = Path(archive_raw.replace("\\", "/")).name
        artifact_rel = None
        if entry.get("artifact") is not None:
            try:
                _, artifact_rel = _resolve_repo_path(entry.get("artifact"), repo_root, f"archive_members[{idx}].artifact")
                if artifact_rel not in artifact_by_path:
                    _append_unique(
                        conflicts,
                        {
                            "code": "EVIDENCE_ARTIFACT_NOT_DECLARED",
                            "message": (
                                f"archive_members[{idx}] references artifact '{artifact_rel}' not declared in product manifest"
                            ),
                        },
                    )
            except PathSafetyError as exc:
                _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
                artifact_rel = None

        members_raw = entry.get("members")
        if isinstance(members_raw, dict):
            member_items = [{"member": k, "component": v} for k, v in members_raw.items()]
        elif isinstance(members_raw, list):
            member_items = members_raw
        elif members_raw is None:
            member_items = [{}]
        else:
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": f"archive_members[{idx}].members must be a list or object"},
            )
            continue

        for midx, member_item in enumerate(member_items):
            if isinstance(member_item, str):
                member_item = {"member": member_item}
            if not isinstance(member_item, dict):
                _append_unique(
                    conflicts,
                    {"code": "EVIDENCE_INVALID", "message": f"archive_members[{idx}].members[{midx}] must be an object"},
                )
                continue
            member_name = member_item.get("member")
            if not isinstance(member_name, str) or not member_name.strip():
                member_name = entry.get("member") if isinstance(entry.get("member"), str) else None
            if member_name:
                member_name = Path(member_name.replace("\\", "/")).name
            comp_ref = member_item.get("component", member_item.get("component_path", entry.get("component", entry.get("component_path"))))
            comp = lookup_component(comp_ref)
            if comp is None:
                if comp_ref is not None:
                    unresolved_evidence.append(
                        {
                            "source": f"archive_members[{idx}].members[{midx}]",
                            "reference": comp_ref,
                            "reason": "unknown component reference",
                        }
                    )
                continue
            sources: List[str] = []
            raw_sources = member_item.get("sources", entry.get("sources", []))
            if isinstance(raw_sources, str):
                raw_sources = [raw_sources]
            if isinstance(raw_sources, list):
                for source_raw in raw_sources:
                    source_label = _safe_relative_label(source_raw)
                    if source_label is None:
                        _append_unique(
                            conflicts,
                            {
                                "code": "UNSAFE_PATH",
                                "message": f"archive_members[{idx}] source path is unsafe: {source_raw!r}",
                            },
                        )
                        continue
                    sources.append(source_label)
            if archive_name and member_name:
                stem = archive_name
                if stem.startswith("lib"):
                    stem = stem[3:]
                if stem.endswith(".a"):
                    stem = stem[:-2]
                record = {
                    "component": comp["path"],
                    "sources": sorted(set(sources)),
                    "evidence_type": "archive_member",
                    "archive": archive_name,
                }
                member_map[(stem, member_name)] = record
                member_map[(archive_name, member_name)] = record
            evidence_record = {
                "evidence_type": "archive_member",
                "archive": archive_name,
                "member": member_name,
                "component": comp["path"],
                "sources": sorted(set(sources)),
            }
            if artifact_rel is not None:
                artifact = artifact_by_path.get(artifact_rel)
                if artifact is not None and _is_final_binary_artifact(artifact):
                    direct_link.append({"component": comp["path"], "artifact": artifact_rel, **evidence_record})
                else:
                    direct_compiled.append({"component": comp["path"], "artifact": artifact_rel, **evidence_record})
            elif archive_name and archive_name.endswith(".a"):
                direct_compiled.append({"component": comp["path"], "artifact": None, **evidence_record})
    return member_map, direct_link, direct_compiled


def _is_final_binary_artifact(artifact: Dict[str, Any]) -> bool:
    kind = str(artifact.get("kind") or "").lower()
    path = str(artifact.get("path") or "").lower()
    non_final_markers = (
        "map",
        "manifest",
        "report",
        "archive",
        "static_library",
        "object",
        "source",
        "dtb",
        "service",
        "footprint",
        "build_evidence",
    )
    if any(marker in kind for marker in non_final_markers):
        return False
    if path.endswith((".map", ".json", ".a", ".lib", ".o", ".obj", ".dtb", ".yaml", ".yml", ".txt")):
        return False
    final_markers = (
        "kernel",
        "boot",
        "init_module",
        "firmware",
        "application",
        "_elf",
        "elf",
        "image",
        "kernel_bin",
        "flash",
        "binary",
    )
    if any(marker in kind for marker in final_markers):
        return True
    return path.endswith((".elf", ".bin", ".img", ".fw"))


def _is_map_artifact(artifact: Dict[str, Any]) -> bool:
    kind = str(artifact.get("kind") or "").lower()
    path = str(artifact.get("path") or "").lower()
    return "map" in kind or path.endswith(".map")


def _load_linker_maps(
    manifest: Dict[str, Any],
    build_manifest: Optional[Dict[str, Any]],
    manifest_dir: Path,
    build_dir: Optional[Path],
    repo_root: Path,
    cli_maps: Sequence[str],
    supplemental: Dict[str, Any],
    artifact_by_path: Dict[str, Dict[str, Any]],
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
) -> List[Dict[str, Any]]:
    raw_maps: List[Dict[str, Any]] = []

    def _add_map(entry: Any, source: str, idx: int) -> None:
        if isinstance(entry, str):
            raw_path, artifact_ref = entry, None
        elif isinstance(entry, dict):
            raw_path = entry.get("path")
            artifact_ref = entry.get("artifact")
        else:
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": f"linker_maps[{idx}] from {source} must be a string or object"},
            )
            return
        try:
            path, rel = _resolve_repo_path(raw_path, repo_root, f"linker_maps[{idx}].path")
        except PathSafetyError as exc:
            _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
            return
        raw_maps.append(
            {
                "path": path,
                "rel_path": rel,
                "artifact_ref": artifact_ref,
                "source": source,
                "explicit": source in ("cli", "supplemental"),
            }
        )

    # CLI maps: PATH or ARTIFACT=PATH.
    for idx, raw in enumerate(cli_maps):
        value = raw
        if "=" in raw and not Path(raw).exists():
            left, right = raw.split("=", 1)
            value = {"path": right, "artifact": left}
        _add_map(value, "cli", idx)

    # Supplemental maps.
    supp_maps = supplemental.get("linker_maps")
    if supp_maps is not None:
        if not isinstance(supp_maps, list):
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": "supplemental linker_maps must be a list"},
            )
        else:
            for idx, entry in enumerate(supp_maps):
                _add_map(entry, "supplemental", idx)

    # Declared map artifacts in product manifest.
    for path, artifact in sorted(artifact_by_path.items()):
        if _is_map_artifact(artifact):
            raw_maps.append(
                {
                    "path": (repo_root / path).resolve(strict=False),
                    "rel_path": path,
                    "artifact_ref": artifact.get("metadata", {}).get("artifact") if isinstance(artifact.get("metadata"), dict) else None,
                    "source": "manifest_artifact",
                    "explicit": False,
                }
            )

    # Map artifacts in build manifest.
    if isinstance(build_manifest, dict):
        bm_artifacts = build_manifest.get("artifacts")
        if isinstance(bm_artifacts, list):
            for idx, item in enumerate(bm_artifacts):
                if not isinstance(item, dict):
                    continue
                kind = str(item.get("kind") or "")
                raw_path = item.get("path")
                if "map" not in kind.lower() and not (isinstance(raw_path, str) and raw_path.lower().endswith(".map")):
                    continue
                try:
                    path, rel = _resolve_repo_path(raw_path, repo_root, f"build_manifest.artifacts[{idx}].path")
                    if rel not in artifact_by_path:
                        raw_maps.append(
                            {
                                "path": path,
                                "rel_path": rel,
                                "artifact_ref": item.get("metadata", {}).get("artifact") if isinstance(item.get("metadata"), dict) else None,
                                "source": "build_manifest",
                                "explicit": False,
                            }
                        )
                except PathSafetyError as exc:
                    _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})

    # Discover conventional map files in build directory and beside manifests.
    discovered: List[Tuple[Path, str]] = []
    if build_dir is not None and build_dir.is_dir():
        candidates: List[Path] = []
        for pattern in ("kernel/kernel.map", "kernel.map", "*.map"):
            candidates.extend(sorted(build_dir.glob(pattern)))
        if len(candidates) < 5:
            candidates.extend(sorted(build_dir.glob("**/*.map"))[:50])
        seen_paths: Set[str] = set()
        for candidate in candidates:
            if candidate.is_file():
                key = _display_path(candidate, repo_root)
                if key not in seen_paths:
                    seen_paths.add(key)
                    discovered.append((candidate, key))
    for candidate in sorted(manifest_dir.glob("*.map")):
        if candidate.is_file():
            key = _display_path(candidate, repo_root)
            if key not in {rel for _, rel in discovered}:
                discovered.append((candidate, key))
    for candidate, rel in discovered:
        if any(m["rel_path"] == rel for m in raw_maps):
            continue
        raw_maps.append(
            {
                "path": candidate,
                "rel_path": rel,
                "artifact_ref": None,
                "source": "discovered",
                "explicit": False,
            }
        )

    # Deduplicate by (rel_path, artifact_ref).
    unique_maps: Dict[Tuple[str, str], Dict[str, Any]] = {}
    for item in raw_maps:
        key = (item["rel_path"], str(item.get("artifact_ref") or ""))
        if key not in unique_maps:
            unique_maps[key] = item
    maps = [unique_maps[k] for k in sorted(unique_maps)]

    if not maps:
        _append_unique(
            missing_evidence,
            {
                "code": "LINKER_MAP_MISSING",
                "message": "no linker map evidence was supplied, declared, or discovered",
            },
        )
        checks.append({"id": "linker_maps", "status": "FAIL", "message": "no linker maps found"})
        return []

    resolved_maps: List[Dict[str, Any]] = []
    for idx, item in enumerate(maps):
        path = item["path"]
        rel = item["rel_path"]
        artifact_ref = item.get("artifact_ref")
        if not path.is_file():
            _append_unique(
                missing_evidence,
                {
                    "code": "LINKER_MAP_MISSING",
                    "message": f"linker map file is missing: '{rel}'",
                },
            )
            resolved_maps.append(
                {
                    "path": rel,
                    "artifact": None,
                    "source": item["source"],
                    "exists": False,
                    "text": None,
                    "parse": None,
                }
            )
            continue

        # Resolve the artifact this map describes.
        artifact_rel: Optional[str] = None
        if artifact_ref is not None:
            if isinstance(artifact_ref, str):
                try:
                    _, candidate_rel = _resolve_repo_path(
                        artifact_ref, repo_root, f"linker_maps[{idx}].artifact"
                    )
                    if candidate_rel in artifact_by_path:
                        artifact_rel = candidate_rel
                except PathSafetyError:
                    # Could be an artifact kind rather than a path.
                    pass
                if artifact_rel is None:
                    kind_matches = sorted(
                        p for p, a in artifact_by_path.items() if a.get("kind") == artifact_ref
                    )
                    if len(kind_matches) == 1:
                        artifact_rel = kind_matches[0]
            if artifact_rel is None:
                _append_unique(
                    conflicts,
                    {
                        "code": "EVIDENCE_ARTIFACT_NOT_DECLARED",
                        "message": (
                            f"linker map '{rel}' references artifact {artifact_ref!r} that is not uniquely "
                            "declared in the product manifest"
                        ),
                    },
                )
        if artifact_rel is None:
            map_stem = Path(rel).stem
            candidates = sorted(
                p
                for p, a in artifact_by_path.items()
                if not _is_map_artifact(a) and Path(p).stem == map_stem
            )
            if not candidates:
                # A conventional kernel.map with exactly one kernel_elf artifact.
                kernel_artifacts = sorted(
                    p
                    for p, a in artifact_by_path.items()
                    if "kernel_elf" in str(a.get("kind") or "").lower()
                )
                if len(kernel_artifacts) == 1 and map_stem in ("kernel", "vmlinux", "bharat"):
                    candidates = kernel_artifacts
            if len(candidates) == 1:
                artifact_rel = candidates[0]
            elif len(candidates) > 1:
                _append_unique(
                    warnings,
                    {
                        "code": "LINKER_MAP_ARTIFACT_AMBIGUOUS",
                        "message": f"linker map '{rel}' matches multiple artifacts: {', '.join(candidates)}",
                    },
                )
        if artifact_rel is None:
            _append_unique(
                missing_evidence,
                {
                    "code": "LINKER_MAP_ARTIFACT_UNRESOLVED",
                    "message": f"linker map '{rel}' could not be associated with a declared product artifact",
                },
            )

        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as exc:
            _append_unique(
                conflicts,
                {"code": "LINKER_MAP_INVALID", "message": f"cannot read linker map '{rel}': {exc}"},
            )
            continue
        resolved_maps.append(
            {
                "path": rel,
                "artifact": artifact_rel,
                "source": item["source"],
                "exists": True,
                "sha256": _sha256_file(path),
                "text": text,
                "parse": None,
            }
        )
    checks.append(
        {
            "id": "linker_maps",
            "status": "PASS" if any(m.get("exists") for m in resolved_maps) else "FAIL",
            "message": f"{sum(1 for m in resolved_maps if m.get('exists'))}/{len(resolved_maps)} linker map(s) loaded",
        }
    )
    return resolved_maps


def _parse_linker_map(
    map_info: Dict[str, Any],
    source_index: _SourceIndex,
    explicit_member_map: Dict[Tuple[str, str], Dict[str, Any]],
    components_by_path: Dict[str, Dict[str, Any]],
) -> Dict[str, Any]:
    text = map_info.get("text")
    if not isinstance(text, str):
        return {
            "sources": [],
            "matches": [],
            "archive_members": [],
            "unknown_objects": [],
            "map_sha256": map_info.get("sha256"),
        }
    sources: Set[str] = set()
    matches: List[Dict[str, Any]] = []
    archive_members: List[Dict[str, Any]] = []
    unknown: Set[str] = set()
    seen_tokens: Set[Tuple[str, str, str]] = set()

    def _component_for_source(source: str) -> Optional[str]:
        for path in sorted(components_by_path):
            if source == path or source.startswith(path + "/"):
                return path
        return None

    for library, member, output in _LINKED_OBJECT.findall(text):
        library = library or ""
        member = member or ""
        output = output or ""
        token = (library, member, output)
        if token in seen_tokens:
            continue
        seen_tokens.add(token)
        source = source_index.find(library, member, output)
        component_path: Optional[str] = None
        component_indirect: Optional[str] = None
        if source:
            component_path = _component_for_source(source)
        if component_path is None and library and member:
            member_name = Path(member.replace("\\", "/")).name
            direct = explicit_member_map.get((library, member_name)) or explicit_member_map.get(
                (library, member)
            )
            if direct is not None:
                component_indirect = direct.get("component")
                for explicit_source in direct.get("sources", []):
                    sources.add(explicit_source)
        if component_path is None:
            component_path = component_indirect
        if source:
            # A resolved repository source (including Bharat-OS own code) is
            # attributed evidence and is not an unknown object.
            sources.add(source)
        if component_path is not None:
            if library and member:
                archive_members.append(
                    {
                        "library": library,
                        "member": member,
                        "component": component_path,
                        "source": source,
                        "evidence_type": "archive_member" if library else "object",
                    }
                )
            matches.append(
                {
                    "component": component_path,
                    "source": source,
                    "library": library,
                    "member": member,
                    "output": output,
                }
            )
        elif source is None:
            unknown.add(output or f"lib{library}.a({member})")
    return {
        "sources": sorted(sources),
        "matches": _dedupe_sorted_dicts(matches),
        "archive_members": _dedupe_sorted_dicts(archive_members),
        "unknown_objects": sorted(unknown),
        "map_sha256": map_info.get("sha256"),
    }


# ---------------------------------------------------------------------------
# Component selection and supplemental evidence normalization
# ---------------------------------------------------------------------------


def _lookup_component_factory(components: List[Dict[str, Any]]):
    by_path = {c["path"]: c for c in components}
    by_name: Dict[str, List[Dict[str, Any]]] = {}
    for comp in components:
        name = comp.get("name")
        if isinstance(name, str) and name:
            by_name.setdefault(name.lower(), []).append(comp)
        # Also accept path basename or package slug-style references.
        by_name.setdefault(Path(comp["path"]).name.lower(), []).append(comp)

    def lookup(ref: Any) -> Optional[Dict[str, Any]]:
        if not isinstance(ref, str) or not ref.strip():
            return None
        text = ref.strip().replace("\\", "/")
        if text in by_path:
            return by_path[text]
        candidates = by_name.get(text.lower(), [])
        unique = {c["path"]: c for c in candidates}
        if len(unique) == 1:
            return next(iter(unique.values()))
        # Unique case-insensitive path match.
        path_matches = [c for p, c in by_path.items() if p.lower() == text.lower()]
        if len(path_matches) == 1:
            return path_matches[0]
        return None

    return lookup


def _normalize_selection_status(raw: Any) -> Optional[str]:
    if not isinstance(raw, str):
        return None
    value = raw.strip().upper()
    if value in ("SELECTED", "SELECTED_IN_PRODUCT_PLAN", "PLANNED", "INCLUDED", "ON", "TRUE", "ENABLED"):
        return SELECTED_IN_PRODUCT_PLAN
    if value in ("EXCLUDED", "VERIFIED_EXCLUDED", "NOT_SELECTED", "ABSENT", "OFF", "FALSE", "DISABLED"):
        return VERIFIED_EXCLUDED
    if value in ("UNKNOWN", "UNCERTAIN", "UNSPECIFIED"):
        return UNKNOWN_STATUS
    return None


def _collect_selection_evidence(
    manifest: Dict[str, Any],
    supplemental: Dict[str, Any],
    repo_root: Path,
    components: List[Dict[str, Any]],
    lookup_component,
    conflicts: List[Dict[str, Any]],
    unresolved_evidence: List[Dict[str, Any]],
) -> Dict[str, List[Dict[str, Any]]]:
    result: Dict[str, List[Dict[str, Any]]] = {c["path"]: [] for c in components}

    def add(component_path: str, record: Dict[str, Any]) -> None:
        if component_path in result:
            result[component_path].append(record)

    # Product manifest included/excluded component IDs (pack parts, if any overlap).
    for key, status in (("included_components", SELECTED_IN_PRODUCT_PLAN), ("excluded_components", VERIFIED_EXCLUDED)):
        raw_list = manifest.get(key)
        if not isinstance(raw_list, list):
            continue
        for item in raw_list:
            ref = item.get("id") if isinstance(item, dict) else item
            comp = lookup_component(ref)
            if comp is not None:
                add(
                    comp["path"],
                    {
                        "evidence_type": "product_manifest_component_list",
                        "status": status,
                        "reference": ref,
                        "source": f"product-manifest.{key}",
                    },
                )

    raw_entries = supplemental.get("component_selection", supplemental.get("selection"))
    if raw_entries is None:
        return result
    if isinstance(raw_entries, dict):
        entries = [{"component": k, "status": v} for k, v in raw_entries.items()]
    elif isinstance(raw_entries, list):
        entries = raw_entries
    else:
        _append_unique(
            conflicts,
            {"code": "EVIDENCE_INVALID", "message": "supplemental component_selection must be a list or object"},
        )
        return result
    for idx, entry in enumerate(entries):
        if isinstance(entry, str):
            entry = {"component": entry, "status": "UNKNOWN"}
        if not isinstance(entry, dict):
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": f"component_selection[{idx}] must be an object"},
            )
            continue
        ref = entry.get("component", entry.get("component_path", entry.get("path")))
        comp = lookup_component(ref)
        if comp is None:
            unresolved_evidence.append(
                {
                    "source": f"component_selection[{idx}]",
                    "reference": ref,
                    "reason": "unknown component reference",
                }
            )
            continue
        status = _normalize_selection_status(entry.get("status"))
        if status is None:
            _append_unique(
                conflicts,
                {
                    "code": "EVIDENCE_INVALID",
                    "message": f"component_selection[{idx}] has unsupported status {entry.get('status')!r}",
                },
            )
            continue
        record = {
            "evidence_type": "component_selection",
            "status": status,
            "source": entry.get("evidence") or entry.get("reason") or entry.get("note") or "supplemental component_selection",
        }
        for optional_key in ("switch", "value", "configuration", "target"):
            if optional_key in entry:
                record[optional_key] = entry[optional_key]
        add(comp["path"], record)
    return result


# ---------------------------------------------------------------------------
# Product component classification
# ---------------------------------------------------------------------------


def _classify_components(
    components: List[Dict[str, Any]],
    manifest: Dict[str, Any],
    supplemental: Dict[str, Any],
    repo_root: Path,
    artifact_by_path: Dict[str, Dict[str, Any]],
    artifact_records: List[Dict[str, Any]],
    compile_meta: Optional[Dict[str, Any]],
    compile_commands: List[Dict[str, Any]],
    source_index: Optional[_SourceIndex],
    linker_maps: List[Dict[str, Any]],
    explicit_member_map: Dict[Tuple[str, str], Dict[str, Any]],
    direct_archive_links: List[Dict[str, Any]],
    direct_archive_compiled: List[Dict[str, Any]],
    selection_by_component: Dict[str, List[Dict[str, Any]]],
    build_evidence_complete: bool,
    hard_conflict: bool,
    dirty_tree: bool,
    checks: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    warnings: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
    unresolved_evidence: List[Dict[str, Any]],
) -> Tuple[List[Dict[str, Any]], List[Dict[str, Any]]]:
    components_by_path = {c["path"]: c for c in components}
    lookup_component = _lookup_component_factory(components)
    compiled_evidence: Dict[str, List[Dict[str, Any]]] = {c["path"]: [] for c in components}
    linked_evidence: Dict[str, List[Dict[str, Any]]] = {c["path"]: [] for c in components}
    packaged_evidence: Dict[str, List[Dict[str, Any]]] = {c["path"]: [] for c in components}
    component_conflicts: Dict[str, List[Dict[str, Any]]] = {c["path"]: [] for c in components}

    def _archive_artifact_for_target(library: Optional[str]) -> Optional[str]:
        if not library:
            return None
        matches = []
        for artifact_path, artifact in sorted(artifact_by_path.items()):
            kind = str(artifact.get("kind") or "").lower()
            if not ("archive" in kind or "static_library" in kind or artifact_path.lower().endswith(".a")):
                continue
            stem = Path(artifact_path).stem
            if stem == library or stem == f"lib{library}" or (stem.startswith("lib") and stem[3:] == library):
                matches.append(artifact_path)
        return matches[0] if len(matches) == 1 else None

    # 1. compile_commands.json -> compiled evidence per component.
    if source_index is not None:
        for item in source_index.parsed_commands:
            source = item["source"]
            for comp in components:
                if source == comp["path"] or source.startswith(comp["path"] + "/"):
                    evidence_record = {
                        "evidence_type": "compile_command",
                        "source": source,
                        "output": item.get("output"),
                        "target_library": item.get("target_library"),
                    }
                    archive_artifact = _archive_artifact_for_target(item.get("target_library"))
                    if archive_artifact is not None:
                        evidence_record["artifact"] = archive_artifact
                        evidence_record["artifact_verified"] = bool(
                            artifact_by_path.get(archive_artifact, {}).get("verified")
                        )
                    compiled_evidence[comp["path"]].append(evidence_record)
                    break
        if source_index.unresolved_commands:
            _append_unique(
                warnings,
                {
                    "code": "COMPILE_COMMAND_UNRESOLVED_SOURCE",
                    "message": (
                        f"{len(source_index.unresolved_commands)} compile command(s) have sources outside "
                        "the repository and could not be attributed"
                    ),
                },
            )

    # 2. Supplemental compiled_sources.
    raw_compiled = supplemental.get("compiled_sources")
    if raw_compiled is not None:
        if not isinstance(raw_compiled, list):
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": "supplemental compiled_sources must be a list"},
            )
        else:
            for idx, entry in enumerate(raw_compiled):
                if not isinstance(entry, dict):
                    _append_unique(
                        conflicts,
                        {"code": "EVIDENCE_INVALID", "message": f"compiled_sources[{idx}] must be an object"},
                    )
                    continue
                ref = entry.get("component", entry.get("component_path", entry.get("path")))
                comp = lookup_component(ref)
                sources_raw = entry.get("sources", [])
                if isinstance(sources_raw, str):
                    sources_raw = [sources_raw]
                sources: List[str] = []
                if isinstance(sources_raw, list):
                    for source_raw in sources_raw:
                        label = _safe_relative_label(source_raw)
                        if label is None:
                            _append_unique(
                                conflicts,
                                {
                                    "code": "UNSAFE_PATH",
                                    "message": f"compiled_sources[{idx}] source path is unsafe: {source_raw!r}",
                                },
                            )
                            continue
                        sources.append(label)
                if comp is None and sources:
                    for source in sources:
                        for candidate in components:
                            if source == candidate["path"] or source.startswith(candidate["path"] + "/"):
                                comp = candidate
                                break
                        if comp is not None:
                            break
                if comp is None:
                    if ref is not None:
                        unresolved_evidence.append(
                            {"source": f"compiled_sources[{idx}]", "reference": ref, "reason": "unknown component reference"}
                        )
                    continue
                artifact_rel = None
                if entry.get("artifact") is not None:
                    try:
                        _, artifact_rel = _resolve_repo_path(entry.get("artifact"), repo_root, f"compiled_sources[{idx}].artifact")
                        if artifact_rel not in artifact_by_path:
                            _append_unique(
                                conflicts,
                                {
                                    "code": "EVIDENCE_ARTIFACT_NOT_DECLARED",
                                    "message": (
                                        f"compiled_sources[{idx}] references artifact '{artifact_rel}' not declared in manifest"
                                    ),
                                },
                            )
                            artifact_rel = None
                    except PathSafetyError as exc:
                        _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
                        artifact_rel = None
                compiled_evidence[comp["path"]].append(
                    {
                        "evidence_type": "supplemental_compiled_sources",
                        "sources": sorted(set(sources)),
                        "artifact": artifact_rel,
                        "source": entry.get("evidence", "supplemental compiled_sources"),
                    }
                )

    # 3. Linker maps -> parse and credit linked/compiled evidence.
    parsed_maps: List[Dict[str, Any]] = []
    for map_info in linker_maps:
        if not map_info.get("exists"):
            parsed_maps.append(
                {
                    "path": map_info.get("path"),
                    "artifact": map_info.get("artifact"),
                    "source": map_info.get("source"),
                    "sha256": None,
                    "exists": False,
                    "artifact_verified": False,
                    "sources": [],
                    "matches": [],
                    "archive_members": [],
                    "unknown_objects": [],
                }
            )
            continue
        parse = _parse_linker_map(map_info, source_index or _SourceIndex([], repo_root), explicit_member_map, components_by_path)
        artifact_rel = map_info.get("artifact")
        artifact = artifact_by_path.get(artifact_rel) if artifact_rel else None
        artifact_verified = bool(artifact and artifact.get("verified"))
        map_record = {
            "path": map_info.get("path"),
            "artifact": artifact_rel,
            "source": map_info.get("source"),
            "sha256": map_info.get("sha256"),
            "exists": True,
            "artifact_verified": artifact_verified,
            "artifact_kind": artifact.get("kind") if artifact else None,
            "sources_count": len(parse["sources"]),
            "archive_member_count": len(parse["archive_members"]),
            "unknown_objects": parse["unknown_objects"],
            "sources": parse["sources"],
            "matches": parse["matches"],
            "archive_members": parse["archive_members"],
        }
        parsed_maps.append(map_record)
        if parse["unknown_objects"]:
            _append_unique(
                warnings,
                {
                    "code": "LINKER_MAP_UNKNOWN_OBJECTS",
                    "message": (
                        f"linker map '{map_info.get('path')}' names {len(parse['unknown_objects'])} object(s)/member(s) "
                        "that could not be attributed to source or component evidence"
                    ),
                },
            )
        if not parse["sources"] and not parse["archive_members"]:
            _append_unique(
                missing_evidence,
                {
                    "code": "LINKER_MAP_EMPTY",
                    "message": f"linker map '{map_info.get('path')}' contains no attributable linked objects",
                },
            )
        # Group by component for this map.
        components_on_map: Dict[str, Dict[str, Any]] = {}
        for match in parse["matches"]:
            comp_path = match.get("component")
            if comp_path not in components_by_path:
                continue
            bucket = components_on_map.setdefault(
                comp_path,
                {"sources": set(), "archive_members": [], "object_outputs": []},
            )
            if match.get("source"):
                bucket["sources"].add(match["source"])
            if match.get("library") and match.get("member"):
                bucket["archive_members"].append(
                    {"library": match["library"], "member": match["member"]}
                )
            if match.get("output"):
                bucket["object_outputs"].append(match["output"])
        for comp_path, bucket in sorted(components_on_map.items()):
            evidence = {
                "evidence_type": "linker_map",
                "artifact": artifact_rel,
                "map_path": map_info.get("path"),
                "sources": sorted(bucket["sources"]),
                "archive_members": _dedupe_sorted_dicts(bucket["archive_members"]),
                "artifact_verified": artifact_verified,
            }
            if artifact is not None and _is_final_binary_artifact(artifact):
                linked_evidence[comp_path].append(evidence)
            else:
                compiled_evidence[comp_path].append(evidence)
        # If map mentions a component but target artifact not verified, mark conflict on component.
        if artifact_rel and artifact is not None and not artifact_verified:
            for comp_path in sorted(components_on_map):
                component_conflicts[comp_path].append(
                    {
                        "code": "LINKER_EVIDENCE_ARTIFACT_UNVERIFIED",
                        "message": (
                            f"linker map '{map_info.get('path')}' attributes {comp_path} to artifact "
                            f"'{artifact_rel}', but that artifact is not verified ({artifact.get('status')})"
                        ),
                    }
                )

    # 4. Direct archive-member link/compiled evidence.
    for item in direct_archive_links:
        comp_path = item.get("component")
        artifact_rel = item.get("artifact")
        if comp_path not in linked_evidence or not artifact_rel:
            continue
        artifact = artifact_by_path.get(artifact_rel)
        verified = bool(artifact and artifact.get("verified"))
        record = {k: v for k, v in item.items() if k not in ("component",)}
        record["artifact_verified"] = verified
        linked_evidence[comp_path].append(record)
        if not verified:
            component_conflicts[comp_path].append(
                {
                    "code": "ARCHIVE_EVIDENCE_ARTIFACT_UNVERIFIED",
                    "message": (
                        f"archive-member evidence attributes {comp_path} to artifact '{artifact_rel}', "
                        f"but that artifact is not verified ({artifact.get('status') if artifact else 'undocumented'})"
                    ),
                }
            )
    for item in direct_archive_compiled:
        comp_path = item.get("component")
        if comp_path in compiled_evidence:
            compiled_evidence[comp_path].append(dict(item))
    # Archive member mapping evidence attached to compile evidence when referenced by map matching.
    for comp_path in compiled_evidence:
        for record in compiled_evidence[comp_path]:
            if record.get("artifact"):
                artifact = artifact_by_path.get(record["artifact"])
                record["artifact_verified"] = bool(artifact and artifact.get("verified"))

    # 5. Packaged evidence.
    raw_packaged = supplemental.get("packaged_files", supplemental.get("packaged_components"))
    if raw_packaged is not None:
        if not isinstance(raw_packaged, list):
            _append_unique(
                conflicts,
                {"code": "EVIDENCE_INVALID", "message": "supplemental packaged_files must be a list"},
            )
        else:
            for idx, entry in enumerate(raw_packaged):
                if not isinstance(entry, dict):
                    _append_unique(
                        conflicts,
                        {"code": "EVIDENCE_INVALID", "message": f"packaged_files[{idx}] must be an object"},
                    )
                    continue
                ref = entry.get("component", entry.get("component_path", entry.get("path")))
                comp = lookup_component(ref)
                if comp is None:
                    unresolved_evidence.append(
                        {"source": f"packaged_files[{idx}]", "reference": ref, "reason": "unknown component reference"}
                    )
                    continue
                artifact_rel: Optional[str] = None
                if entry.get("artifact") is None:
                    _append_unique(
                        conflicts,
                        {
                            "code": "PACKAGING_EVIDENCE_ARTIFACT_MISSING",
                            "message": f"packaged_files[{idx}] for {comp['path']} does not name an artifact",
                        },
                    )
                else:
                    try:
                        _, artifact_rel = _resolve_repo_path(entry.get("artifact"), repo_root, f"packaged_files[{idx}].artifact")
                        if artifact_rel not in artifact_by_path:
                            _append_unique(
                                conflicts,
                                {
                                    "code": "EVIDENCE_ARTIFACT_NOT_DECLARED",
                                    "message": (
                                        f"packaged_files[{idx}] references artifact '{artifact_rel}' not declared in manifest"
                                    ),
                                },
                            )
                            artifact_rel = None
                    except PathSafetyError as exc:
                        _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
                        artifact_rel = None
                files_raw = entry.get("files", [])
                if isinstance(files_raw, str):
                    files_raw = [files_raw]
                files: List[str] = []
                if isinstance(files_raw, list):
                    for file_raw in files_raw:
                        label = _safe_relative_label(file_raw)
                        if label is None:
                            _append_unique(
                                conflicts,
                                {
                                    "code": "UNSAFE_PATH",
                                    "message": f"packaged_files[{idx}] file path is unsafe: {file_raw!r}",
                                },
                            )
                            continue
                        files.append(label)
                if artifact_rel is None:
                    continue
                artifact = artifact_by_path.get(artifact_rel)
                verified = bool(artifact and artifact.get("verified"))
                packaged_evidence[comp["path"]].append(
                    {
                        "evidence_type": "packaging_evidence",
                        "artifact": artifact_rel,
                        "files": sorted(set(files)),
                        "source": entry.get("evidence", "supplemental packaged_files"),
                        "artifact_verified": verified,
                    }
                )
                if not verified:
                    component_conflicts[comp["path"]].append(
                        {
                            "code": "PACKAGING_EVIDENCE_ARTIFACT_UNVERIFIED",
                            "message": (
                                f"packaging evidence attributes {comp['path']} to artifact '{artifact_rel}', "
                                f"but that artifact is not verified ({artifact.get('status') if artifact else 'undocumented'})"
                            ),
                        }
                    )

    # 6. Resolve classifications per component.
    classifications: List[Dict[str, Any]] = []
    for comp in sorted(components, key=lambda c: c["path"]):
        path = comp["path"]
        selection = _dedupe_sorted_dicts(selection_by_component.get(path, []))
        selected_records = [r for r in selection if r.get("status") == SELECTED_IN_PRODUCT_PLAN]
        excluded_records = [r for r in selection if r.get("status") == VERIFIED_EXCLUDED]
        compiled = _dedupe_sorted_dicts(compiled_evidence[path])
        linked = _dedupe_sorted_dicts(linked_evidence[path])
        packaged = _dedupe_sorted_dicts(packaged_evidence[path])
        comp_conflicts = _dedupe_sorted_dicts(component_conflicts[path])

        # Selection contradictions.
        if selected_records and excluded_records:
            comp_conflicts.append(
                {
                    "code": "CONFLICTING_COMPONENT_SELECTION",
                    "message": f"component '{path}' has both selected and excluded plan/config evidence",
                }
            )
        linked_artifacts = sorted(
            {
                r["artifact"]
                for r in linked
                if isinstance(r.get("artifact"), str) and r.get("artifact")
            }
        )
        packaged_artifacts = sorted(
            {
                r["artifact"]
                for r in packaged
                if isinstance(r.get("artifact"), str) and r.get("artifact")
            }
        )
        compiled_artifacts = sorted(
            {
                r["artifact"]
                for r in compiled
                if isinstance(r.get("artifact"), str) and r.get("artifact")
            }
        )

        raw_status: str
        status_reason: str
        evidence_sources: Set[str] = set()
        if comp_conflicts:
            raw_status = CONFLICTING_EVIDENCE
            status_reason = "component evidence is internally inconsistent or depends on an unverified artifact"
            evidence_sources.add("conflict")
        elif packaged:
            raw_status = PACKAGED
            status_reason = "packaging evidence maps the component to a verified product artifact"
            evidence_sources.add("build")
        elif linked:
            raw_status = LINKED
            status_reason = "linker map/archive-member evidence maps a component object to a verified product artifact"
            evidence_sources.add("build")
        elif compiled:
            raw_status = COMPILED
            status_reason = (
                "compile/archive evidence exists, but no linker or packaging evidence places the component "
                "in a final product artifact"
            )
            evidence_sources.add("build")
        elif selected_records:
            raw_status = SELECTED_IN_PRODUCT_PLAN
            status_reason = "component is selected in the product plan/config, but no compiled or linked evidence was found"
            evidence_sources.add("plan")
        elif excluded_records:
            raw_status = VERIFIED_EXCLUDED
            status_reason = "explicit product selection/config evidence excludes the component and no compile/link/pack evidence exists"
            evidence_sources.add("plan")
            if build_evidence_complete:
                status_reason += "; complete verified build evidence also contains no compiled or linked source"
                evidence_sources.add("build")
        elif build_evidence_complete:
            raw_status = VERIFIED_EXCLUDED
            status_reason = (
                "complete verified build evidence (compile commands, linker maps for all final artifacts, "
                "verified configuration) contains no compiled, linked or packaged source for this component"
            )
            evidence_sources.add("build")
        else:
            raw_status = UNKNOWN_STATUS
            status_reason = "no sufficient build, link, packaging or selection evidence was available for this component"
            evidence_sources.add("unknown")

        # Explicit exclusion conflicts with compiled/linked/packaged evidence.
        if excluded_records and (compiled or linked or packaged):
            comp_conflicts.append(
                {
                    "code": "EXCLUSION_CONTRADICTS_BUILD_EVIDENCE",
                    "message": (
                        f"component '{path}' is marked excluded but has compiled/linked/packaged evidence; "
                        "the product evidence is contradictory"
                    ),
                }
            )
            raw_status = CONFLICTING_EVIDENCE
            status_reason = "explicit exclusion evidence conflicts with build/link/packaging evidence"
            evidence_sources.add("conflict")

        # Product-level hard conflict invalidates build-derived presence claims.
        if hard_conflict and raw_status in (LINKED, PACKAGED, COMPILED):
            comp_conflicts.append(
                {
                    "code": "PRODUCT_EVIDENCE_CONFLICT",
                    "message": (
                        f"product-level evidence conflicts exist; build-derived classification {raw_status} "
                        "cannot be attributed to a verified product identity"
                    ),
                }
            )
            raw_status = CONFLICTING_EVIDENCE
            status_reason = "product-level manifest/build evidence conflicts invalidate this component's build evidence"
            evidence_sources.add("conflict")
        if hard_conflict and raw_status == VERIFIED_EXCLUDED and "build" in evidence_sources:
            comp_conflicts.append(
                {
                    "code": "PRODUCT_EVIDENCE_CONFLICT",
                    "message": (
                        "verified exclusion derived from build evidence is invalid under product-level evidence conflicts"
                    ),
                }
            )
            raw_status = CONFLICTING_EVIDENCE
            status_reason = "product-level conflicts invalidate the build evidence used for verified exclusion"
            evidence_sources.add("conflict")

        if hard_conflict and raw_status == VERIFIED_EXCLUDED and "plan" in evidence_sources:
            # The explicit plan/config exclusion is still a documented plan fact,
            # but it is not a verified build-time exclusion in a conflicted product.
            status_reason += " (explicit selection evidence; product-level build evidence conflicts are reported separately)"

        # Confidence.
        if raw_status == CONFLICTING_EVIDENCE:
            confidence = "NONE"
        elif raw_status in (LINKED, PACKAGED):
            if not dirty_tree and build_evidence_complete and not hard_conflict:
                confidence = "HIGH"
            elif dirty_tree or not build_evidence_complete:
                confidence = "MEDIUM"
            else:
                confidence = "LOW"
        elif raw_status == VERIFIED_EXCLUDED:
            confidence = "HIGH" if "build" in evidence_sources and build_evidence_complete and not hard_conflict else "MEDIUM"
        elif raw_status == COMPILED:
            confidence = "MEDIUM"
        elif raw_status == SELECTED_IN_PRODUCT_PLAN:
            confidence = "PLAN_ONLY"
        else:
            confidence = "NONE"

        verified_present = raw_status in (LINKED, PACKAGED) and confidence != "NONE"
        included_in_spdx = raw_status in (LINKED, PACKAGED) and not comp_conflicts and not hard_conflict
        evidence_summary: List[Dict[str, Any]] = []
        for rec in selection:
            evidence_summary.append(rec)
        for rec in compiled:
            summary_rec = dict(rec)
            summary_rec["classification"] = COMPILED
            evidence_summary.append(summary_rec)
        for rec in linked:
            summary_rec = dict(rec)
            summary_rec["classification"] = LINKED
            evidence_summary.append(summary_rec)
        for rec in packaged:
            summary_rec = dict(rec)
            summary_rec["classification"] = PACKAGED
            evidence_summary.append(summary_rec)
        if raw_status == VERIFIED_EXCLUDED and "build" in evidence_sources and not excluded_records:
            evidence_summary.append(
                {
                    "evidence_type": "complete_build_absence",
                    "classification": VERIFIED_EXCLUDED,
                    "source": (
                        "compile_commands.json plus linker maps covering every final product artifact, "
                        "with verified artifact checksums and configuration fingerprint"
                    ),
                }
            )

        local_mods = comp.get("local_modifications")
        if isinstance(local_mods, dict):
            local_mod_summary = {
                "status": local_mods.get("status"),
                "summary": local_mods.get("summary"),
                "patch_count": len(local_mods.get("patch_records", []))
                if isinstance(local_mods.get("patch_records"), list)
                else 0,
                "source_tree_state": local_mods.get("source_tree_state"),
                "patch_ids": sorted(
                    str(p.get("id"))
                    for p in local_mods.get("patch_records", [])
                    if isinstance(p, dict) and p.get("id")
                )
                if isinstance(local_mods.get("patch_records"), list)
                else [],
            }
        else:
            local_mod_summary = {"status": "UNKNOWN", "summary": None, "patch_count": 0, "patch_ids": []}

        c_reasons = _dedupe_sorted_dicts(comp_conflicts)
        for c_reason in c_reasons:
            _append_unique(conflicts, {"code": c_reason["code"], "message": c_reason["message"], "scope": f"component:{path}"})

        classification = {
            "component": path,
            "name": comp.get("name"),
            "version": comp.get("version"),
            "repository_url": comp.get("repository_url"),
            "revision": comp.get("revision"),
            "purl": comp.get("purl"),
            "repository_sbom_spdx_id": comp.get("spdx_id"),
            "source_provenance": {
                "repository_url": comp.get("repository_url"),
                "upstream_revision": comp.get("revision"),
                "local_modifications": local_mod_summary,
                "source_integrity": comp.get("source_integrity"),
            },
            "classification": raw_status,
            "classification_reason": status_reason,
            "confidence": confidence,
            "verified_present": verified_present,
            "included_in_product_spdx": included_in_spdx,
            "linked_artifacts": linked_artifacts,
            "packaged_artifacts": packaged_artifacts,
            "compiled_artifacts": compiled_artifacts,
            "selection_evidence": selection,
            "evidence": _dedupe_sorted_dicts(evidence_summary),
            "conflicts": c_reasons,
        }
        classifications.append(classification)

    # Artifact -> component map for evidence report.
    artifact_component_map: List[Dict[str, Any]] = []
    for artifact in sorted(artifact_records, key=lambda a: (a.get("path") or "", a.get("kind") or "")):
        path = artifact.get("path")
        entries: List[Dict[str, Any]] = []
        for item in classifications:
            comp_path = item["component"]
            for ev in item.get("evidence", []):
                if ev.get("artifact") != path:
                    continue
                if ev.get("classification") not in (LINKED, PACKAGED, COMPILED):
                    continue
                entries.append(
                    {
                        "component": comp_path,
                        "name": item.get("name"),
                        "version": item.get("version"),
                        "upstream_revision": item.get("revision"),
                        "classification": ev.get("classification"),
                        "included_in_final_product": ev.get("classification") in (LINKED, PACKAGED),
                        "evidence_type": ev.get("evidence_type"),
                        "evidence": ev,
                        "confidence": item.get("confidence"),
                    }
                )
        entries = _dedupe_sorted_dicts(entries)
        artifact_component_map.append(
            {
                "artifact": path,
                "kind": artifact.get("kind"),
                "sha256": artifact.get("actual_sha256"),
                "expected_sha256": artifact.get("expected_sha256"),
                "verified": bool(artifact.get("verified")),
                "verification_status": artifact.get("status"),
                "artifact_type": artifact.get("kind"),
                "name": Path(path).name if isinstance(path, str) else None,
                "components": entries,
            }
        )

    # Add linked/packaged evidence counts to checks.
    counts = {status: 0 for status in ALL_CLASSIFICATIONS}
    for item in classifications:
        counts[item["classification"]] = counts.get(item["classification"], 0) + 1
    checks.append(
        {
            "id": "component_classification",
            "status": "PASS" if counts.get(CONFLICTING_EVIDENCE, 0) == 0 else "FAIL",
            "message": "component classifications: "
            + ", ".join(f"{name}={counts.get(name, 0)}" for name in ALL_CLASSIFICATIONS),
        }
    )
    return classifications, artifact_component_map


# ---------------------------------------------------------------------------
# Vulnerability assessment integration (FB-007D)
# ---------------------------------------------------------------------------


def _vulnerability_component_summary(vuln: Optional[Dict[str, Any]]) -> Dict[str, Any]:
    if not isinstance(vuln, dict):
        return {
            "assessment_result": "NOT_ASSESSED",
            "result": "NOT_ASSESSED",
            "advisory_ids": [],
            "findings_summary": [],
        }
    finding_summaries: List[Dict[str, Any]] = []
    for finding in vuln.get("findings", []) or []:
        if not isinstance(finding, dict):
            continue
        finding_summaries.append(
            {
                "advisory_ids": finding.get("advisory_ids", []),
                "matched_advisory_ids": finding.get("matched_advisory_ids", []),
                "details": finding.get("details"),
                "reason": finding.get("reason"),
                "local_modification_status": finding.get("local_modification_status"),
                "local_modifications_do_not_suppress_advisory": finding.get(
                    "local_modifications_do_not_suppress_advisory"
                ),
                "severity": finding.get("severity"),
            }
        )
    return {
        "assessment_result": vuln.get("assessment_result", vuln.get("result")),
        "result": vuln.get("result"),
        "advisory_ids": sorted(set(vuln.get("advisory_ids_evaluated", []) or [])),
        "findings_summary": finding_summaries,
    }


def _build_vulnerability_assessment(
    repo_root: Path,
    repo_sbom_path: Path,
    advisories_arg: Optional[str],
    assessment_time: dt.datetime,
    max_age_days: int,
    classifications: List[Dict[str, Any]],
    missing_evidence: List[Dict[str, Any]],
    conflicts: List[Dict[str, Any]],
    strict: bool,
) -> Dict[str, Any]:
    if advisories_arg is None:
        vr_report = None
        status = "NOT_RUN"
        reason = "no local advisory input was supplied and no security/osv directory was found"
    else:
        try:
            vr_report = vr.build_report(
                repo_root,
                str(repo_sbom_path),
                None,
                advisories_arg,
                assessment_time=assessment_time,
                max_age_days=max_age_days,
                strict=False,
            )
            status = "RUN"
            reason = None
        except vr.InputError as exc:
            raise InputError(f"vulnerability assessment input error: {exc}") from exc

    vr_by_path: Dict[str, Dict[str, Any]] = {}
    vr_by_name: Dict[str, Dict[str, Any]] = {}
    if vr_report is not None:
        for entry in vr_report.get("components", []) or []:
            if not isinstance(entry, dict):
                continue
            path = entry.get("path")
            if isinstance(path, str) and path:
                vr_by_path[path] = entry
            name = entry.get("name")
            if isinstance(name, str) and name:
                vr_by_name.setdefault(name.lower(), entry)
                if path:
                    vr_by_name.setdefault(Path(path).name.lower(), entry)

    buckets: Dict[str, List[Dict[str, Any]]] = {
        "confirmed_present": [],
        "uncertain_inclusion": [],
        "verified_excluded": [],
        "missing_or_incomplete_evidence": [],
        "conflicting_evidence": [],
    }
    for item in classifications:
        path = item["component"]
        vuln = vr_by_path.get(path) or vr_by_name.get(str(item.get("name") or "").lower())
        item["vulnerability"] = vuln if isinstance(vuln, dict) else None
        summary = _vulnerability_component_summary(vuln)
        record = {
            "component": path,
            "name": item.get("name"),
            "version": item.get("version"),
            "classification": item.get("classification"),
            "confidence": item.get("confidence"),
            "linked_artifacts": item.get("linked_artifacts", []),
            "packaged_artifacts": item.get("packaged_artifacts", []),
            "compiled_artifacts": item.get("compiled_artifacts", []),
            "in_product_spdx": item.get("included_in_product_spdx"),
            **summary,
        }
        status_value = item.get("classification")
        if status_value in (LINKED, PACKAGED):
            buckets["confirmed_present"].append(record)
        elif status_value in (SELECTED_IN_PRODUCT_PLAN, COMPILED):
            buckets["uncertain_inclusion"].append(record)
        elif status_value == VERIFIED_EXCLUDED:
            buckets["verified_excluded"].append(record)
        elif status_value == CONFLICTING_EVIDENCE:
            buckets["conflicting_evidence"].append(record)
        else:
            buckets["missing_or_incomplete_evidence"].append(record)

    for key in buckets:
        buckets[key] = sorted(buckets[key], key=lambda r: str(r.get("component")))

    confirmed_affected = [
        r
        for r in buckets["confirmed_present"]
        if r.get("result") == "POTENTIALLY_AFFECTED"
    ]
    uncertain_affected = [
        r
        for r in buckets["uncertain_inclusion"]
        if r.get("result") == "POTENTIALLY_AFFECTED"
    ]
    missing_affected = [
        r
        for r in buckets["missing_or_incomplete_evidence"]
        if r.get("result") == "POTENTIALLY_AFFECTED"
    ]
    excluded_affected = [
        r
        for r in buckets["verified_excluded"]
        if r.get("result") == "POTENTIALLY_AFFECTED"
    ]

    tf_psa_records: List[Dict[str, Any]] = []
    for item in classifications:
        path = item["component"]
        name = str(item.get("name") or "")
        if "tf-psa-crypto" in path.lower() or "tf-psa-crypto" in name.lower() or "tf_psa_crypto" in path.lower():
            vuln = item.get("vulnerability")
            tf_psa_records.append(
                {
                    "component": path,
                    "name": item.get("name"),
                    "version": item.get("version"),
                    "repository_url": item.get("repository_url"),
                    "revision": item.get("revision"),
                    "product_inclusion_classification": item.get("classification"),
                    "confidence": item.get("confidence"),
                    "linked_artifacts": item.get("linked_artifacts", []),
                    "packaged_artifacts": item.get("packaged_artifacts", []),
                    "in_product_spdx": item.get("included_in_product_spdx"),
                    "advisory_assessment": _vulnerability_component_summary(vuln),
                    "findings": [
                        {
                            "advisory_ids": f.get("advisory_ids"),
                            "matched_advisory_ids": f.get("matched_advisory_ids"),
                            "reason": f.get("reason"),
                            "details": f.get("details"),
                            "local_modification_status": f.get("local_modification_status"),
                            "local_modifications_do_not_suppress_advisory": f.get(
                                "local_modifications_do_not_suppress_advisory"
                            ),
                        }
                        for f in (vuln.get("findings", []) if isinstance(vuln, dict) else [])
                        if isinstance(f, dict)
                    ],
                    "suppression_applied": False,
                }
            )
    tf_psa_records.sort(key=lambda r: str(r.get("component")))

    focused_tf_psa = {
        "report": "TF-PSA-Crypto 1.2.0 advisory assessment",
        "advisory_ids": ["CVE-2026-115493"],
        "policy": (
            "The existing FB-007D advisory assessment is always performed from the repository SBOM; "
            "it is never suppressed because the product name, memory model, execution profile, "
            "runtime model or personality suggests that crypto is disabled."
        ),
        "product_suppression_applied": False,
        "assessment_status": status,
        "components": tf_psa_records,
        "product_inclusion_note": (
            "Whether TF-PSA-Crypto 1.2.0 is actually present in the final product is determined only by "
            "the component inclusion classification in this evidence report. Advisory applicability "
            "investigation and any remediation remain a separate security-maintenance task; this tool "
            "does not modify or upgrade TF-PSA-Crypto or LVGL."
        ),
        "required_follow_up": (
            "If the component is confirmed present or uncertain, open a separate security-maintenance "
            "task to investigate CVE-2026-115493 applicability and remediation for TF-PSA-Crypto 1.2.0."
        ),
    }

    summary = {
        "status": status,
        "not_run_reason": reason,
        "advisory_database": vr_report.get("advisory_database") if isinstance(vr_report, dict) else None,
        "fb007d_summary": vr_report.get("summary") if isinstance(vr_report, dict) else None,
        "bucket_counts": {key: len(value) for key, value in sorted(buckets.items())},
        "potentially_affected_counts": {
            "confirmed_present": len(confirmed_affected),
            "uncertain_inclusion": len(uncertain_affected),
            "verified_excluded": len(excluded_affected),
            "missing_or_incomplete_evidence": len(missing_affected),
            "conflicting_evidence": sum(
                1 for r in buckets["conflicting_evidence"] if r.get("result") == "POTENTIALLY_AFFECTED"
            ),
        },
        "potentially_affected_confirmed_present_components": [r["component"] for r in confirmed_affected],
        "potentially_affected_uncertain_inclusion_components": [r["component"] for r in uncertain_affected],
        "tf_psa_crypto_1_2_0_assessed": bool(tf_psa_records),
        "tf_psa_crypto_1_2_0_suppressed": False,
        "vulnerability_exit_code_policy": (
            "Vulnerability findings are reported with the existing FB-007D result taxonomy. They do not "
            "by themselves set this SBOM generator's process exit code; evidence integrity and strict "
            "mode set the exit code. The FB-007D summary/exit policy is retained separately."
        ),
    }
    return {
        "status": status,
        "not_run_reason": reason,
        "scope": "product-specific assessment using the FB-007D repository vulnerability matcher",
        "fb007d_report_schema": vr_report.get("report_schema") if isinstance(vr_report, dict) else None,
        "fb007d_summary": vr_report.get("summary") if isinstance(vr_report, dict) else None,
        "advisory_database": vr_report.get("advisory_database") if isinstance(vr_report, dict) else None,
        "summary": summary,
        "buckets": buckets,
        "focused_tf_psa_crypto_1_2_0": focused_tf_psa,
        "missing_or_incomplete_product_evidence": sorted(missing_evidence, key=lambda x: (x.get("code", ""), x.get("message", ""))),
        "product_evidence_conflicts": sorted(conflicts, key=lambda x: (x.get("code", ""), x.get("message", ""))),
        "advisory_applicability_note": (
            "Missing or incomplete product inclusion evidence is preserved here; an uncertain or "
            "missing component is never silently dropped from the assessment."
        ),
    }


# ---------------------------------------------------------------------------
# SPDX document construction
# ---------------------------------------------------------------------------


def _load_repository_inventory(
    repo_root: Path, repo_sbom_path: Path
) -> Tuple[List[Dict[str, Any]], Dict[str, Any], Dict[str, Any], Dict[str, Dict[str, Any]]]:
    if not repo_sbom_path.is_file():
        raise InputError(f"repository SBOM does not exist or is not a regular file: '{repo_sbom_path}'")
    try:
        raw_document = _read_json(repo_sbom_path, "repository SBOM")
    except InputError:
        raise
    if not isinstance(raw_document, dict):
        raise InputError("repository SBOM root must be a JSON object")
    if not isinstance(raw_document.get("spdxVersion"), str) or not isinstance(raw_document.get("packages"), list):
        raise InputError("repository SBOM must be an SPDX JSON document with spdxVersion and packages")
    validation_errors = gs.validate_spdx_document(raw_document)
    if validation_errors:
        raise InputError(
            "repository SBOM failed SPDX 2.3 schema/relationship validation: "
            + "; ".join(validation_errors[:5])
        )
    try:
        components, metadata = vr.load_sbom(repo_root, str(repo_sbom_path))
    except vr.InputError as exc:
        raise InputError(f"invalid repository SBOM: {exc}") from exc
    raw_by_path: Dict[str, Dict[str, Any]] = {}
    for package in raw_document.get("packages", []):
        if not isinstance(package, dict):
            continue
        if package.get("primaryPackagePurpose") == "OPERATING_SYSTEM" or package.get("SPDXID") == "SPDXRef-Package-bharat-os-root":
            continue
        comment = package.get("comment") if isinstance(package.get("comment"), str) else ""
        match = re.search(r"^Repository-relative source location:\s*(\S+)\s*$", comment, re.MULTILINE)
        if match:
            raw_by_path[match.group(1).strip()] = package
    meta = {
        "path": _display_path(repo_sbom_path, repo_root),
        "sha256": _sha256_file(repo_sbom_path),
        "name": raw_document.get("name"),
        "spdx_version": raw_document.get("spdxVersion"),
        "document_namespace": raw_document.get("documentNamespace"),
        "package_count": len(components),
        "validation_errors": [],
        "component_source_paths": sorted(c["path"] for c in components if isinstance(c.get("path"), str)),
    }
    return components, meta, raw_document, raw_by_path


def _artifact_primary_purpose(kind: str, path: str) -> str:
    lower_kind = kind.lower()
    lower_path = path.lower()
    if lower_path.endswith((".a", ".lib")) or "archive" in lower_kind:
        return "ARCHIVE"
    if lower_path.endswith((".json", ".map", ".txt", ".yaml", ".yml")) or any(
        marker in lower_kind for marker in ("manifest", "report", "map", "service")
    ):
        return "OTHER"
    if lower_path.endswith(".dtb") or "dtb" in lower_kind:
        return "OTHER"
    if any(marker in lower_kind for marker in ("boot", "init_module", "firmware", "kernel_bin", "flash", "image")):
        return "FIRMWARE"
    if any(marker in lower_kind for marker in ("kernel", "elf", "application", "binary")) or lower_path.endswith(
        (".elf", ".bin", ".img", ".fw")
    ):
        return "APPLICATION"
    return "OTHER"


def _build_product_spdx(
    manifest: Dict[str, Any],
    product_identity: str,
    identity_matches: bool,
    timestamp: str,
    artifact_records: List[Dict[str, Any]],
    classifications: List[Dict[str, Any]],
    components_by_path: Dict[str, Dict[str, Any]],
    raw_package_by_path: Dict[str, Dict[str, Any]],
    inventory_status: str,
    build_dir_display: Optional[str],
    target_metadata: Dict[str, Any],
    pack_metadata: Dict[str, Any],
    configuration_info: Dict[str, Any],
) -> Tuple[Dict[str, Any], Dict[str, Dict[str, str]], Dict[str, Any]]:
    product = manifest["product"]
    provenance = manifest["provenance"]
    product_slug_source = str(product.get("pack") or product.get("name") or "product")
    product_slug = gs.sanitize_id_fragment(product_slug_source.replace("/", "-"))
    product_package_id = f"SPDXRef-Package-product-{product_slug}"
    reserved: Set[str] = {DOCUMENT_ID, product_package_id}
    artifact_paths = sorted({a.get("path") for a in artifact_records if isinstance(a.get("path"), str) and a.get("path")})
    artifact_ids = gs.assign_stable_ids(artifact_paths, "SPDXRef-Package-artifact", reserved=reserved)
    reserved.update(artifact_ids.values())
    included_components = [
        c
        for c in sorted(classifications, key=lambda item: item["component"])
        if c.get("included_in_product_spdx")
    ]
    component_ids = gs.assign_stable_ids(
        [c["component"] for c in included_components],
        "SPDXRef-Package-component",
        reserved=reserved,
    )
    reserved.update(component_ids.values())

    identity_for_uri = product_identity if identity_matches else f"mismatch-{_sha256_text(product_identity)[:16]}"
    namespace = (
        f"{REPOSITORY_URL}/spdx/product-sbom/{product_slug}/{identity_for_uri[:32]}"
    )

    packages: List[Dict[str, Any]] = []
    relationships: List[Dict[str, str]] = []

    root_comment = (
        "Product-specific dependency SBOM built from the repository-level source SBOM, "
        "product manifest and verified build/packaging evidence. "
        f"Inventory status: {inventory_status}. "
        "The SPDX package list contains only evidence-confirmed present third-party components "
        "(LINKED or PACKAGED) with verified product artifacts; uncertain, planned-only, compiled-only, "
        "excluded and conflicting component states are preserved in the companion evidence report. "
        + DISCLAIMER
    )
    root_source_info = (
        f"Product name: {product.get('name')}; pack: {product.get('pack')}; board: {product.get('board')}; "
        f"architecture: {product.get('architecture')}; memory model: {product.get('memory_model')}; "
        f"execution profile: {product.get('execution_profile')}; personality: {product.get('personality')}; "
        f"runtime model: {product.get('runtime_model')}; build mode: {product.get('build_mode')}; "
        f"source revision: {provenance.get('commit')}; dirty tree: {provenance.get('dirty_tree')}; "
        f"configuration SHA-256: {provenance.get('configuration_sha256')}; "
        f"target SHA-256: {provenance.get('target_sha256')}; pack SHA-256: {provenance.get('pack_sha256')}; "
        f"product identity SHA-256: {product_identity} (manifest identity matches: {str(identity_matches).lower()})"
    )
    packages.append(
        {
            "SPDXID": product_package_id,
            "name": f"bharat-os-product-{product_slug}",
            "downloadLocation": NOASSERTION,
            "filesAnalyzed": False,
            "primaryPackagePurpose": "OPERATING_SYSTEM",
            "licenseDeclared": NOASSERTION,
            "licenseConcluded": NOASSERTION,
            "copyrightText": NOASSERTION,
            "sourceInfo": root_source_info,
            "comment": root_comment,
        }
    )
    relationships.append(
        {
            "spdxElementId": DOCUMENT_ID,
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": product_package_id,
        }
    )

    # Artifact packages.  Their checksums are always the verified actual file
    # SHA-256, never a source archive checksum.
    artifact_by_path = {a["path"]: a for a in artifact_records if isinstance(a.get("path"), str)}
    for path in sorted(artifact_by_path):
        artifact = artifact_by_path[path]
        artifact_id = artifact_ids[path]
        components_for_artifact = [
            c
            for c in included_components
            if path in c.get("linked_artifacts", []) or path in c.get("packaged_artifacts", [])
        ]
        comment_lines = [
            f"Product artifact kind: {artifact.get('kind')}",
            f"Repository-relative artifact path: {path}",
            f"Artifact verification status: {artifact.get('status')} (verified: {str(bool(artifact.get('verified'))).lower()})",
            f"Expected SHA-256 from product manifest: {artifact.get('expected_sha256')}",
            f"Actual SHA-256 calculated from artifact bytes: {artifact.get('actual_sha256')}",
            f"Product identity SHA-256: {product_identity}",
            f"Build configuration SHA-256: {provenance.get('configuration_sha256')}",
            f"Target metadata SHA-256: {provenance.get('target_sha256')}",
            f"Pack metadata SHA-256: {provenance.get('pack_sha256')}",
            "Third-party component evidence for this artifact: "
            + (
                ", ".join(
                    f"{c['component']} ({c['classification']})" for c in sorted(components_for_artifact, key=lambda x: x["component"])
                )
                if components_for_artifact
                else "none claimed"
            ),
        ]
        if artifact.get("errors"):
            comment_lines.append("Verification issues: " + "; ".join(artifact["errors"]))
        package: Dict[str, Any] = {
            "SPDXID": artifact_id,
            "name": Path(path).name,
            "downloadLocation": NOASSERTION,
            "filesAnalyzed": False,
            "primaryPackagePurpose": _artifact_primary_purpose(str(artifact.get("kind") or ""), path),
            "licenseDeclared": NOASSERTION,
            "licenseConcluded": NOASSERTION,
            "copyrightText": NOASSERTION,
            "packageFileName": path,
            "sourceInfo": (
                f"Verified Bharat-OS product artifact '{path}' (kind: {artifact.get('kind')}); "
                f"product identity SHA-256: {product_identity}"
            ),
            "comment": "\n".join(comment_lines),
        }
        if isinstance(artifact.get("actual_sha256"), str):
            package["checksums"] = [{"algorithm": "SHA256", "checksumValue": artifact["actual_sha256"]}]
        packages.append(package)
        relationships.append(
            {
                "spdxElementId": product_package_id,
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": artifact_id,
            }
        )

    # Component packages for confirmed present components only.
    for classification in included_components:
        path = classification["component"]
        component = components_by_path.get(path, {})
        raw_package = raw_package_by_path.get(path, {})
        spdx_id = component_ids[path]
        package = {
            key: value
            for key, value in raw_package.items()
            if key not in ("SPDXID", "comment", "sourceInfo", "filesAnalyzed", "primaryPackagePurpose")
        }
        name = raw_package.get("name") or component.get("name") or path
        package["SPDXID"] = spdx_id
        package["name"] = name if isinstance(name, str) and name and name != UNKNOWN else NOASSERTION
        package.setdefault("downloadLocation", component.get("repository_url") or NOASSERTION)
        package["filesAnalyzed"] = False
        package["primaryPackagePurpose"] = "SOURCE"
        package.setdefault("licenseDeclared", NOASSERTION)
        package.setdefault("licenseConcluded", NOASSERTION)
        package.setdefault("copyrightText", NOASSERTION)
        if component.get("version") and component["version"] != UNKNOWN and "versionInfo" not in package:
            package["versionInfo"] = component["version"]
        raw_source_info = raw_package.get("sourceInfo")
        inclusion_note = (
            f"Product inclusion status: {classification['classification']}; "
            f"confidence: {classification['confidence']}; "
            f"product identity SHA-256: {product_identity}; "
            f"linked artifacts: {', '.join(classification.get('linked_artifacts', [])) or 'none'}; "
            f"packaged artifacts: {', '.join(classification.get('packaged_artifacts', [])) or 'none'}"
        )
        if isinstance(raw_source_info, str) and raw_source_info:
            package["sourceInfo"] = raw_source_info + "\n" + inclusion_note
        else:
            package["sourceInfo"] = inclusion_note
        raw_comment = raw_package.get("comment") if isinstance(raw_package.get("comment"), str) else ""
        evidence_lines = [
            f"Product inclusion status: {classification['classification']}",
            f"Product inclusion reason: {classification['classification_reason']}",
            f"Inclusion evidence confidence: {classification['confidence']}",
            f"Product: {product.get('name')} (pack: {product.get('pack')}, board: {product.get('board')}, "
            f"architecture: {product.get('architecture')}, memory model: {product.get('memory_model')}, "
            f"execution profile: {product.get('execution_profile')}, personality: {product.get('personality')})",
            f"Product identity SHA-256: {product_identity}",
            f"Build configuration SHA-256: {provenance.get('configuration_sha256')}",
            "Linked product artifacts: " + (", ".join(classification.get("linked_artifacts", [])) or "none"),
            "Packaged product artifacts: " + (", ".join(classification.get("packaged_artifacts", [])) or "none"),
        ]
        package["comment"] = (raw_comment + "\n" if raw_comment else "") + "\n".join(evidence_lines)
        packages.append(package)
        related_artifacts = sorted(
            set(classification.get("linked_artifacts", [])) | set(classification.get("packaged_artifacts", []))
        )
        for artifact_path in related_artifacts:
            artifact_id = artifact_ids.get(artifact_path)
            artifact = artifact_by_path.get(artifact_path)
            if not artifact_id or not artifact or not artifact.get("verified"):
                continue
            relationships.append(
                {
                    "spdxElementId": artifact_id,
                    "relationshipType": "CONTAINS",
                    "relatedSpdxElement": spdx_id,
                }
            )

    packages.sort(
        key=lambda item: (
            0 if item["SPDXID"] == product_package_id else 1,
            2 if any(item["SPDXID"] == cid for cid in component_ids.values()) else 1,
            item["name"],
            item["SPDXID"],
        )
    )
    relationships.sort(
        key=lambda item: (
            item["spdxElementId"],
            item["relationshipType"],
            item["relatedSpdxElement"],
        )
    )
    document: Dict[str, Any] = {
        "spdxVersion": SPDX_VERSION,
        "dataLicense": "CC0-1.0",
        "SPDXID": DOCUMENT_ID,
        "name": f"bharat-os-product-{product_slug}",
        "documentNamespace": namespace,
        "documentDescribes": [product_package_id],
        "creationInfo": {
            "created": timestamp,
            "creators": [f"Tool: {TOOL_NAME}-{TOOL_VERSION}", "Organization: Bharat-OS"],
            "comment": DISCLAIMER,
        },
        "comment": (
            f"Product-specific SPDX SBOM for Bharat-OS product '{product.get('name')}' "
            f"(pack '{product.get('pack')}', target '{product.get('target_name')}'). "
            f"Inventory status: {inventory_status}. "
            "Only evidence-confirmed present components with verified artifacts are related to product "
            "artifacts; full component classifications and uncertainty are in the companion evidence report. "
            + DISCLAIMER
        ),
        "packages": packages,
        "files": [],
        "relationships": relationships,
    }
    validation_errors = gs.validate_spdx_document(document)
    spdx_meta = {
        "document_namespace": namespace,
        "product_package_id": product_package_id,
        "artifact_ids": artifact_ids,
        "component_ids": component_ids,
        "included_components": [c["component"] for c in included_components],
        "package_count": len(packages),
        "relationship_count": len(relationships),
        "validation_errors": validation_errors,
    }
    return document, {"artifacts": artifact_ids, "components": component_ids}, spdx_meta


# ---------------------------------------------------------------------------
# Main product assessment
# ---------------------------------------------------------------------------


def assess_product(
    repo_root: Path,
    manifest_path: Path,
    repo_sbom_path: Path,
    *,
    evidence_file: Optional[Path] = None,
    compile_commands_override: Optional[Path] = None,
    linker_map_overrides: Sequence[str] = (),
    build_manifest_override: Optional[Path] = None,
    run_manifest_override: Optional[Path] = None,
    pack_report_override: Optional[Path] = None,
    footprint_report_override: Optional[Path] = None,
    advisories_arg: Optional[str] = None,
    assessment_time: dt.datetime,
    max_age_days: int = vr.DEFAULT_MAX_ADVISORY_AGE_DAYS,
    strict: bool = False,
    spdx_output_display: str = "",
    evidence_output_display: str = "",
) -> Tuple[Dict[str, Any], Dict[str, Any], Dict[str, Any], int]:
    manifest = _load_manifest(manifest_path)
    components, repo_sbom_meta, raw_repo_document, raw_package_by_path = _load_repository_inventory(
        repo_root, repo_sbom_path
    )
    components_by_path = {c["path"]: c for c in components}
    lookup_component = _lookup_component_factory(components)

    supplemental: Dict[str, Any] = {}
    supplemental_meta: Optional[Dict[str, Any]] = None
    if evidence_file is not None:
        if not evidence_file.is_file():
            raise InputError(f"supplemental evidence file does not exist: '{evidence_file}'")
        data = _read_json(evidence_file, "supplemental evidence")
        if not isinstance(data, dict):
            raise InputError("supplemental evidence JSON root must be an object")
        if "schema_version" in data and data.get("schema_version") not in (1, "1"):
            raise InputError(
                f"unsupported supplemental evidence schema_version {data.get('schema_version')!r}"
            )
        supplemental = data
        supplemental_meta = {
            "path": _display_path(evidence_file, repo_root),
            "sha256": _sha256_file(evidence_file),
            "synthetic_fixture": bool(data.get("synthetic_fixture")),
            "note": data.get("note"),
        }

    checks: List[Dict[str, Any]] = []
    conflicts: List[Dict[str, Any]] = []
    warnings: List[Dict[str, Any]] = []
    missing_evidence: List[Dict[str, Any]] = []
    unresolved_evidence: List[Dict[str, Any]] = []

    artifact_records, artifact_by_path, artifact_verification = _verify_manifest_and_artifacts(
        manifest, repo_root, checks, conflicts, warnings, missing_evidence
    )
    metadata_checks = _check_metadata_hashes(manifest, repo_root, checks, conflicts, missing_evidence)
    build_dir: Optional[Path] = None
    build_dir_display: Optional[str] = None
    execution = manifest.get("execution") if isinstance(manifest.get("execution"), dict) else {}
    raw_build_dir = execution.get("build_dir")
    if isinstance(raw_build_dir, str) and raw_build_dir.strip():
        try:
            build_dir, build_dir_display = _resolve_repo_path(raw_build_dir, repo_root, "execution.build_dir")
        except PathSafetyError as exc:
            _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
    configuration_info = _check_configuration(
        manifest, repo_root, supplemental, build_dir, checks, conflicts, warnings, missing_evidence
    )
    revision_info = _check_revision_and_dirty(
        manifest, repo_root, checks, conflicts, warnings, missing_evidence
    )

    # Standard evidence file resolution: CLI > supplemental > adjacent to manifest.
    manifest_dir = manifest_path.parent

    def _standard_path(
        cli_path: Optional[Path],
        supp_key: str,
        default_path: Optional[Path],
        label: str,
    ) -> Optional[Path]:
        if cli_path is not None:
            return cli_path
        if supp_key in supplemental and supplemental.get(supp_key):
            try:
                path, _ = _resolve_repo_path(supplemental.get(supp_key), repo_root, f"supplemental.{supp_key}")
                return path
            except PathSafetyError as exc:
                _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
                return None
        return default_path

    build_manifest_path = _standard_path(
        build_manifest_override,
        "build_manifest",
        manifest_dir / "build-manifest.json",
        "build manifest",
    )
    run_manifest_path = _standard_path(
        run_manifest_override,
        "run_manifest",
        manifest_dir / "run-manifest.json",
        "run manifest",
    )
    pack_report_path = _standard_path(
        pack_report_override,
        "pack_report",
        manifest_dir / "pack-report.json",
        "pack report",
    )
    footprint_report_path = _standard_path(
        footprint_report_override,
        "footprint_report",
        manifest_dir / "footprint-report.json",
        "footprint report",
    )
    # Optional footprint report: only record/check when present or explicitly supplied.
    build_manifest_path, build_manifest = _optional_json_from_source(
        build_manifest_path, "build_manifest", "manifest directory/CLI", checks, conflicts, missing_evidence
    )
    run_manifest_path, run_manifest = _optional_json_from_source(
        run_manifest_path, "run_manifest", "manifest directory/CLI", checks, conflicts, missing_evidence
    )
    pack_report_path, pack_report = _optional_json_from_source(
        pack_report_path, "pack_report", "manifest directory/CLI", checks, conflicts, missing_evidence
    )
    if footprint_report_override is not None or supp_key_present(supplemental, "footprint_report") or (
        footprint_report_path is not None and footprint_report_path.is_file()
    ):
        footprint_report_path, footprint_report = _optional_json_from_source(
            footprint_report_path, "footprint_report", "manifest directory/CLI", checks, conflicts, missing_evidence
        )
    else:
        if footprint_report_path is not None and not footprint_report_path.is_file():
            footprint_report_path = None
        footprint_report = None

    standard_evidence_info = _check_standard_build_evidence(
        manifest,
        repo_root,
        build_manifest_path,
        build_manifest,
        run_manifest_path,
        run_manifest,
        pack_report_path,
        pack_report,
        footprint_report_path,
        footprint_report,
        artifact_by_path,
        checks,
        conflicts,
        warnings,
        missing_evidence,
    )

    # Compile commands.
    compile_path: Optional[Path] = None
    compile_source = "discovered"
    if compile_commands_override is not None:
        compile_path, compile_source = compile_commands_override, "cli"
    elif supplemental.get("compile_commands"):
        try:
            compile_path, _ = _resolve_repo_path(
                supplemental.get("compile_commands"), repo_root, "supplemental.compile_commands"
            )
            compile_source = "supplemental"
        except PathSafetyError as exc:
            _append_unique(conflicts, {"code": "UNSAFE_PATH", "message": str(exc)})
    else:
        candidates = []
        if build_dir is not None:
            candidates.append(build_dir / "compile_commands.json")
        candidates.append(manifest_dir / "compile_commands.json")
        for candidate in candidates:
            if candidate.is_file():
                compile_path = candidate
                break
        if compile_path is None:
            compile_path = candidates[0] if candidates else (manifest_dir / "compile_commands.json")
    compile_meta, compile_commands = _load_compile_commands(
        compile_path, compile_source, checks, conflicts, missing_evidence
    )
    if isinstance(compile_meta, dict):
        compile_meta["path"] = _display_path(compile_path, repo_root) if compile_path else None
        compile_meta["source"] = compile_source
    source_index = _SourceIndex(compile_commands, repo_root) if compile_commands is not None else None
    if source_index is not None and isinstance(compile_meta, dict):
        compile_meta["resolved_source_count"] = len(source_index.parsed_commands)
        compile_meta["unresolved_source_count"] = len(source_index.unresolved_commands)

    # Supplemental archive-member mappings first, then linker maps.
    explicit_member_map, direct_archive_links, direct_archive_compiled = _normalize_archive_member_mappings(
        supplemental,
        repo_root,
        components,
        artifact_by_path,
        conflicts,
        warnings,
        unresolved_evidence,
        lookup_component,
    )
    linker_maps = _load_linker_maps(
        manifest,
        build_manifest,
        manifest_dir,
        build_dir,
        repo_root,
        linker_map_overrides,
        supplemental,
        artifact_by_path,
        checks,
        conflicts,
        warnings,
        missing_evidence,
    )

    selection_by_component = _collect_selection_evidence(
        manifest,
        supplemental,
        repo_root,
        components,
        lookup_component,
        conflicts,
        unresolved_evidence,
    )
    if unresolved_evidence:
        for item in _dedupe_sorted_dicts(unresolved_evidence):
            _append_unique(
                warnings,
                {
                    "code": "UNRESOLVED_EVIDENCE_COMPONENT",
                    "message": f"{item.get('source')}: unknown component reference {item.get('reference')!r}",
                },
            )

    # Is build evidence complete enough to support exact/verified-excluded claims?
    final_binary_artifacts = [
        artifact for artifact in artifact_records if _is_final_binary_artifact(artifact)
    ]
    map_by_artifact: Dict[str, List[Dict[str, Any]]] = {}
    for map_info in linker_maps:
        if map_info.get("exists") and map_info.get("artifact"):
            map_by_artifact.setdefault(map_info["artifact"], []).append(map_info)
    # Parse maps once for completeness/unknown-object checks; classification parses again consistently.
    temporary_member_map = explicit_member_map
    temp_source_index = source_index or _SourceIndex([], repo_root)
    map_completeness_errors: List[str] = []
    for artifact in final_binary_artifacts:
        artifact_path = artifact.get("path")
        maps_for_artifact = map_by_artifact.get(artifact_path, [])
        if not maps_for_artifact:
            map_completeness_errors.append(f"no linker map for final artifact '{artifact_path}'")
            continue
        for map_info in maps_for_artifact:
            parse = _parse_linker_map(
                map_info, temp_source_index, temporary_member_map, components_by_path
            )
            if parse["unknown_objects"]:
                map_completeness_errors.append(
                    f"linker map '{map_info.get('path')}' has unattributed objects"
                )
            if not parse["sources"] and not parse["archive_members"]:
                map_completeness_errors.append(
                    f"linker map '{map_info.get('path')}' has no attributable linked objects"
                )
    if map_completeness_errors:
        for message in sorted(set(map_completeness_errors)):
            _append_unique(
                missing_evidence,
                {"code": "LINKER_MAP_COVERAGE_INCOMPLETE", "message": message},
            )
    if not final_binary_artifacts:
        _append_unique(
            missing_evidence,
            {"code": "FINAL_ARTIFACT_MISSING", "message": "product manifest has no final code/firmware artifact"},
        )

    # Evaluate completeness after populating standard/compile/map evidence.
    hard_conflict = bool(conflicts)
    build_evidence_complete = (
        not conflicts
        and artifact_verification == "PASS"
        and bool(artifact_records)
        and bool(final_binary_artifacts)
        and isinstance(build_manifest, dict)
        and isinstance(run_manifest, dict)
        and isinstance(pack_report, dict)
        and compile_commands is not None
        and compile_meta is not None
        and len(compile_meta.get("path") or "") > 0
        and (source_index is None or not source_index.unresolved_commands)
        and not map_completeness_errors
        and configuration_info.get("state") == "MATCH"
        and revision_info.get("revision_state") in ("MATCH", "NOT_AVAILABLE_NO_GIT_REPOSITORY")
        and revision_info.get("dirty_tree_state") == "CLEAN"
        and metadata_checks.get("target_metadata", {}).get("state") == "MATCH"
        and metadata_checks.get("pack_metadata", {}).get("state") == "MATCH"
        and not missing_evidence
        and not warnings
    )
    checks.append(
        {
            "id": "build_evidence_completeness",
            "status": "PASS" if build_evidence_complete else "FAIL",
            "message": (
                "build evidence is complete and internally consistent"
                if build_evidence_complete
                else "build evidence is incomplete, stale or conflicting; exact/verified-excluded claims are limited"
            ),
        }
    )

    classifications, artifact_component_map = _classify_components(
        components,
        manifest,
        supplemental,
        repo_root,
        artifact_by_path,
        artifact_records,
        compile_meta,
        compile_commands or [],
        source_index,
        linker_maps,
        explicit_member_map,
        direct_archive_links,
        direct_archive_compiled,
        selection_by_component,
        build_evidence_complete,
        hard_conflict,
        dirty_tree=revision_info.get("dirty_tree_state") == "DIRTY",
        checks=checks,
        conflicts=conflicts,
        warnings=warnings,
        missing_evidence=missing_evidence,
        unresolved_evidence=unresolved_evidence,
    )

    # Recompute hard conflict/component conflict after classification.
    component_conflicts_exist = any(c["classification"] == CONFLICTING_EVIDENCE for c in classifications)
    class_counts = {name: 0 for name in ALL_CLASSIFICATIONS}
    for c in classifications:
        class_counts[c["classification"]] = class_counts.get(c["classification"], 0) + 1

    confirmed_present = [c["component"] for c in classifications if c["classification"] in (LINKED, PACKAGED)]
    planned_only_components = [c["component"] for c in classifications if c["classification"] == SELECTED_IN_PRODUCT_PLAN]
    unknown_components = [c["component"] for c in classifications if c["classification"] == UNKNOWN_STATUS]
    compiled_not_linked = [
        c["component"] for c in classifications if c["classification"] == COMPILED
    ]

    if conflicts or component_conflicts_exist:
        inventory_status = INVENTORY_CONFLICTING
        inventory_reason = "manifest, artifact or component evidence conflicts were detected"
        exact_verified = False
        planned_only = False
    elif build_evidence_complete and not missing_evidence and not warnings and not unknown_components and not planned_only_components:
        inventory_status = EXACT_VERIFIED
        inventory_reason = (
            "all artifacts, manifest metadata, configuration fingerprint and source revision are verified; "
            "every known component has a resolved evidence-based classification"
        )
        exact_verified = True
        planned_only = False
    elif not confirmed_present and planned_only_components:
        inventory_status = PLANNED_ONLY
        inventory_reason = (
            "no third-party component is proven present in final artifacts; only planned/selected "
            "component evidence exists, so this is not an exact binary inventory"
        )
        exact_verified = False
        planned_only = True
    else:
        inventory_status = PARTIAL
        inventory_reason = (
            "some build/link/packaging evidence is missing, incomplete or uncertain; only evidence-supported "
            "relationships are claimed"
        )
        exact_verified = False
        planned_only = False

    # Vulnerability assessment (FB-007D) after classifications exist.
    vulnerability_assessment = _build_vulnerability_assessment(
        repo_root,
        repo_sbom_path,
        advisories_arg,
        assessment_time,
        max_age_days,
        classifications,
        missing_evidence,
        conflicts,
        strict,
    )

    # Strict mode violations.
    strict_violations: List[str] = []
    if inventory_status != EXACT_VERIFIED:
        strict_violations.append(f"inventory status is {inventory_status}: {inventory_reason}")
    for conflict in sorted(conflicts, key=lambda x: (x.get("code", ""), x.get("message", ""))):
        text = f"CONFLICT [{conflict.get('code')}]: {conflict.get('message')}"
        if text not in strict_violations:
            strict_violations.append(text)
    for warning in sorted(warnings, key=lambda x: (x.get("code", ""), x.get("message", ""))):
        text = f"WARNING [{warning.get('code')}]: {warning.get('message')}"
        if text not in strict_violations:
            strict_violations.append(text)
    for missing in sorted(missing_evidence, key=lambda x: (x.get("code", ""), x.get("message", ""))):
        text = f"MISSING_EVIDENCE [{missing.get('code')}]: {missing.get('message')}"
        if text not in strict_violations:
            strict_violations.append(text)
    for c in classifications:
        if c["classification"] in (UNKNOWN_STATUS, SELECTED_IN_PRODUCT_PLAN, CONFLICTING_EVIDENCE):
            text = f"COMPONENT [{c['component']}]: classification is {c['classification']}"
            if text not in strict_violations:
                strict_violations.append(text)
    strict_violations = _dedupe_strings(strict_violations)

    hard_conflicts_for_exit = bool(conflicts) or component_conflicts_exist
    if hard_conflicts_for_exit:
        exit_code = 1
    elif strict and strict_violations:
        exit_code = 1
    else:
        exit_code = 0

    # Build SPDX document.
    product_identity = _product_identity_sha256(manifest)
    manifest_identity = manifest.get("product_identity_sha256")
    identity_matches = isinstance(manifest_identity, str) and manifest_identity == product_identity
    timestamp = vr.format_timestamp(assessment_time)
    spdx_document, id_maps, spdx_meta = _build_product_spdx(
        manifest,
        product_identity,
        identity_matches,
        timestamp,
        artifact_records,
        classifications,
        components_by_path,
        raw_package_by_path,
        inventory_status,
        build_dir_display,
        metadata_checks.get("target_metadata", {}),
        metadata_checks.get("pack_metadata", {}),
        configuration_info,
    )
    if spdx_meta["validation_errors"]:
        raise InputError(
            "generated product SPDX failed SPDX 2.3 schema/relationship validation: "
            + "; ".join(spdx_meta["validation_errors"][:10])
        )
    spdx_meta["output"] = spdx_output_display
    spdx_meta["stable_ids"] = {
        "product": spdx_meta["product_package_id"],
        "artifacts": id_maps["artifacts"],
        "components": id_maps["components"],
    }

    # Sort evidence collections deterministically.
    checks = sorted(checks, key=lambda c: (str(c.get("id")), str(c.get("status")), str(c.get("message"))))
    conflicts = sorted(conflicts, key=lambda c: (str(c.get("code")), str(c.get("message")), str(c.get("scope", ""))))
    warnings = sorted(warnings, key=lambda c: (str(c.get("code")), str(c.get("message"))))
    missing_evidence = sorted(missing_evidence, key=lambda c: (str(c.get("code")), str(c.get("message"))))

    summary = {
        "inventory_status": inventory_status,
        "inventory_status_reason": inventory_reason,
        "exact_verified": exact_verified,
        "partial": inventory_status == PARTIAL,
        "planned_only": planned_only,
        "conflicting": inventory_status == INVENTORY_CONFLICTING,
        "classification_counts": class_counts,
        "confirmed_present_components": sorted(confirmed_present),
        "compiled_not_linked_components": sorted(compiled_not_linked),
        "planned_only_components": sorted(planned_only_components),
        "verified_excluded_components": sorted(
            c["component"] for c in classifications if c["classification"] == VERIFIED_EXCLUDED
        ),
        "unknown_components": sorted(unknown_components),
        "conflicting_components": sorted(
            c["component"] for c in classifications if c["classification"] == CONFLICTING_EVIDENCE
        ),
        "artifact_count": len(artifact_records),
        "verified_artifact_count": sum(1 for a in artifact_records if a.get("verified")),
        "component_count": len(classifications),
        "included_in_product_spdx_count": len(spdx_meta["included_components"]),
        "strict_mode": strict,
        "strict_violations": strict_violations,
        "exit_code": exit_code,
        "exit_code_policy": (
            "0: no integrity conflict and (non-strict or exact-verified evidence in strict mode); "
            "1: evidence integrity conflict, or any strict-mode violation; "
            "2: fatal input/schema/SPDX validation error."
        ),
        "build_evidence_complete": build_evidence_complete,
        "synthetic_fixture": bool(
            (supplemental_meta or {}).get("synthetic_fixture")
            or manifest.get("synthetic_fixture")
            or execution.get("synthetic_fixture")
        ),
        "limitations": [
            "This is not a legal compliance certificate or a vulnerability-free guarantee.",
            "Product SPDX lists only components confirmed present (LINKED/PACKAGED) with verified artifacts; "
            "all other states are preserved in this evidence report.",
            "A compiled archive or static object is classified COMPILED, not LINKED, unless a final artifact's "
            "linker map/archive-member evidence places it in that artifact.",
            "Absence is never inferred from incomplete build logs; VERIFIED_EXCLUDED requires explicit selection "
            "evidence or complete verified build/link evidence.",
            "Existing Bharat-OS product manifests and build manifests do not yet attribute individual "
            "third-party source paths to final artifacts; this tool consumes compile_commands.json, linker maps "
            "and optional supplemental evidence. A separate builder/resolver integration PR is required for "
            "automatic production attribution in real builds.",
        ],
    }

    evidence_report: Dict[str, Any] = {
        "report_schema": REPORT_SCHEMA,
        "tool": {"name": TOOL_NAME, "version": TOOL_VERSION},
        "scope": "product-specific dependency inclusion and build evidence report",
        "disclaimer": DISCLAIMER,
        "assessment_time": timestamp,
        "synthetic_fixture": summary["synthetic_fixture"],
        "spdx_version": SPDX_VERSION,
        "inputs": {
            "manifest": {
                "path": _display_path(manifest_path, repo_root),
                "sha256": _sha256_file(manifest_path),
                "schema_version": 1,
            },
            "repository_sbom": repo_sbom_meta,
            "supplemental_evidence": supplemental_meta,
            "build_manifest": {
                "path": _display_path(build_manifest_path, repo_root) if build_manifest_path and build_manifest_path.is_file() else None,
                "sha256": _sha256_file(build_manifest_path) if build_manifest_path and build_manifest_path.is_file() else None,
            },
            "run_manifest": {
                "path": _display_path(run_manifest_path, repo_root) if run_manifest_path and run_manifest_path.is_file() else None,
                "sha256": _sha256_file(run_manifest_path) if run_manifest_path and run_manifest_path.is_file() else None,
            },
            "pack_report": {
                "path": _display_path(pack_report_path, repo_root) if pack_report_path and pack_report_path.is_file() else None,
                "sha256": _sha256_file(pack_report_path) if pack_report_path and pack_report_path.is_file() else None,
            },
            "footprint_report": {
                "path": _display_path(footprint_report_path, repo_root) if footprint_report_path and footprint_report_path.is_file() else None,
                "sha256": _sha256_file(footprint_report_path) if footprint_report_path and footprint_report_path.is_file() else None,
            },
            "compile_commands": compile_meta,
            "linker_maps": [
                {
                    "path": m.get("path"),
                    "artifact": m.get("artifact"),
                    "source": m.get("source"),
                    "exists": bool(m.get("exists")),
                    "sha256": m.get("sha256"),
                }
                for m in sorted(linker_maps, key=lambda x: (str(x.get("path")), str(x.get("artifact"))))
            ],
            "advisory_input": advisories_arg,
            "advisory_database": vulnerability_assessment.get("advisory_database"),
        },
        "product": {
            **manifest["product"],
            "product_identity_sha256": product_identity,
            "manifest_product_identity_sha256": manifest_identity,
            "product_identity_matches": identity_matches,
            "source_revision": revision_info,
            "dirty_tree": manifest["provenance"].get("dirty_tree"),
            "build_configuration_sha256": manifest["provenance"].get("configuration_sha256"),
            "build_configuration_verification": configuration_info,
            "build_dir": build_dir_display,
            "target_metadata": metadata_checks.get("target_metadata"),
            "pack_metadata": metadata_checks.get("pack_metadata"),
            "manifest_provenance": {
                key: manifest["provenance"].get(key)
                for key in (
                    "commit",
                    "dirty_tree",
                    "target_sha256",
                    "pack_sha256",
                    "configuration_sha256",
                    "pack_result_sha256",
                    "plan_sha256",
                    "toolchains",
                )
            },
            "manifest_included_components": manifest.get("included_components", []),
            "manifest_excluded_components": manifest.get("excluded_components", []),
            "execution": execution,
        },
        "verification": {
            "evidence_status": (
                "CONFLICTING"
                if inventory_status == INVENTORY_CONFLICTING
                else "VERIFIED"
                if inventory_status == EXACT_VERIFIED
                else "PARTIAL"
            ),
            "inventory_status": inventory_status,
            "inventory_status_reason": inventory_reason,
            "artifact_verification": artifact_verification,
            "build_evidence_complete": build_evidence_complete,
            "artifacts": artifact_records,
            "checks": checks,
            "conflicts": conflicts,
            "warnings": warnings,
            "missing_evidence": missing_evidence,
            "unresolved_evidence_references": _dedupe_sorted_dicts(unresolved_evidence),
            "standard_build_evidence": standard_evidence_info,
            "configuration_verification": configuration_info,
            "source_revision_verification": revision_info,
            "linker_maps": [
                {
                    "path": m.get("path"),
                    "artifact": m.get("artifact"),
                    "source": m.get("source"),
                    "exists": bool(m.get("exists")),
                    "sha256": m.get("sha256"),
                }
                for m in sorted(linker_maps, key=lambda x: (str(x.get("path")), str(x.get("artifact"))))
            ],
        },
        "artifact_component_map": artifact_component_map,
        "component_classifications": classifications,
        "vulnerability_assessment": vulnerability_assessment,
        "spdx": spdx_meta,
        "limitations": summary["limitations"],
        "summary": summary,
    }
    evidence_report = _json_safe(evidence_report)
    return spdx_document, evidence_report, spdx_meta, exit_code


def supp_key_present(supplemental: Dict[str, Any], key: str) -> bool:
    return bool(supplemental.get(key))


# ---------------------------------------------------------------------------
# Human-readable summary and CLI
# ---------------------------------------------------------------------------


def format_summary(
    evidence_report: Dict[str, Any],
    spdx_text_len: int,
    evidence_text_len: int,
    spdx_output_display: str,
    evidence_output_display: str,
) -> str:
    summary = evidence_report["summary"]
    product = evidence_report["product"]
    counts = summary["classification_counts"]
    vuln = evidence_report["vulnerability_assessment"]
    counts_vuln = vuln.get("summary", {}).get("potentially_affected_counts", {})
    lines = [
        "Bharat-OS Product-Specific SBOM and Build Dependency Evidence",
        "=============================================================",
        f"Product: {product.get('name')} (pack: {product.get('pack')}, target: {product.get('target_name')})",
        f"Architecture / board / memory model: {product.get('architecture')} / {product.get('board')} / {product.get('memory_model')}",
        f"Execution profile / personality / runtime: {product.get('execution_profile')} / {product.get('personality')} / {product.get('runtime_model')}",
        f"Product identity SHA-256: {product.get('product_identity_sha256')} (manifest match: {str(product.get('product_identity_matches')).lower()})",
        f"Source revision: {product.get('source_revision', {}).get('manifest_commit')} (state: {product.get('source_revision', {}).get('revision_state')}, dirty_tree: {product.get('source_revision', {}).get('dirty_tree_state')})",
        f"Build configuration SHA-256: {product.get('build_configuration_sha256')} (state: {product.get('build_configuration_verification', {}).get('state')})",
        f"Synthetic fixture (clearly labelled demo data): {'yes' if evidence_report.get('synthetic_fixture') else 'no'}",
        "",
        f"Inventory status: {summary['inventory_status']}",
        f"  Reason: {summary['inventory_status_reason']}",
        f"  Exact verified: {summary['exact_verified']} | Partial: {summary['partial']} | Planned-only: {summary['planned_only']} | Conflicting: {summary['conflicting']}",
        "",
        "Summary:",
        f"  Artifacts verified:                   {summary['verified_artifact_count']}/{summary['artifact_count']}",
        f"  Components classified:                {summary['component_count']}",
        f"  Included in product SPDX:             {summary['included_in_product_spdx_count']}",
        f"  LINKED:                               {counts.get(LINKED, 0)}",
        f"  PACKAGED:                             {counts.get(PACKAGED, 0)}",
        f"  COMPILED (not proven linked):         {counts.get(COMPILED, 0)}",
        f"  SELECTED_IN_PRODUCT_PLAN:             {counts.get(SELECTED_IN_PRODUCT_PLAN, 0)}",
        f"  VERIFIED_EXCLUDED:                    {counts.get(VERIFIED_EXCLUDED, 0)}",
        f"  UNKNOWN:                              {counts.get(UNKNOWN_STATUS, 0)}",
        f"  CONFLICTING_EVIDENCE:                 {counts.get(CONFLICTING_EVIDENCE, 0)}",
        "",
        f"Vulnerability assessment (FB-007D): {vuln.get('status')}",
        f"  Potentially affected confirmed present: {counts_vuln.get('confirmed_present', 0)}",
        f"  Potentially affected uncertain inclusion: {counts_vuln.get('uncertain_inclusion', 0)}",
        f"  Potentially affected verified excluded (advisory record retained): {counts_vuln.get('verified_excluded', 0)}",
        f"  TF-PSA-Crypto 1.2.0 assessed: {vuln.get('summary', {}).get('tf_psa_crypto_1_2_0_assessed')} | suppression applied: {vuln.get('summary', {}).get('tf_psa_crypto_1_2_0_suppressed')}",
        "",
        f"Conflicts: {len(evidence_report['verification']['conflicts'])} | Warnings: {len(evidence_report['verification']['warnings'])} | Missing evidence: {len(evidence_report['verification']['missing_evidence'])}",
        f"Strict mode: {summary['strict_mode']} | Strict violations: {len(summary['strict_violations'])}",
        f"Exit code: {summary['exit_code']}",
        "",
        f"Product SPDX output: {spdx_output_display} ({spdx_text_len} bytes)",
        f"Evidence report output: {evidence_output_display} ({evidence_text_len} bytes)",
        "Scope note: " + evidence_report["disclaimer"],
    ]
    return "\n".join(lines) + "\n"


def build_argument_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Generate a deterministic offline product-specific SPDX 2.3 SBOM and companion "
            "build-dependency evidence report from Bharat-OS product manifest and verified "
            "build/packaging evidence. Read-only with respect to product builder internals."
        )
    )
    parser.add_argument(
        "--repo-root",
        default=str(Path(__file__).resolve().parents[2]),
        help="Repository root override (default: inferred from this script).",
    )
    parser.add_argument("--manifest", required=True, help="Product manifest JSON path.")
    parser.add_argument("--repository-sbom", required=True, help="Repository-level SPDX 2.3 SBOM JSON path.")
    parser.add_argument(
        "--output",
        default="build/sbom/product.spdx.json",
        help="Product-specific SPDX JSON output path (default: build/sbom/product.spdx.json).",
    )
    parser.add_argument(
        "--evidence-output",
        default="build/sbom/product-evidence.json",
        help="Companion evidence report JSON output path (default: build/sbom/product-evidence.json).",
    )
    parser.add_argument("--evidence-file", help="Optional supplemental build/component evidence JSON.")
    parser.add_argument("--compile-commands", help="Optional compile_commands.json input override.")
    parser.add_argument(
        "--linker-map",
        action="append",
        default=[],
        help="Optional linker map input override; use MAP or ARTIFACT=MAP. May be repeated.",
    )
    parser.add_argument("--build-manifest", help="Optional build-manifest.json input override.")
    parser.add_argument("--run-manifest", help="Optional run-manifest.json input override.")
    parser.add_argument("--pack-report", help="Optional pack-report.json input override.")
    parser.add_argument("--footprint-report", help="Optional footprint-report.json input override.")
    parser.add_argument(
        "--advisories",
        help=(
            "Optional local OSV advisory file or directory inside the repo root for FB-007D "
            "assessment. Defaults to security/osv when present."
        ),
    )
    parser.add_argument(
        "--max-advisory-age-days",
        type=int,
        default=vr.DEFAULT_MAX_ADVISORY_AGE_DAYS,
        help="Advisory database freshness limit in days (FB-007D semantics).",
    )
    parser.add_argument(
        "--now",
        help=(
            "Deterministic assessment timestamp in RFC3339 format. SOURCE_DATE_EPOCH is also "
            "honored when --now is omitted."
        ),
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help=(
            "Exit 1 on any incomplete/stale/uncertain evidence or non-EXACT_VERIFIED inventory "
            "status, in addition to integrity conflicts."
        ),
    )
    parser.add_argument("--quiet", action="store_true", help="Do not print the human-readable summary to stderr.")
    return parser


def _write_output(output: str, text: str, repo_root: Path) -> Path:
    if output == "-":
        raise InputError("'-' is not supported for product SBOM dual-file output; supply a file path")
    path = Path(output)
    if not path.is_absolute():
        path = repo_root / path
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
    except OSError as exc:
        raise InputError(f"cannot write output '{output}': {exc}") from exc
    return path


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_argument_parser()
    args = parser.parse_args(argv)
    try:
        repo_root = Path(args.repo_root)
        if not repo_root.exists() or not repo_root.is_dir():
            raise InputError(f"repository root does not exist or is not a directory: '{args.repo_root}'")
        repo_root = repo_root.resolve()
        assessment_time = vr.resolve_assessment_time(args.now)
        if args.max_advisory_age_days < 0:
            raise InputError("--max-advisory-age-days must be zero or greater")
        manifest_path = _resolve_cli_input(args.manifest, repo_root, "--manifest")
        repo_sbom_path = _resolve_cli_input(args.repository_sbom, repo_root, "--repository-sbom")
        evidence_file = (
            _resolve_cli_input(args.evidence_file, repo_root, "--evidence-file")
            if args.evidence_file
            else None
        )
        compile_commands = (
            _resolve_cli_input(args.compile_commands, repo_root, "--compile-commands")
            if args.compile_commands
            else None
        )
        build_manifest = (
            _resolve_cli_input(args.build_manifest, repo_root, "--build-manifest")
            if args.build_manifest
            else None
        )
        run_manifest = (
            _resolve_cli_input(args.run_manifest, repo_root, "--run-manifest")
            if args.run_manifest
            else None
        )
        pack_report = (
            _resolve_cli_input(args.pack_report, repo_root, "--pack-report")
            if args.pack_report
            else None
        )
        footprint_report = (
            _resolve_cli_input(args.footprint_report, repo_root, "--footprint-report")
            if args.footprint_report
            else None
        )
        linker_map_overrides: List[str] = []
        for raw in args.linker_map or []:
            if "=" in raw and not Path(raw).exists():
                left, right = raw.split("=", 1)
                map_path = _resolve_cli_input(right, repo_root, "--linker-map")
                linker_map_overrides.append(f"{left}={map_path}")
            else:
                map_path = _resolve_cli_input(raw, repo_root, "--linker-map")
                linker_map_overrides.append(str(map_path))

        advisories_arg: Optional[str] = None
        if args.advisories is not None:
            # Keep the user string; FB-007D enforces repository-bound advisory paths.
            advisories_arg = args.advisories
        elif (repo_root / "security" / "osv").exists():
            advisories_arg = "security/osv"

        spdx_output_path = _write_output_preview(args.output, repo_root)
        evidence_output_path = _write_output_preview(args.evidence_output, repo_root)
        spdx_output_display = _display_path(spdx_output_path, repo_root)
        evidence_output_display = _display_path(evidence_output_path, repo_root)
        if spdx_output_path.resolve(strict=False) == evidence_output_path.resolve(strict=False):
            raise InputError("--output and --evidence-output must be different paths")

        spdx_document, evidence_report, spdx_meta, exit_code = assess_product(
            repo_root,
            manifest_path,
            repo_sbom_path,
            evidence_file=evidence_file,
            compile_commands_override=compile_commands,
            linker_map_overrides=linker_map_overrides,
            build_manifest_override=build_manifest,
            run_manifest_override=run_manifest,
            pack_report_override=pack_report,
            footprint_report_override=footprint_report,
            advisories_arg=advisories_arg,
            assessment_time=assessment_time,
            max_age_days=args.max_advisory_age_days,
            strict=bool(args.strict),
            spdx_output_display=spdx_output_display,
            evidence_output_display=evidence_output_display,
        )
        spdx_text = gs.serialize_sbom(spdx_document)
        evidence_text = json.dumps(evidence_report, indent=2, sort_keys=True, ensure_ascii=False) + "\n"
        _write_output(args.output, spdx_text, repo_root)
        _write_output(args.evidence_output, evidence_text, repo_root)
        if not args.quiet:
            sys.stderr.write(
                format_summary(
                    evidence_report,
                    len(spdx_text.encode("utf-8")),
                    len(evidence_text.encode("utf-8")),
                    spdx_output_display,
                    evidence_output_display,
                )
            )
        return int(evidence_report.get("summary", {}).get("exit_code", exit_code))
    except InputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2
    except vr.InputError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 2


def _write_output_preview(output: str, repo_root: Path) -> Path:
    if output == "-":
        raise InputError("'-' is not supported for product SBOM dual-file output; supply a file path")
    path = Path(output)
    if not path.is_absolute():
        path = repo_root / path
    return path.resolve(strict=False)


if __name__ == "__main__":
    raise SystemExit(main())
