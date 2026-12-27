#!/usr/bin/env python3
"""Read-only third-party source provenance and integrity verifier for Bharat-OS.

Discovers third-party components dynamically under third_party/, validates
declared provenance metadata, classifies revision immutability, and verifies
locally available original source archives via streaming SHA-256 hashing.

This tool is strictly read-only and offline:
- It never modifies repository files or third-party components.
- It never downloads files from the internet.
- It never extracts or executes source archives.
- It never invents missing checksums or substitutes a source-tree hash for an
  original archive checksum.
- A valid metadata file does not automatically establish verified source status,
  and a matching local archive checksum does not independently prove that the
  archive was published by the declared upstream project.

Exit codes:
    0: Scan completed with no blocking errors under the selected policy.
    1: Archive integrity mismatch (ARCHIVE_HASH_MISMATCH) or explicitly
       configured --strict requirements were not satisfied.
    2: Execution, CLI/mapping, metadata parsing, or filesystem error.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Set, Tuple

try:
    from verify import license_inventory as _li
except ImportError:  # pragma: no cover - direct script execution
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from verify import license_inventory as _li


SCHEMA_VERSION = "1.0"
UNKNOWN = _li.UNKNOWN
ScannerError = _li.ScannerError

# Independent evidence status codes
STATUS_METADATA_VALID = "METADATA_VALID"
STATUS_METADATA_MISSING = "METADATA_MISSING"
STATUS_METADATA_INVALID = "METADATA_INVALID"
STATUS_PLACEHOLDER_VALUE = "PLACEHOLDER_VALUE"
STATUS_IMMUTABLE_REVISION_DECLARED = "IMMUTABLE_REVISION_DECLARED"
STATUS_MUTABLE_REVISION_DECLARED = "MUTABLE_REVISION_DECLARED"
STATUS_UPSTREAM_REVISION_NOT_VERIFIED = "UPSTREAM_REVISION_NOT_VERIFIED"
STATUS_ARCHIVE_NOT_PROVIDED = "ARCHIVE_NOT_PROVIDED"
STATUS_ARCHIVE_HASH_MATCH = "ARCHIVE_HASH_MATCH"
STATUS_ARCHIVE_HASH_MISMATCH = "ARCHIVE_HASH_MISMATCH"
STATUS_ARCHIVE_HASH_NOT_DECLARED = "ARCHIVE_HASH_NOT_DECLARED"
STATUS_SCAN_ERROR = "SCAN_ERROR"

# Explicit archive verification states
ARCHIVE_STATE_NOT_PERFORMED = "NOT_PERFORMED"
ARCHIVE_STATE_MATCH = "MATCH"
ARCHIVE_STATE_MISMATCH = "MISMATCH"
ARCHIVE_STATE_ERROR = "ERROR"

DISCLAIMER = (
    "Provenance verification reports factual local repository metadata and "
    "local archive hash comparisons only. Offline verification cannot confirm "
    "that a declared revision or matching archive was published by the "
    "declared upstream project. Human review is required."
)

# Required provenance fields for strict completeness checks
STRICT_REQUIRED_FIELDS = (
    "name",
    "version",
    "repository_url",
    "revision",
    "archive_sha256",
    "vendoring_method",
    "local_patches",
)

PROVENANCE_METADATA_FILES = (
    "SOURCE.json",
    "VERSION",
    "README.bharat.md",
    "README.md",
    "PATCHES.md",
)

PLACEHOLDER_EXACT_TOKENS = frozenset(
    {
        "placeholder",
        "todo",
        "unknown",
        "tbd",
        "fixme",
        "tba",
        "n/a",
        "replace_me",
        "replace-me",
        "changeme",
    }
)

PLACEHOLDER_PREFIX_RE = re.compile(
    r"^(?:placeholder|todo|unknown|tbd|fixme)(?:[:\s_-].*)?$",
    re.IGNORECASE,
)

SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
HEX_ONLY_RE = re.compile(r"^[0-9a-fA-F]+$")
IMMUTABLE_COMMIT_RE = re.compile(r"^(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})$")
REPO_URL_RE = re.compile(
    r"^(?:https?://\S+|git://\S+|ssh://\S+|git@[^\s:]+:\S+)$",
    re.IGNORECASE,
)


def is_placeholder_value(value: str) -> bool:
    """Return True if value looks like a placeholder token (e.g. placeholder, TODO, UNKNOWN, TBD)."""
    stripped = value.strip()
    if not stripped:
        return False
    unwrapped = stripped.strip("<>[]()\"' ").strip()
    lower = unwrapped.lower()
    if lower in PLACEHOLDER_EXACT_TOKENS:
        return True
    if PLACEHOLDER_PREFIX_RE.fullmatch(unwrapped):
        return True
    return False


def is_valid_repo_url(value: str) -> bool:
    """Return True if value has a valid repository URL structure."""
    return bool(REPO_URL_RE.fullmatch(value.strip()))


def classify_revision(revision: str) -> str:
    """Classify a revision string as immutable full commit hash or mutable ref."""
    if IMMUTABLE_COMMIT_RE.fullmatch(revision.strip()):
        return STATUS_IMMUTABLE_REVISION_DECLARED
    return STATUS_MUTABLE_REVISION_DECLARED


def validate_sha256_digest(raw_value: str) -> Tuple[str, Optional[str], Optional[str]]:
    """Validate a declared SHA-256 hex digest string.

    Returns (kind, normalized_hex_or_none, error_message_or_none), where kind is
    one of: 'valid', 'placeholder', 'invalid'.
    """
    stripped = raw_value.strip()
    if is_placeholder_value(stripped):
        return "placeholder", None, f"archive_sha256 contains placeholder value '{stripped}'"
    if len(stripped) != 64 and not HEX_ONLY_RE.fullmatch(stripped):
        return (
            "invalid",
            None,
            f"archive_sha256 must be exactly 64 hexadecimal characters (got length {len(stripped)} with non-hex characters)",
        )
    if len(stripped) != 64:
        return (
            "invalid",
            None,
            f"archive_sha256 must be exactly 64 hexadecimal characters (got length {len(stripped)})",
        )
    if not SHA256_RE.fullmatch(stripped):
        return (
            "invalid",
            None,
            "archive_sha256 contains non-hexadecimal characters",
        )
    return "valid", stripped.lower(), None


def parse_archive_mapping_arg(raw_arg: str) -> Tuple[str, Path]:
    """Parse a CLI --archive COMPONENT=PATH argument."""
    if "=" not in raw_arg:
        raise ScannerError(
            f"Invalid --archive mapping '{raw_arg}': expected COMPONENT=PATH format"
        )
    comp_key, raw_path = raw_arg.split("=", 1)
    comp_key = comp_key.strip()
    raw_path = raw_path.strip()
    if not comp_key or not raw_path:
        raise ScannerError(
            f"Invalid --archive mapping '{raw_arg}': component and archive path must be non-empty"
        )
    return comp_key, Path(raw_path)


def sanitize_archive_path(archive_path: Path, repo_root: Path) -> Tuple[str, str]:
    """Return a deterministic path label without leaking machine-specific absolute paths.

    Returns (display_path, path_scope) where path_scope is 'repo' or 'external'.
    """
    if _li.is_within_repo(archive_path, repo_root):
        return _li.to_repo_rel_posix(archive_path.resolve(strict=False), repo_root), "repo"
    return archive_path.name, "external"


def parse_and_validate_source_json(
    path: Path, rel_path: str
) -> Tuple[Dict[str, Any], List[str], List[Dict[str, str]], bool, bool]:
    """Parse and strictly validate a component's SOURCE.json provenance file.

    Returns (parsed_fields, invalid_metadata, findings, had_parse_error, had_placeholder).
    """
    invalid_metadata: List[str] = []
    findings: List[Dict[str, str]] = []
    had_parse_error = False
    had_placeholder = False

    try:
        raw_text = _li.read_text_prefix(path)
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        msg = f"{rel_path}: malformed JSON ({exc.msg} at line {exc.lineno}, column {exc.colno})"
        invalid_metadata.append(msg)
        findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
        return {"source": rel_path, "valid": False}, invalid_metadata, findings, True, False
    except OSError as exc:
        msg = f"{rel_path}: unable to read file ({type(exc).__name__})"
        invalid_metadata.append(msg)
        findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel_path})
        return {"source": rel_path, "valid": False}, invalid_metadata, findings, True, False

    if not isinstance(data, dict):
        msg = f"{rel_path}: expected JSON object at root, got {type(data).__name__}"
        invalid_metadata.append(msg)
        findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
        return {"source": rel_path, "valid": False}, invalid_metadata, findings, False, False

    parsed: Dict[str, Any] = {"source": rel_path, "valid": True}

    def validate_string_field(
        aliases: Sequence[str], out_key: str, *, check_url: bool = False
    ) -> Optional[str]:
        nonlocal had_placeholder
        present_keys = [k for k in aliases if k in data]
        if not present_keys:
            return None
        fname = present_keys[0]
        val = data[fname]
        if not isinstance(val, str):
            msg = f"{rel_path}: field '{fname}' must be string, got {type(val).__name__}"
            invalid_metadata.append(msg)
            findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
            parsed["valid"] = False
            return None
        stripped = val.strip()
        if not stripped:
            msg = f"{rel_path}: field '{fname}' must be a non-empty string"
            invalid_metadata.append(msg)
            findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
            parsed["valid"] = False
            return None
        if is_placeholder_value(stripped):
            had_placeholder = True
            msg = f"{rel_path}: field '{fname}' contains placeholder value '{stripped}'"
            findings.append({"code": STATUS_PLACEHOLDER_VALUE, "message": msg, "source": rel_path})
            parsed[out_key] = stripped
            parsed[f"{out_key}_is_placeholder"] = True
            return stripped
        if check_url and not is_valid_repo_url(stripped):
            msg = f"{rel_path}: field '{fname}' is not a valid repository URL ('{stripped}')"
            invalid_metadata.append(msg)
            findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
            parsed["valid"] = False
            return None
        parsed[out_key] = stripped
        return stripped

    validate_string_field(("name",), "name")
    validate_string_field(("version",), "version")
    validate_string_field(("repository", "url", "source"), "repository_url", check_url=True)
    validate_string_field(("tag",), "tag")
    validate_string_field(("commit", "revision"), "revision")
    validate_string_field(("vendoring_method",), "vendoring_method")

    # Validate archive_sha256 specifically
    if "archive_sha256" in data:
        raw_sha = data["archive_sha256"]
        if not isinstance(raw_sha, str):
            msg = f"{rel_path}: field 'archive_sha256' must be string, got {type(raw_sha).__name__}"
            invalid_metadata.append(msg)
            findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
            parsed["valid"] = False
        elif not raw_sha.strip():
            msg = f"{rel_path}: field 'archive_sha256' must be a non-empty string"
            invalid_metadata.append(msg)
            findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path})
            parsed["valid"] = False
        else:
            sha_kind, normalized_hex, err_msg = validate_sha256_digest(raw_sha)
            parsed["archive_sha256_raw"] = raw_sha.strip()
            if sha_kind == "valid" and normalized_hex is not None:
                parsed["archive_sha256"] = normalized_hex
            elif sha_kind == "placeholder":
                had_placeholder = True
                parsed["archive_sha256_is_placeholder"] = True
                findings.append(
                    {
                        "code": STATUS_PLACEHOLDER_VALUE,
                        "message": f"{rel_path}: {err_msg}",
                        "source": rel_path,
                    }
                )
            else:
                msg = f"{rel_path}: {err_msg}"
                invalid_metadata.append(msg)
                findings.append(
                    {"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path}
                )
                parsed["valid"] = False

    # Validate local_patches
    if "local_patches" in data:
        lp = data["local_patches"]
        if isinstance(lp, list):
            valid_list = True
            for idx, item in enumerate(lp):
                if isinstance(item, str):
                    if not item.strip():
                        valid_list = False
                        msg = f"{rel_path}: field 'local_patches[{idx}]' must be non-empty"
                        invalid_metadata.append(msg)
                        findings.append(
                            {"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path}
                        )
                    elif is_placeholder_value(item):
                        had_placeholder = True
                        findings.append(
                            {
                                "code": STATUS_PLACEHOLDER_VALUE,
                                "message": f"{rel_path}: field 'local_patches[{idx}]' contains placeholder value '{item.strip()}'",
                                "source": rel_path,
                            }
                        )
                elif not isinstance(item, dict):
                    valid_list = False
                    msg = f"{rel_path}: field 'local_patches[{idx}]' must be string or object, got {type(item).__name__}"
                    invalid_metadata.append(msg)
                    findings.append(
                        {"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path}
                    )
            if valid_list:
                parsed["local_patches"] = lp
            else:
                parsed["valid"] = False
        elif isinstance(lp, str):
            stripped_lp = lp.strip()
            if not stripped_lp:
                msg = f"{rel_path}: field 'local_patches' must be non-empty when string"
                invalid_metadata.append(msg)
                findings.append(
                    {"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path}
                )
                parsed["valid"] = False
            else:
                if is_placeholder_value(stripped_lp):
                    had_placeholder = True
                    findings.append(
                        {
                            "code": STATUS_PLACEHOLDER_VALUE,
                            "message": f"{rel_path}: field 'local_patches' contains placeholder value '{stripped_lp}'",
                            "source": rel_path,
                        }
                    )
                parsed["local_patches"] = stripped_lp
        elif isinstance(lp, bool):
            parsed["local_patches"] = lp
        else:
            msg = f"{rel_path}: field 'local_patches' must be list, string, or boolean, got {type(lp).__name__}"
            invalid_metadata.append(msg)
            findings.append(
                {"code": STATUS_METADATA_INVALID, "message": msg, "source": rel_path}
            )
            parsed["valid"] = False

    return parsed, invalid_metadata, findings, had_parse_error, had_placeholder


def verify_component(
    component_dir: Path,
    scan_root_rel: str,
    repo_root: Path,
    archive_path: Optional[Path] = None,
) -> Tuple[Dict[str, Any], bool, bool]:
    """Verify provenance metadata and optional local archive for one component.

    Returns (component_report, had_execution_error, had_integrity_mismatch).
    """
    comp_rel = _li.to_repo_rel_posix(component_dir, repo_root)
    comp_name = component_dir.name

    statuses: Set[str] = set()
    findings: List[Dict[str, str]] = []
    evidence_sources: List[str] = []
    missing_metadata: List[str] = []
    invalid_metadata: List[str] = []
    had_execution_error = False
    had_integrity_mismatch = False

    def safe_metadata_file(filename: str) -> Optional[Path]:
        candidate = component_dir / filename
        if candidate.is_symlink() and not _li.is_within_repo(candidate, repo_root):
            rel = _li.to_repo_rel_posix(candidate, repo_root)
            findings.append(
                {
                    "code": "SYMLINK_ESCAPES_REPO",
                    "message": f"{rel}: skipped metadata symlink resolving outside repository root",
                    "source": rel,
                }
            )
            return None
        try:
            if candidate.is_file():
                return candidate
        except OSError as exc:
            nonlocal had_execution_error
            rel = _li.to_repo_rel_posix(candidate, repo_root)
            msg = f"{rel}: unable to inspect metadata file ({type(exc).__name__})"
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})
            had_execution_error = True
        return None

    # 1. Discover and parse provenance metadata files
    source_json_data: Dict[str, Any] = {}
    version_file_data: Dict[str, Any] = {}
    readme_bharat_data: Dict[str, Any] = {}
    readme_data: Dict[str, Any] = {}
    patches_md_data: Dict[str, Any] = {}

    source_json_path = safe_metadata_file("SOURCE.json")
    has_source_json = source_json_path is not None
    had_placeholder = False

    if source_json_path is not None:
        sj_rel = _li.to_repo_rel_posix(source_json_path, repo_root)
        evidence_sources.append(sj_rel)
        (
            source_json_data,
            sj_invalid,
            sj_findings,
            sj_parse_err,
            sj_placeholder,
        ) = parse_and_validate_source_json(source_json_path, sj_rel)
        invalid_metadata.extend(sj_invalid)
        findings.extend(sj_findings)
        if sj_parse_err:
            had_execution_error = True
        if sj_placeholder:
            had_placeholder = True
    else:
        statuses.add(STATUS_METADATA_MISSING)
        missing_metadata.append("SOURCE.json")
        findings.append(
            {
                "code": STATUS_METADATA_MISSING,
                "message": f"{comp_rel}: SOURCE.json provenance metadata file is missing",
                "source": comp_rel,
            }
        )

    version_path = safe_metadata_file("VERSION")
    if version_path is not None:
        v_rel = _li.to_repo_rel_posix(version_path, repo_root)
        evidence_sources.append(v_rel)
        try:
            lines = [
                ln.strip()
                for ln in _li.read_text_prefix(version_path, 4096).splitlines()
                if ln.strip()
            ]
            if lines:
                version_file_data = {"source": v_rel, "version": lines[0]}
                if is_placeholder_value(lines[0]):
                    had_placeholder = True
                    findings.append(
                        {
                            "code": STATUS_PLACEHOLDER_VALUE,
                            "message": f"{v_rel}: VERSION contains placeholder value '{lines[0]}'",
                            "source": v_rel,
                        }
                    )
            else:
                msg = f"{v_rel}: VERSION file is empty"
                invalid_metadata.append(msg)
                findings.append({"code": STATUS_METADATA_INVALID, "message": msg, "source": v_rel})
        except OSError as exc:
            msg = f"{v_rel}: unable to read VERSION ({type(exc).__name__})"
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": v_rel})
            had_execution_error = True

    readme_bharat_path = safe_metadata_file("README.bharat.md")
    if readme_bharat_path is not None:
        rb_rel = _li.to_repo_rel_posix(readme_bharat_path, repo_root)
        evidence_sources.append(rb_rel)
        try:
            readme_bharat_data = _li.parse_readme_metadata(readme_bharat_path, rb_rel)
        except OSError as exc:
            msg = f"{rb_rel}: unable to read README.bharat.md ({type(exc).__name__})"
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rb_rel})
            had_execution_error = True

    readme_path = safe_metadata_file("README.md")
    if readme_path is not None:
        rm_rel = _li.to_repo_rel_posix(readme_path, repo_root)
        evidence_sources.append(rm_rel)
        try:
            readme_data = _li.parse_readme_metadata(readme_path, rm_rel)
        except OSError as exc:
            msg = f"{rm_rel}: unable to read README.md ({type(exc).__name__})"
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rm_rel})
            had_execution_error = True

    patches_path = safe_metadata_file("PATCHES.md")
    if patches_path is not None:
        pm_rel = _li.to_repo_rel_posix(patches_path, repo_root)
        evidence_sources.append(pm_rel)
        try:
            patches_md_data = _li.parse_patches_md(patches_path, pm_rel)
        except OSError as exc:
            msg = f"{pm_rel}: unable to read PATCHES.md ({type(exc).__name__})"
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": pm_rel})
            had_execution_error = True

    evidence_sources.sort()

    # 2. Resolve provenance fields with explicit source attribution (never invent values)
    def pick_field(candidates: Sequence[Tuple[Optional[str], str]]) -> Dict[str, str]:
        for val, src in candidates:
            if isinstance(val, str) and val.strip():
                return {"value": val.strip(), "source": src}
        return {"value": UNKNOWN, "source": UNKNOWN}

    sj_src = source_json_data.get("source", UNKNOWN)
    vf_src = version_file_data.get("source", UNKNOWN)
    rb_src = readme_bharat_data.get("source", UNKNOWN)
    rm_src = readme_data.get("source", UNKNOWN)
    pm_src = patches_md_data.get("source", UNKNOWN)

    resolved_name = pick_field(
        [
            (source_json_data.get("name"), sj_src),
            (comp_name, comp_rel),
        ]
    )
    resolved_version = pick_field(
        [
            (source_json_data.get("version"), sj_src),
            (version_file_data.get("version"), vf_src),
            (readme_bharat_data.get("version"), rb_src),
            (readme_data.get("version"), rm_src),
        ]
    )
    resolved_url = pick_field(
        [
            (source_json_data.get("repository_url"), sj_src),
            (readme_bharat_data.get("repository_url"), rb_src),
            (readme_data.get("repository_url"), rm_src),
        ]
    )
    resolved_tag = pick_field([(source_json_data.get("tag"), sj_src)])
    resolved_revision = pick_field(
        [
            (source_json_data.get("revision"), sj_src),
            (readme_bharat_data.get("revision"), rb_src),
            (readme_data.get("revision"), rm_src),
        ]
    )
    resolved_vendoring_method = pick_field(
        [(source_json_data.get("vendoring_method"), sj_src)]
    )

    if "local_patches" in source_json_data:
        resolved_local_patches: Dict[str, Any] = {
            "value": source_json_data["local_patches"],
            "source": sj_src,
        }
    elif patches_md_data:
        resolved_local_patches = {
            "value": patches_md_data.get("summary", UNKNOWN),
            "has_local_patches": patches_md_data.get("has_local_patches"),
            "source": pm_src,
        }
    else:
        resolved_local_patches = {"value": UNKNOWN, "source": UNKNOWN}

    # Track missing provenance fields
    field_presence = {
        "name": "name" in source_json_data,
        "version": resolved_version["value"] != UNKNOWN,
        "repository_url": resolved_url["value"] != UNKNOWN,
        "tag": resolved_tag["value"] != UNKNOWN,
        "revision": resolved_revision["value"] != UNKNOWN,
        "archive_sha256": "archive_sha256" in source_json_data,
        "vendoring_method": resolved_vendoring_method["value"] != UNKNOWN,
        "local_patches": resolved_local_patches["value"] != UNKNOWN,
    }
    for field_name, present in field_presence.items():
        if not present:
            # Avoid duplicate reporting when archive_sha256 is present as placeholder or invalid
            if field_name == "archive_sha256" and "archive_sha256_raw" in source_json_data:
                continue
            missing_metadata.append(field_name)

    # Check version consistency between SOURCE.json and VERSION when both exist
    if (
        "version" in source_json_data
        and "version" in version_file_data
        and source_json_data["version"] != version_file_data["version"]
    ):
        findings.append(
            {
                "code": "VERSION_MISMATCH_ACROSS_FILES",
                "message": (
                    f"{comp_rel}: SOURCE.json version '{source_json_data['version']}' "
                    f"differs from VERSION file '{version_file_data['version']}'"
                ),
                "source": comp_rel,
            }
        )

    # 3. Metadata validity & placeholder statuses
    if invalid_metadata:
        statuses.add(STATUS_METADATA_INVALID)
    if had_placeholder:
        statuses.add(STATUS_PLACEHOLDER_VALUE)
    if (
        has_source_json
        and STATUS_METADATA_INVALID not in statuses
        and STATUS_PLACEHOLDER_VALUE not in statuses
        and STATUS_SCAN_ERROR not in statuses
    ):
        statuses.add(STATUS_METADATA_VALID)

    # 4. Revision immutability classification (never assume upstream verification)
    rev_val = resolved_revision["value"]
    tag_val = resolved_tag["value"]
    if rev_val != UNKNOWN and not source_json_data.get("revision_is_placeholder", False):
        rev_status = classify_revision(rev_val)
        statuses.add(rev_status)
        statuses.add(STATUS_UPSTREAM_REVISION_NOT_VERIFIED)
        if rev_status == STATUS_MUTABLE_REVISION_DECLARED:
            findings.append(
                {
                    "code": STATUS_MUTABLE_REVISION_DECLARED,
                    "message": (
                        f"{comp_rel}: declared revision '{rev_val}' is not a full "
                        "40- or 64-character immutable commit identifier"
                    ),
                    "source": resolved_revision["source"],
                }
            )
        findings.append(
            {
                "code": STATUS_UPSTREAM_REVISION_NOT_VERIFIED,
                "message": (
                    f"{comp_rel}: declared revision '{rev_val}' has not been "
                    "verified against the upstream repository (offline verifier)"
                ),
                "source": resolved_revision["source"],
            }
        )
    elif tag_val != UNKNOWN and not source_json_data.get("tag_is_placeholder", False):
        statuses.add(STATUS_MUTABLE_REVISION_DECLARED)
        statuses.add(STATUS_UPSTREAM_REVISION_NOT_VERIFIED)
        findings.append(
            {
                "code": STATUS_MUTABLE_REVISION_DECLARED,
                "message": (
                    f"{comp_rel}: only mutable tag '{tag_val}' is declared without "
                    "an immutable commit identifier"
                ),
                "source": resolved_tag["source"],
            }
        )
        findings.append(
            {
                "code": STATUS_UPSTREAM_REVISION_NOT_VERIFIED,
                "message": (
                    f"{comp_rel}: declared tag '{tag_val}' has not been verified "
                    "against the upstream repository (offline verifier)"
                ),
                "source": resolved_tag["source"],
            }
        )

    # 5. Expected archive SHA-256 and local archive verification
    expected_sha256: Optional[str] = source_json_data.get("archive_sha256")
    declared_sha256_display: str
    if expected_sha256 is not None:
        declared_sha256_display = expected_sha256
    elif "archive_sha256_raw" in source_json_data:
        declared_sha256_display = source_json_data["archive_sha256_raw"]
        statuses.add(STATUS_ARCHIVE_HASH_NOT_DECLARED)
    else:
        declared_sha256_display = UNKNOWN
        statuses.add(STATUS_ARCHIVE_HASH_NOT_DECLARED)

    archive_verification: Dict[str, Any] = {
        "state": ARCHIVE_STATE_NOT_PERFORMED,
        "archive_provided": archive_path is not None,
        "archive_path": None,
        "archive_path_scope": None,
        "archive_size_bytes": None,
        "expected_archive_sha256": declared_sha256_display,
        "calculated_archive_sha256": None,
    }

    if archive_path is None:
        statuses.add(STATUS_ARCHIVE_NOT_PROVIDED)
        findings.append(
            {
                "code": STATUS_ARCHIVE_NOT_PROVIDED,
                "message": f"{comp_rel}: local source archive not provided; archive verification NOT_PERFORMED",
                "source": comp_rel,
            }
        )
    else:
        display_archive, path_scope = sanitize_archive_path(archive_path, repo_root)
        archive_verification["archive_path"] = display_archive
        archive_verification["archive_path_scope"] = path_scope

        if not archive_path.exists():
            statuses.add(STATUS_SCAN_ERROR)
            archive_verification["state"] = ARCHIVE_STATE_ERROR
            had_execution_error = True
            findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{comp_rel}: mapped local archive '{display_archive}' does not exist",
                    "source": display_archive,
                }
            )
        elif not archive_path.is_file():
            statuses.add(STATUS_SCAN_ERROR)
            archive_verification["state"] = ARCHIVE_STATE_ERROR
            had_execution_error = True
            findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{comp_rel}: mapped local archive '{display_archive}' is not a regular file",
                    "source": display_archive,
                }
            )
        else:
            try:
                calc_sha256, size_bytes = _li.sha256_file(archive_path)
            except OSError as exc:
                statuses.add(STATUS_SCAN_ERROR)
                archive_verification["state"] = ARCHIVE_STATE_ERROR
                had_execution_error = True
                findings.append(
                    {
                        "code": STATUS_SCAN_ERROR,
                        "message": f"{comp_rel}: unable to read mapped archive '{display_archive}' ({type(exc).__name__})",
                        "source": display_archive,
                    }
                )
            else:
                archive_verification["calculated_archive_sha256"] = calc_sha256
                archive_verification["archive_size_bytes"] = size_bytes

                if expected_sha256 is None:
                    archive_verification["state"] = ARCHIVE_STATE_NOT_PERFORMED
                    findings.append(
                        {
                            "code": STATUS_ARCHIVE_HASH_NOT_DECLARED,
                            "message": (
                                f"{comp_rel}: local archive '{display_archive}' hashed "
                                f"(sha256={calc_sha256}), but no valid expected archive_sha256 is declared"
                            ),
                            "source": display_archive,
                        }
                    )
                elif calc_sha256 == expected_sha256:
                    statuses.add(STATUS_ARCHIVE_HASH_MATCH)
                    archive_verification["state"] = ARCHIVE_STATE_MATCH
                    findings.append(
                        {
                            "code": "ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN",
                            "message": (
                                f"{comp_rel}: local archive checksum matches declared archive_sha256, "
                                "but checksum equality alone does not prove upstream publication"
                            ),
                            "source": display_archive,
                        }
                    )
                else:
                    statuses.add(STATUS_ARCHIVE_HASH_MISMATCH)
                    archive_verification["state"] = ARCHIVE_STATE_MISMATCH
                    had_integrity_mismatch = True
                    findings.append(
                        {
                            "code": STATUS_ARCHIVE_HASH_MISMATCH,
                            "message": (
                                f"{comp_rel}: archive SHA-256 mismatch for '{display_archive}' "
                                f"(expected {expected_sha256}, calculated {calc_sha256})"
                            ),
                            "source": display_archive,
                        }
                    )

    # Sort all collections deterministically
    missing_metadata = sorted(set(missing_metadata))
    invalid_metadata = sorted(set(invalid_metadata))
    findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))
    sorted_statuses = sorted(statuses)

    component_report: Dict[str, Any] = {
        "component": comp_name,
        "scan_root": scan_root_rel,
        "path": comp_rel,
        "statuses": sorted_statuses,
        "provenance": {
            "name": resolved_name,
            "version": resolved_version,
            "repository_url": resolved_url,
            "tag": resolved_tag,
            "revision": resolved_revision,
            "vendoring_method": resolved_vendoring_method,
            "local_patches": resolved_local_patches,
        },
        "archive_verification": archive_verification,
        "evidence_sources": evidence_sources,
        "missing_metadata": missing_metadata,
        "invalid_metadata": invalid_metadata,
        "findings": findings,
    }
    return component_report, had_execution_error, had_integrity_mismatch


def evaluate_strict_violations(component_report: Dict[str, Any]) -> List[str]:
    """Return sorted list of strict-mode violation reasons for a component."""
    reasons: Set[str] = set()
    st = set(component_report["statuses"])

    if STATUS_METADATA_MISSING in st:
        reasons.add(STATUS_METADATA_MISSING)
    if STATUS_METADATA_INVALID in st:
        reasons.add(STATUS_METADATA_INVALID)
    if STATUS_PLACEHOLDER_VALUE in st:
        reasons.add(STATUS_PLACEHOLDER_VALUE)
    if STATUS_METADATA_VALID not in st:
        reasons.add("METADATA_NOT_VALID")

    missing = set(component_report["missing_metadata"])
    for req_field in STRICT_REQUIRED_FIELDS:
        if req_field in missing:
            reasons.add(f"MISSING_REQUIRED_FIELD:{req_field}")

    if STATUS_MUTABLE_REVISION_DECLARED in st:
        reasons.add(STATUS_MUTABLE_REVISION_DECLARED)
    if STATUS_IMMUTABLE_REVISION_DECLARED not in st:
        reasons.add("IMMUTABLE_REVISION_NOT_DECLARED")

    if STATUS_ARCHIVE_HASH_MISMATCH in st:
        reasons.add(STATUS_ARCHIVE_HASH_MISMATCH)
    elif STATUS_ARCHIVE_HASH_NOT_DECLARED in st:
        reasons.add(STATUS_ARCHIVE_HASH_NOT_DECLARED)
    if STATUS_ARCHIVE_NOT_PROVIDED in st:
        reasons.add(STATUS_ARCHIVE_NOT_PROVIDED)
    if STATUS_ARCHIVE_HASH_MATCH not in st:
        reasons.add("ARCHIVE_NOT_VERIFIED")

    return sorted(reasons)


def discover_components(
    repo_root_resolved: Path, directories: Sequence[str]
) -> Tuple[List[Tuple[str, str, str, Path]], List[str], List[Dict[str, str]], bool]:
    """Discover third-party component directories dynamically under the requested roots.

    Returns (discovered_list, scanned_roots, top_level_findings, had_error),
    where each item in discovered_list is (scan_root_rel, comp_name, comp_rel, comp_path).
    """
    discovered: List[Tuple[str, str, str, Path]] = []
    scanned_roots: List[str] = []
    top_level_findings: List[Dict[str, str]] = []
    had_error = False
    seen_root_paths: Set[Path] = set()

    for raw_dir in directories:
        candidate = Path(raw_dir)
        target_dir = candidate if candidate.is_absolute() else repo_root_resolved / candidate

        if not _li.is_within_repo(target_dir, repo_root_resolved):
            had_error = True
            norm_src = Path(raw_dir).as_posix()
            top_level_findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"Target directory resolves outside repository root: {norm_src}",
                    "source": norm_src,
                }
            )
            continue

        target_resolved = target_dir.resolve()
        rel_root = _li.to_repo_rel_posix(target_resolved, repo_root_resolved)

        if target_resolved in seen_root_paths:
            continue
        seen_root_paths.add(target_resolved)

        if not target_resolved.exists():
            had_error = True
            top_level_findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{rel_root}: directory does not exist",
                    "source": rel_root,
                }
            )
            continue

        if not target_resolved.is_dir():
            had_error = True
            top_level_findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{rel_root}: path is not a directory",
                    "source": rel_root,
                }
            )
            continue

        try:
            with os.scandir(target_resolved) as it:
                entries = sorted(list(it), key=lambda e: e.name)
        except OSError as exc:
            had_error = True
            top_level_findings.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{rel_root}: unable to read directory ({type(exc).__name__})",
                    "source": rel_root,
                }
            )
            continue

        scanned_roots.append(rel_root)

        for entry in entries:
            entry_path = Path(entry.path)
            entry_rel = _li.to_repo_rel_posix(entry_path, repo_root_resolved)
            if entry.is_symlink() and not _li.is_within_repo(entry_path, repo_root_resolved):
                top_level_findings.append(
                    {
                        "code": "SYMLINK_ESCAPES_REPO",
                        "message": f"{entry_rel}: skipped component symlink resolving outside repository root",
                        "source": entry_rel,
                    }
                )
                continue
            try:
                is_dir = entry_path.is_dir()
            except OSError as exc:
                had_error = True
                top_level_findings.append(
                    {
                        "code": STATUS_SCAN_ERROR,
                        "message": f"{entry_rel}: unable to inspect entry ({type(exc).__name__})",
                        "source": entry_rel,
                    }
                )
                continue

            if not is_dir or _li.is_excluded_dir(entry.name) or entry.name.startswith("."):
                continue

            discovered.append((rel_root, entry.name, entry_rel, entry_path))

    discovered.sort(key=lambda item: (item[0], item[1], item[2]))
    scanned_roots.sort()
    return discovered, scanned_roots, top_level_findings, had_error


def run_verification(
    repo_root: Path,
    directories: Sequence[str] = ("third_party",),
    archive_mappings: Sequence[Tuple[str, Path]] = (),
) -> Tuple[Dict[str, Any], bool, bool]:
    """Run provenance and archive integrity verification across discovered components.

    Returns (report_dict, had_execution_error, had_integrity_mismatch).
    """
    if not repo_root.exists() or not repo_root.is_dir():
        raise ScannerError(f"Repository root does not exist or is not a directory: {repo_root}")

    repo_root_resolved = repo_root.resolve()
    discovered, scanned_roots, top_level_findings, had_execution_error = discover_components(
        repo_root_resolved, directories
    )

    # Resolve --archive component mappings against discovered components
    resolved_archives: Dict[str, Path] = {}
    for comp_key, archive_path in archive_mappings:
        norm_key = comp_key.replace("\\", "/").strip("/")
        exact_path_matches = [item for item in discovered if item[2] == norm_key]
        if exact_path_matches:
            matches = exact_path_matches
        else:
            matches = [item for item in discovered if item[1] == norm_key]

        if not matches:
            had_execution_error = True
            top_level_findings.append(
                {
                    "code": "UNKNOWN_COMPONENT_MAPPING",
                    "message": f"Archive mapping target '{comp_key}' does not match any discovered component",
                    "source": comp_key,
                }
            )
            continue

        if len(matches) > 1:
            had_execution_error = True
            match_paths = ", ".join(item[2] for item in matches)
            top_level_findings.append(
                {
                    "code": "AMBIGUOUS_COMPONENT_MAPPING",
                    "message": (
                        f"Archive mapping target '{comp_key}' is ambiguous "
                        f"(matches: {match_paths}); specify full repo-relative path"
                    ),
                    "source": comp_key,
                }
            )
            continue

        target_rel = matches[0][2]
        if target_rel in resolved_archives:
            had_execution_error = True
            top_level_findings.append(
                {
                    "code": "AMBIGUOUS_COMPONENT_MAPPING",
                    "message": f"Duplicate archive mapping specified for component '{target_rel}'",
                    "source": target_rel,
                }
            )
            continue

        resolved_archives[target_rel] = archive_path

    components: List[Dict[str, Any]] = []
    had_integrity_mismatch = False

    for scan_root_rel, _comp_name, comp_rel, comp_path in discovered:
        comp_report, comp_exec_err, comp_mismatch = verify_component(
            comp_path,
            scan_root_rel,
            repo_root_resolved,
            archive_path=resolved_archives.get(comp_rel),
        )
        if comp_exec_err:
            had_execution_error = True
        if comp_mismatch:
            had_integrity_mismatch = True
        components.append(comp_report)

    components.sort(key=lambda item: (item["scan_root"], item["component"], item["path"]))
    top_level_findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))

    # Strict mode violations
    strict_violations: List[Dict[str, Any]] = []
    for comp in components:
        reasons = evaluate_strict_violations(comp)
        if reasons:
            strict_violations.append(
                {
                    "component": comp["component"],
                    "path": comp["path"],
                    "reasons": reasons,
                }
            )

    # Aggregate status counts
    all_status_codes = (
        STATUS_METADATA_VALID,
        STATUS_METADATA_MISSING,
        STATUS_METADATA_INVALID,
        STATUS_PLACEHOLDER_VALUE,
        STATUS_IMMUTABLE_REVISION_DECLARED,
        STATUS_MUTABLE_REVISION_DECLARED,
        STATUS_UPSTREAM_REVISION_NOT_VERIFIED,
        STATUS_ARCHIVE_NOT_PROVIDED,
        STATUS_ARCHIVE_HASH_MATCH,
        STATUS_ARCHIVE_HASH_MISMATCH,
        STATUS_ARCHIVE_HASH_NOT_DECLARED,
        STATUS_SCAN_ERROR,
    )
    status_counts = {
        code: sum(1 for c in components if code in c["statuses"])
        for code in all_status_codes
    }
    total_findings = sum(len(c["findings"]) for c in components) + len(top_level_findings)

    report: Dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "disclaimer": DISCLAIMER,
        "scanned_directories": scanned_roots,
        "strict_mode_policy": {
            "required_fields": list(STRICT_REQUIRED_FIELDS),
            "requires_immutable_revision": True,
            "requires_archive_hash_match": True,
            "violations": strict_violations,
        },
        "summary": {
            "component_count": len(components),
            "status_counts": status_counts,
            "archive_verified_count": status_counts[STATUS_ARCHIVE_HASH_MATCH],
            "archive_mismatch_count": status_counts[STATUS_ARCHIVE_HASH_MISMATCH],
            "archive_not_performed_count": sum(
                1
                for c in components
                if c["archive_verification"]["state"] == ARCHIVE_STATE_NOT_PERFORMED
            ),
            "top_level_error_count": len(top_level_findings),
            "findings_requiring_review_count": total_findings,
        },
        "top_level_findings": top_level_findings,
        "components": components,
    }
    return report, had_execution_error, had_integrity_mismatch


def format_json(report: Dict[str, Any]) -> str:
    """Serialize report to deterministic JSON without timestamps or host paths."""
    return json.dumps(report, indent=2, sort_keys=True) + "\n"


def format_text(report: Dict[str, Any]) -> str:
    """Format report as deterministic human-readable plain text."""
    s = report["summary"]
    sc = s["status_counts"]
    lines: List[str] = [
        "Bharat-OS Third-Party Source Provenance and Integrity Report",
        "============================================================",
        f"Disclaimer: {report['disclaimer']}",
        f"Scanned directories: {', '.join(report['scanned_directories']) or '(none)'}",
        "",
        "Summary:",
        f"  Components discovered:          {s['component_count']}",
        f"  METADATA_VALID:                 {sc[STATUS_METADATA_VALID]}",
        f"  METADATA_MISSING:               {sc[STATUS_METADATA_MISSING]}",
        f"  METADATA_INVALID:               {sc[STATUS_METADATA_INVALID]}",
        f"  PLACEHOLDER_VALUE:              {sc[STATUS_PLACEHOLDER_VALUE]}",
        f"  IMMUTABLE_REVISION_DECLARED:    {sc[STATUS_IMMUTABLE_REVISION_DECLARED]}",
        f"  MUTABLE_REVISION_DECLARED:      {sc[STATUS_MUTABLE_REVISION_DECLARED]}",
        f"  UPSTREAM_REVISION_NOT_VERIFIED: {sc[STATUS_UPSTREAM_REVISION_NOT_VERIFIED]}",
        f"  ARCHIVE_HASH_MATCH:             {sc[STATUS_ARCHIVE_HASH_MATCH]}",
        f"  ARCHIVE_HASH_MISMATCH:          {sc[STATUS_ARCHIVE_HASH_MISMATCH]}",
        f"  ARCHIVE_NOT_PROVIDED:           {sc[STATUS_ARCHIVE_NOT_PROVIDED]}",
        f"  ARCHIVE_HASH_NOT_DECLARED:      {sc[STATUS_ARCHIVE_HASH_NOT_DECLARED]}",
        f"  Archive verification NOT_PERF:  {s['archive_not_performed_count']}",
        f"  SCAN_ERROR:                     {sc[STATUS_SCAN_ERROR]}",
        f"  Findings requiring review:      {s['findings_requiring_review_count']}",
    ]

    if report["top_level_findings"]:
        lines.append("")
        lines.append("Top-Level Findings:")
        for finding in report["top_level_findings"]:
            lines.append(f"  - [{finding['code']}] {finding['message']}")

    for comp in report["components"]:
        p = comp["provenance"]
        av = comp["archive_verification"]
        lines.extend(
            [
                "",
                f"Component: {comp['component']} ({comp['path']})",
                f"  Statuses:            {', '.join(comp['statuses'])}",
                f"  Declared name:       {p['name']['value']} (source={p['name']['source']})",
                f"  Declared source URL: {p['repository_url']['value']} (source={p['repository_url']['source']})",
                f"  Version:             {p['version']['value']} (source={p['version']['source']})",
                f"  Tag:                 {p['tag']['value']} (source={p['tag']['source']})",
                f"  Revision:            {p['revision']['value']} (source={p['revision']['source']})",
                f"  Vendoring method:    {p['vendoring_method']['value']} (source={p['vendoring_method']['source']})",
                f"  Local patches:       {p['local_patches']['value']} (source={p['local_patches']['source']})",
                f"  Expected SHA-256:    {av['expected_archive_sha256']}",
                f"  Calculated SHA-256:  {av['calculated_archive_sha256'] or 'N/A'}",
                f"  Archive verification:{' '}{av['state']}"
                + (f" ({av['archive_path']})" if av["archive_path"] else ""),
                f"  Evidence sources:    {', '.join(comp['evidence_sources']) or '(none)'}",
            ]
        )
        if comp["missing_metadata"]:
            lines.append(f"  Missing metadata:    {', '.join(comp['missing_metadata'])}")
        if comp["invalid_metadata"]:
            lines.append("  Invalid metadata:")
            for err in comp["invalid_metadata"]:
                lines.append(f"    - {err}")
        if comp["findings"]:
            lines.append("  Findings requiring human review:")
            for finding in comp["findings"]:
                lines.append(f"    - [{finding['code']}] {finding['message']}")

    return "\n".join(lines) + "\n"


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="source_provenance.py",
        description=(
            "Read-only, offline third-party source provenance and local archive "
            "integrity verifier for Bharat-OS."
        ),
        epilog=(
            "Exit codes: "
            "0 = scan completed with no blocking errors under selected policy; "
            "1 = archive checksum mismatch or --strict requirements not satisfied; "
            "2 = execution, CLI/mapping, metadata parsing, or filesystem error."
        ),
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=_li.default_repo_root(),
        help="Path to the repository root (default: inferred Bharat-OS root).",
    )
    parser.add_argument(
        "--directory",
        action="append",
        dest="directories",
        default=None,
        help=(
            "Third-party directory to scan relative to --repo-root. "
            "May be repeated. Defaults to 'third_party'."
        ),
    )
    parser.add_argument(
        "--archive",
        action="append",
        dest="archives",
        default=None,
        metavar="COMPONENT=PATH",
        help=(
            "Explicit mapping from a discovered component name (or repo-relative path) "
            "to a locally available original source archive. May be repeated."
        ),
    )
    parser.add_argument(
        "--format",
        choices=("text", "json"),
        default="text",
        help="Deterministic output format (default: text).",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help=(
            "Require complete valid provenance metadata, an immutable declared "
            "revision, and a matching local source archive checksum for every component."
        ),
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return int(exc.code) if isinstance(exc.code, int) else 2

    directories = args.directories if args.directories else ["third_party"]

    archive_mappings: List[Tuple[str, Path]] = []
    try:
        for raw_mapping in args.archives or ():
            archive_mappings.append(parse_archive_mapping_arg(raw_mapping))
        report, had_execution_error, had_integrity_mismatch = run_verification(
            args.repo_root,
            directories=directories,
            archive_mappings=archive_mappings,
        )
    except ScannerError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2
    except Exception as exc:  # pragma: no cover - defensive top-level guard
        print(f"Verifier execution error: {type(exc).__name__}: {exc}", file=sys.stderr)
        return 2

    if args.format == "json":
        output = format_json(report)
    else:
        output = format_text(report)

    sys.stdout.write(output)

    if had_execution_error:
        return 2
    if had_integrity_mismatch:
        return 1
    if args.strict and report["strict_mode_policy"]["violations"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
