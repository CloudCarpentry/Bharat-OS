#!/usr/bin/env python3
"""Read-only third-party source provenance and integrity verifier for Bharat-OS.

Discovers third-party components dynamically under third_party/, validates
declared provenance metadata, classifies revision immutability, verifies
locally available original source archives via streaming SHA-256 hashing,
compares vendored trees against matching archives, and validates structured
local patch records and optional patch-file checksums.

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
import fnmatch
import hashlib
import json
import os
import re
import sys
import tarfile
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
STATUS_LOCAL_PATCHES_DECLARED = "LOCAL_PATCHES_DECLARED"
STATUS_PATCH_HASH_MATCH = "PATCH_HASH_MATCH"
STATUS_PATCH_HASH_MISMATCH = "PATCH_HASH_MISMATCH"
STATUS_PATCH_CHECKSUM_MISSING = "PATCH_CHECKSUM_MISSING"
STATUS_PATCH_FILE_MISSING = "PATCH_FILE_MISSING"
STATUS_PATCH_RECORD_MISMATCH = "PATCH_RECORD_MISMATCH"
STATUS_TREE_MATCH_CLEAN = "TREE_MATCH_CLEAN"
STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS = "TREE_MATCH_WITH_LOCAL_MODIFICATIONS"
STATUS_TREE_MISMATCH = "TREE_MISMATCH"
STATUS_UNEXPECTED_VENDOR_MODIFICATION = "UNEXPECTED_VENDOR_MODIFICATION"
STATUS_UNEXPECTED_VENDOR_ADDITION = "UNEXPECTED_VENDOR_ADDITION"
STATUS_VENDORED_SOURCE_MISSING = "VENDORED_SOURCE_MISSING"
STATUS_SCAN_ERROR = "SCAN_ERROR"

# Explicit archive verification states
ARCHIVE_STATE_NOT_PERFORMED = "NOT_PERFORMED"
ARCHIVE_STATE_MATCH = "MATCH"
ARCHIVE_STATE_MISMATCH = "MISMATCH"
ARCHIVE_STATE_ERROR = "ERROR"

# Explicit vendored-tree comparison states
TREE_STATE_NOT_PERFORMED = "NOT_PERFORMED"
TREE_STATE_MATCH = "MATCH"
TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS = "MATCH_WITH_LOCAL_MODIFICATIONS"
TREE_STATE_MISMATCH = "MISMATCH"
TREE_STATE_ERROR = "ERROR"

# Explicit component verification status values
VERIFICATION_ERROR = "ERROR"
VERIFICATION_METADATA_INCOMPLETE = "METADATA_INCOMPLETE"
VERIFICATION_PATCH_MISMATCH = "PATCH_VERIFICATION_FAILED"
VERIFICATION_PATCH_INCOMPLETE = "PATCH_VERIFICATION_INCOMPLETE"
VERIFICATION_ARCHIVE_MISMATCH = "ARCHIVE_CHECKSUM_MISMATCH"
VERIFICATION_TREE_MISMATCH = "SOURCE_TREE_MISMATCH"
VERIFICATION_TREE_CLEAN = "SOURCE_TREE_VERIFIED_CLEAN"
VERIFICATION_TREE_WITH_MODIFICATIONS = "SOURCE_TREE_VERIFIED_WITH_LOCAL_MODIFICATIONS"
VERIFICATION_ARCHIVE_ONLY = "ARCHIVE_CHECKSUM_MATCHED_ONLY"
VERIFICATION_ARCHIVE_NOT_VERIFIED = "ARCHIVE_NOT_VERIFIED"
VERIFICATION_UNVERIFIED = "UNVERIFIED"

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
WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")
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


def normalize_manifest_path(raw: Any, field_name: str) -> str:
    """Normalize a manifest path or glob pattern to safe POSIX form.

    Accepts Windows or POSIX separators. Rejects absolute paths, drive-qualified
    paths, UNC paths, empty paths, and any '..' segment.
    """
    if not isinstance(raw, str):
        raise ValueError(f"{field_name} must be string, got {type(raw).__name__}")
    cleaned = raw.strip().replace("\\", "/")
    if not cleaned:
        raise ValueError(f"{field_name} must not be empty")
    if cleaned.startswith("/") or cleaned.startswith("//"):
        raise ValueError(f"{field_name} must be relative: {raw!r}")
    if WINDOWS_DRIVE_RE.match(cleaned):
        raise ValueError(f"{field_name} must not be drive-qualified: {raw!r}")
    parts: List[str] = []
    for part in cleaned.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            raise ValueError(f"{field_name} must not contain '..': {raw!r}")
        parts.append(part)
    if not parts:
        raise ValueError(f"{field_name} must not resolve to an empty path")
    return "/".join(parts)


def summarize_paths(paths: Sequence[str], limit: int = 20) -> str:
    """Return a deterministic, bounded path summary for findings."""
    ordered = sorted(paths)
    if len(ordered) <= limit:
        return ", ".join(ordered)
    shown = ", ".join(ordered[:limit])
    return f"{shown}, ... ({len(ordered)} total)"


def read_archive_manifest(archive_path: Path) -> Dict[str, str]:
    """Read a tar archive in memory and return {archive-relative path: sha256}.

    The archive is never extracted to disk. A single common top-level directory
    (as produced by GitHub release tarballs) is stripped. Symlink, hardlink,
    device, and other non-regular entries are rejected.
    """
    try:
        with tarfile.open(archive_path, "r:*") as tf:
            regular: List[Tuple[str, tarfile.TarInfo]] = []
            for member in tf.getmembers():
                if member.isdir():
                    continue
                if not member.isfile():
                    raise ValueError(
                        f"archive contains unsupported non-regular member {member.name!r}"
                    )
                try:
                    normalized = normalize_manifest_path(
                        member.name, "archive member path"
                    )
                except ValueError as exc:
                    raise ValueError(str(exc)) from exc
                regular.append((normalized, member))

            if not regular:
                raise ValueError("archive contains no regular files")

            first_components = {name.split("/", 1)[0] for name, _ in regular}
            if len(first_components) == 1 and all("/" in name for name, _ in regular):
                prefix = next(iter(first_components)) + "/"
                regular = [(name[len(prefix):], member) for name, member in regular]

            manifest: Dict[str, str] = {}
            for name, member in sorted(regular, key=lambda item: item[0]):
                if name in manifest:
                    raise ValueError(f"archive contains duplicate member path {name!r}")
                handle = tf.extractfile(member)
                if handle is None:
                    raise ValueError(f"unable to read archive member {name!r}")
                hasher = hashlib.sha256()
                with handle:
                    while True:
                        chunk = handle.read(_li.HASH_CHUNK_BYTES)
                        if not chunk:
                            break
                        hasher.update(chunk)
                manifest[name] = hasher.hexdigest()
            return manifest
    except (tarfile.TarError, OSError) as exc:
        raise ValueError(f"unable to read source archive: {type(exc).__name__}: {exc}") from exc


def read_vendored_tree_manifest(root: Path) -> Dict[str, str]:
    """Return {vendored-root-relative path: sha256} for regular files under root."""
    if not root.exists() or not root.is_dir():
        raise ValueError(f"vendored source root does not exist or is not a directory: {root.as_posix()}")
    manifest: Dict[str, str] = {}
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for dirname in dirnames:
            candidate = Path(dirpath) / dirname
            if candidate.is_symlink():
                raise ValueError(
                    f"vendored source tree contains symbolic link directory: {candidate.relative_to(root).as_posix()}"
                )
        for filename in filenames:
            candidate = Path(dirpath) / filename
            rel = candidate.relative_to(root).as_posix()
            if candidate.is_symlink():
                raise ValueError(f"vendored source tree contains symbolic link: {rel}")
            if not candidate.is_file():
                continue
            try:
                digest, _size = _li.sha256_file(candidate)
            except OSError as exc:
                raise ValueError(
                    f"unable to read vendored source file {rel!r}: {type(exc).__name__}"
                ) from exc
            manifest[rel] = digest
    return manifest


def determine_verification_status(
    statuses: Set[str], tree_verification: Dict[str, Any]
) -> str:
    """Derive one deterministic component-level verification status."""
    st = set(statuses)
    if STATUS_SCAN_ERROR in st or tree_verification.get("state") == TREE_STATE_ERROR:
        return VERIFICATION_ERROR
    if STATUS_PATCH_HASH_MISMATCH in st or STATUS_PATCH_FILE_MISSING in st:
        return VERIFICATION_PATCH_MISMATCH
    if STATUS_ARCHIVE_HASH_MISMATCH in st:
        return VERIFICATION_ARCHIVE_MISMATCH
    if STATUS_TREE_MISMATCH in st:
        return VERIFICATION_TREE_MISMATCH
    if (
        STATUS_METADATA_MISSING in st
        or STATUS_METADATA_INVALID in st
        or STATUS_PLACEHOLDER_VALUE in st
    ):
        return VERIFICATION_METADATA_INCOMPLETE
    if STATUS_PATCH_CHECKSUM_MISSING in st:
        return VERIFICATION_PATCH_INCOMPLETE
    tree_state = tree_verification.get("state")
    if tree_state == TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS:
        return VERIFICATION_TREE_WITH_MODIFICATIONS
    if tree_state == TREE_STATE_MATCH:
        return VERIFICATION_TREE_CLEAN
    if STATUS_ARCHIVE_HASH_MATCH in st:
        return VERIFICATION_ARCHIVE_ONLY
    if STATUS_ARCHIVE_NOT_PROVIDED in st or STATUS_ARCHIVE_HASH_NOT_DECLARED in st:
        return VERIFICATION_ARCHIVE_NOT_VERIFIED
    return VERIFICATION_UNVERIFIED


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
    validate_string_field(("archive_url",), "archive_url", check_url=True)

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

    def record_invalid(message: str) -> None:
        invalid_metadata.append(message)
        findings.append(
            {"code": STATUS_METADATA_INVALID, "message": message, "source": rel_path}
        )
        parsed["valid"] = False

    # Validate optional source tree comparison settings
    if "source_comparison" in data:
        sc = data["source_comparison"]
        if not isinstance(sc, dict):
            record_invalid(
                f"{rel_path}: field 'source_comparison' must be object, got {type(sc).__name__}"
            )
        else:
            allowed_sc_keys = {"vendored_root", "excluded_paths"}
            unknown_sc = sorted(set(sc.keys()) - allowed_sc_keys)
            if unknown_sc:
                record_invalid(
                    f"{rel_path}: field 'source_comparison' has unsupported key(s): {', '.join(unknown_sc)}"
                )
            normalized_sc: Dict[str, Any] = {}
            if "vendored_root" not in sc:
                record_invalid(
                    f"{rel_path}: field 'source_comparison.vendored_root' is required"
                )
            else:
                try:
                    normalized_sc["vendored_root"] = normalize_manifest_path(
                        sc["vendored_root"], "source_comparison.vendored_root"
                    )
                except ValueError as exc:
                    record_invalid(f"{rel_path}: {exc}")
            raw_excluded = sc.get("excluded_paths", [])
            if not isinstance(raw_excluded, list):
                record_invalid(
                    f"{rel_path}: field 'source_comparison.excluded_paths' must be a list"
                )
            else:
                excluded_paths: List[str] = []
                for eidx, raw_pattern in enumerate(raw_excluded):
                    try:
                        excluded_paths.append(
                            normalize_manifest_path(
                                raw_pattern,
                                f"source_comparison.excluded_paths[{eidx}]",
                            )
                        )
                    except ValueError as exc:
                        record_invalid(f"{rel_path}: {exc}")
                normalized_sc["excluded_paths"] = sorted(set(excluded_paths))
            if parsed["valid"]:
                parsed["source_comparison"] = normalized_sc

    # Validate local_patches (legacy strings/booleans plus structured records)
    if "local_patches" in data:
        lp = data["local_patches"]
        if isinstance(lp, list):
            valid_list = True
            normalized_patches: List[Any] = []
            seen_patch_ids: Set[str] = set()
            for idx, item in enumerate(lp):
                if isinstance(item, str):
                    if not item.strip():
                        valid_list = False
                        msg = f"{rel_path}: field 'local_patches[{idx}]' must be non-empty"
                        record_invalid(msg)
                    elif is_placeholder_value(item):
                        had_placeholder = True
                        findings.append(
                            {
                                "code": STATUS_PLACEHOLDER_VALUE,
                                "message": f"{rel_path}: field 'local_patches[{idx}]' contains placeholder value '{item.strip()}'",
                                "source": rel_path,
                            }
                        )
                        normalized_patches.append(item)
                    else:
                        normalized_patches.append(item)
                elif isinstance(item, dict):
                    item_ok = True
                    normalized_item: Dict[str, Any] = {}
                    pid = item.get("id")
                    if not isinstance(pid, str) or not pid.strip():
                        item_ok = False
                        record_invalid(
                            f"{rel_path}: field 'local_patches[{idx}].id' must be a non-empty string"
                        )
                    else:
                        pid_clean = pid.strip()
                        if is_placeholder_value(pid_clean):
                            item_ok = False
                            record_invalid(
                                f"{rel_path}: field 'local_patches[{idx}].id' contains placeholder value '{pid_clean}'"
                            )
                        elif pid_clean in seen_patch_ids:
                            item_ok = False
                            record_invalid(
                                f"{rel_path}: duplicate local patch id '{pid_clean}'"
                            )
                        else:
                            seen_patch_ids.add(pid_clean)
                            normalized_item["id"] = pid_clean
                    for text_field in ("purpose", "upstream_status"):
                        if text_field in item:
                            raw_text = item[text_field]
                            if not isinstance(raw_text, str) or not raw_text.strip():
                                item_ok = False
                                record_invalid(
                                    f"{rel_path}: field 'local_patches[{idx}].{text_field}' must be a non-empty string"
                                )
                            elif is_placeholder_value(raw_text):
                                item_ok = False
                                record_invalid(
                                    f"{rel_path}: field 'local_patches[{idx}].{text_field}' contains placeholder value '{raw_text.strip()}'"
                                )
                            else:
                                normalized_item[text_field] = raw_text.strip()
                    for path_list_field in ("modified_files", "added_files"):
                        if path_list_field in item:
                            raw_list = item[path_list_field]
                            if not isinstance(raw_list, list):
                                item_ok = False
                                record_invalid(
                                    f"{rel_path}: field 'local_patches[{idx}].{path_list_field}' must be a list"
                                )
                            else:
                                normalized_paths: List[str] = []
                                for pidx, raw_path in enumerate(raw_list):
                                    try:
                                        normalized_paths.append(
                                            normalize_manifest_path(
                                                raw_path,
                                                f"local_patches[{idx}].{path_list_field}[{pidx}]",
                                            )
                                        )
                                    except ValueError as exc:
                                        item_ok = False
                                        record_invalid(f"{rel_path}: {exc}")
                                normalized_item[path_list_field] = sorted(
                                    set(normalized_paths)
                                )
                    patch_file_raw = item.get("patch_file")
                    if patch_file_raw is not None:
                        try:
                            normalized_item["patch_file"] = normalize_manifest_path(
                                patch_file_raw,
                                f"local_patches[{idx}].patch_file",
                            )
                        except ValueError as exc:
                            item_ok = False
                            record_invalid(f"{rel_path}: {exc}")
                    patch_sha_raw = item.get("patch_sha256")
                    if patch_sha_raw is not None:
                        if not isinstance(patch_sha_raw, str) or not patch_sha_raw.strip():
                            item_ok = False
                            record_invalid(
                                f"{rel_path}: field 'local_patches[{idx}].patch_sha256' must be a non-empty string"
                            )
                        else:
                            kind, normalized_hex, err_msg = validate_sha256_digest(
                                patch_sha_raw
                            )
                            if kind == "valid" and normalized_hex is not None:
                                normalized_item["patch_sha256"] = normalized_hex
                            else:
                                item_ok = False
                                record_invalid(
                                    f"{rel_path}: field 'local_patches[{idx}].patch_sha256': {err_msg}"
                                )
                    if "patch_sha256" in normalized_item and "patch_file" not in normalized_item:
                        item_ok = False
                        record_invalid(
                            f"{rel_path}: field 'local_patches[{idx}].patch_sha256' requires 'patch_file'"
                        )
                    if not item_ok:
                        valid_list = False
                    else:
                        normalized_patches.append(normalized_item)
                else:
                    valid_list = False
                    msg = f"{rel_path}: field 'local_patches[{idx}]' must be string or object, got {type(item).__name__}"
                    record_invalid(msg)
            if valid_list:
                parsed["local_patches"] = normalized_patches
            else:
                parsed["valid"] = False
        elif isinstance(lp, str):
            stripped_lp = lp.strip()
            if not stripped_lp:
                msg = f"{rel_path}: field 'local_patches' must be non-empty when string"
                record_invalid(msg)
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
            record_invalid(msg)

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

    # 2a. Verify structured local patch records and optional patch files
    local_patch_records: List[Dict[str, Any]] = []
    raw_patches = source_json_data.get("local_patches")
    if isinstance(raw_patches, list):
        for item in raw_patches:
            if not isinstance(item, dict):
                continue
            record: Dict[str, Any] = {
                "id": item.get("id"),
                "purpose": item.get("purpose"),
                "upstream_status": item.get("upstream_status"),
                "modified_files": list(item.get("modified_files", [])),
                "added_files": list(item.get("added_files", [])),
                "patch_file": item.get("patch_file"),
                "patch_sha256": item.get("patch_sha256"),
                "patch_verification": {
                    "state": "NOT_APPLICABLE",
                    "calculated_sha256": None,
                },
            }
            patch_file = item.get("patch_file")
            if isinstance(patch_file, str):
                patch_path = component_dir / patch_file
                if not _li.is_within_repo(patch_path, component_dir) or not _li.is_within_repo(
                    patch_path, repo_root
                ):
                    msg = (
                        f"{comp_rel}: declared patch file '{patch_file}' escapes the "
                        "component directory"
                    )
                    statuses.add(STATUS_METADATA_INVALID)
                    invalid_metadata.append(msg)
                    findings.append(
                        {"code": STATUS_METADATA_INVALID, "message": msg, "source": comp_rel}
                    )
                    record["patch_verification"]["state"] = "INVALID_PATH"
                elif not patch_path.exists() or not patch_path.is_file():
                    statuses.add(STATUS_PATCH_FILE_MISSING)
                    record["patch_verification"]["state"] = "MISSING"
                    had_integrity_mismatch = True
                    findings.append(
                        {
                            "code": STATUS_PATCH_FILE_MISSING,
                            "message": f"{comp_rel}: declared patch file '{patch_file}' does not exist",
                            "source": comp_rel,
                        }
                    )
                else:
                    try:
                        calc_patch_sha, _patch_size = _li.sha256_file(patch_path)
                    except OSError as exc:
                        statuses.add(STATUS_SCAN_ERROR)
                        record["patch_verification"]["state"] = "ERROR"
                        had_execution_error = True
                        findings.append(
                            {
                                "code": STATUS_SCAN_ERROR,
                                "message": f"{comp_rel}: unable to read patch file '{patch_file}' ({type(exc).__name__})",
                                "source": comp_rel,
                            }
                        )
                    else:
                        record["patch_verification"]["calculated_sha256"] = calc_patch_sha
                        expected_patch_sha = item.get("patch_sha256")
                        if not isinstance(expected_patch_sha, str):
                            statuses.add(STATUS_PATCH_CHECKSUM_MISSING)
                            record["patch_verification"]["state"] = "CHECKSUM_MISSING"
                            findings.append(
                                {
                                    "code": STATUS_PATCH_CHECKSUM_MISSING,
                                    "message": f"{comp_rel}: patch file '{patch_file}' has no declared patch_sha256",
                                    "source": comp_rel,
                                }
                            )
                        elif calc_patch_sha == expected_patch_sha:
                            statuses.add(STATUS_PATCH_HASH_MATCH)
                            record["patch_verification"]["state"] = "MATCH"
                        else:
                            statuses.add(STATUS_PATCH_HASH_MISMATCH)
                            record["patch_verification"]["state"] = "MISMATCH"
                            had_integrity_mismatch = True
                            findings.append(
                                {
                                    "code": STATUS_PATCH_HASH_MISMATCH,
                                    "message": (
                                        f"{comp_rel}: patch file '{patch_file}' SHA-256 mismatch "
                                        f"(declared {expected_patch_sha}, calculated {calc_patch_sha})"
                                    ),
                                    "source": comp_rel,
                                }
                            )
            local_patch_records.append(record)
    local_patch_records.sort(
        key=lambda item: (str(item.get("id") or ""), str(item.get("patch_file") or ""))
    )
    if local_patch_records:
        statuses.add(STATUS_LOCAL_PATCHES_DECLARED)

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
    resolved_archive_url = pick_field(
        [(source_json_data.get("archive_url"), sj_src)]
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

    # 6. Compare the vendored source tree with the matching upstream archive.
    declared_modified: Set[str] = set()
    declared_added: Set[str] = set()
    for record in local_patch_records:
        declared_modified.update(record.get("modified_files", []))
        declared_added.update(record.get("added_files", []))

    tree_verification: Dict[str, Any] = {
        "state": TREE_STATE_NOT_PERFORMED,
        "vendored_root": None,
        "upstream_file_count": None,
        "vendored_file_count": None,
        "identical_file_count": None,
        "modified_files": [],
        "added_files": [],
        "missing_files": [],
        "excluded_files": [],
        "excluded_patterns": [],
        "unexpected_modified_files": [],
        "unexpected_added_files": [],
        "declared_modified_files": sorted(declared_modified),
        "declared_added_files": sorted(declared_added),
        "stale_declared_modified_files": [],
        "stale_declared_added_files": [],
    }
    source_comparison = source_json_data.get("source_comparison")
    if isinstance(source_comparison, dict):
        vendored_root_rel = str(source_comparison.get("vendored_root", "upstream"))
        excluded_patterns = list(source_comparison.get("excluded_paths", []))
        tree_verification["vendored_root"] = vendored_root_rel
        tree_verification["excluded_patterns"] = excluded_patterns

        if archive_path is not None and archive_verification["state"] == ARCHIVE_STATE_MATCH:
            try:
                archive_manifest = read_archive_manifest(archive_path)
                vendored_manifest = read_vendored_tree_manifest(
                    component_dir / vendored_root_rel
                )
            except ValueError as exc:
                tree_verification["state"] = TREE_STATE_ERROR
                statuses.add(STATUS_SCAN_ERROR)
                had_execution_error = True
                findings.append(
                    {
                        "code": STATUS_SCAN_ERROR,
                        "message": f"{comp_rel}: source tree comparison failed: {exc}",
                        "source": comp_rel,
                    }
                )
            else:
                archive_paths = set(archive_manifest)
                vendored_paths = set(vendored_manifest)
                common_paths = archive_paths & vendored_paths
                identical_files = sorted(
                    path for path in common_paths if archive_manifest[path] == vendored_manifest[path]
                )
                modified_files = sorted(
                    path for path in common_paths if archive_manifest[path] != vendored_manifest[path]
                )
                added_files = sorted(vendored_paths - archive_paths)
                archive_only = sorted(archive_paths - vendored_paths)
                excluded_files = [
                    path
                    for path in archive_only
                    if any(fnmatch.fnmatchcase(path, pattern) for pattern in excluded_patterns)
                ]
                excluded_set = set(excluded_files)
                missing_files = [path for path in archive_only if path not in excluded_set]
                unexpected_modified = sorted(set(modified_files) - declared_modified)
                unexpected_added = sorted(set(added_files) - declared_added)
                stale_modified = sorted(declared_modified - set(modified_files))
                stale_added = sorted(declared_added - set(added_files))

                tree_verification.update(
                    {
                        "upstream_file_count": len(archive_paths),
                        "vendored_file_count": len(vendored_paths),
                        "identical_file_count": len(identical_files),
                        "modified_files": modified_files,
                        "added_files": added_files,
                        "missing_files": missing_files,
                        "excluded_files": excluded_files,
                        "unexpected_modified_files": unexpected_modified,
                        "unexpected_added_files": unexpected_added,
                        "stale_declared_modified_files": stale_modified,
                        "stale_declared_added_files": stale_added,
                    }
                )

                mismatch_found = False
                if missing_files:
                    mismatch_found = True
                    statuses.add(STATUS_VENDORED_SOURCE_MISSING)
                    statuses.add(STATUS_TREE_MISMATCH)
                    had_integrity_mismatch = True
                    findings.append(
                        {
                            "code": STATUS_VENDORED_SOURCE_MISSING,
                            "message": (
                                f"{comp_rel}: {len(missing_files)} upstream file(s) are absent from "
                                "the vendored tree and not covered by declared exclusions: "
                                f"{summarize_paths(missing_files)}"
                            ),
                            "source": comp_rel,
                        }
                    )
                if unexpected_modified:
                    mismatch_found = True
                    statuses.add(STATUS_UNEXPECTED_VENDOR_MODIFICATION)
                    statuses.add(STATUS_TREE_MISMATCH)
                    had_integrity_mismatch = True
                    findings.append(
                        {
                            "code": STATUS_UNEXPECTED_VENDOR_MODIFICATION,
                            "message": (
                                f"{comp_rel}: {len(unexpected_modified)} modified vendored file(s) "
                                "are not declared in local_patches: "
                                f"{summarize_paths(unexpected_modified)}"
                            ),
                            "source": comp_rel,
                        }
                    )
                if unexpected_added:
                    mismatch_found = True
                    statuses.add(STATUS_UNEXPECTED_VENDOR_ADDITION)
                    statuses.add(STATUS_TREE_MISMATCH)
                    had_integrity_mismatch = True
                    findings.append(
                        {
                            "code": STATUS_UNEXPECTED_VENDOR_ADDITION,
                            "message": (
                                f"{comp_rel}: {len(unexpected_added)} added vendored file(s) "
                                "are not declared in local_patches: "
                                f"{summarize_paths(unexpected_added)}"
                            ),
                            "source": comp_rel,
                        }
                    )
                if stale_modified or stale_added:
                    mismatch_found = True
                    statuses.add(STATUS_PATCH_RECORD_MISMATCH)
                    statuses.add(STATUS_TREE_MISMATCH)
                    had_integrity_mismatch = True
                    stale_paths = sorted(set(stale_modified) | set(stale_added))
                    findings.append(
                        {
                            "code": STATUS_PATCH_RECORD_MISMATCH,
                            "message": (
                                f"{comp_rel}: {len(stale_paths)} declared patch path(s) show no "
                                "matching change against the upstream archive: "
                                f"{summarize_paths(stale_paths)}"
                            ),
                            "source": comp_rel,
                        }
                    )

                if mismatch_found:
                    tree_verification["state"] = TREE_STATE_MISMATCH
                elif modified_files or added_files:
                    tree_verification["state"] = TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS
                    statuses.add(STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS)
                    findings.append(
                        {
                            "code": "LOCAL_MODIFICATIONS_DECLARED",
                            "message": (
                                f"{comp_rel}: vendored tree matches the declared archive with "
                                f"{len(modified_files)} modified file(s) and "
                                f"{len(added_files)} added file(s), all declared in local_patches"
                            ),
                            "source": comp_rel,
                        }
                    )
                else:
                    tree_verification["state"] = TREE_STATE_MATCH
                    statuses.add(STATUS_TREE_MATCH_CLEAN)

    # Sort all collections deterministically
    missing_metadata = sorted(set(missing_metadata))
    invalid_metadata = sorted(set(invalid_metadata))
    findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))
    sorted_statuses = sorted(statuses)
    verification_status = determine_verification_status(statuses, tree_verification)

    component_report: Dict[str, Any] = {
        "component": comp_name,
        "scan_root": scan_root_rel,
        "path": comp_rel,
        "statuses": sorted_statuses,
        "verification_status": verification_status,
        "provenance": {
            "name": resolved_name,
            "version": resolved_version,
            "repository_url": resolved_url,
            "archive_url": resolved_archive_url,
            "tag": resolved_tag,
            "revision": resolved_revision,
            "vendoring_method": resolved_vendoring_method,
            "local_patches": resolved_local_patches,
            "local_patch_records": local_patch_records,
            "source_comparison": source_json_data.get("source_comparison", {}),
        },
        "archive_verification": archive_verification,
        "tree_verification": tree_verification,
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

    for status_code in (
        STATUS_PATCH_HASH_MISMATCH,
        STATUS_PATCH_FILE_MISSING,
        STATUS_PATCH_CHECKSUM_MISSING,
        STATUS_PATCH_RECORD_MISMATCH,
        STATUS_TREE_MISMATCH,
        STATUS_UNEXPECTED_VENDOR_MODIFICATION,
        STATUS_UNEXPECTED_VENDOR_ADDITION,
        STATUS_VENDORED_SOURCE_MISSING,
    ):
        if status_code in st:
            reasons.add(status_code)

    if component_report.get("provenance", {}).get("source_comparison"):
        tree_state = component_report.get("tree_verification", {}).get("state")
        if tree_state not in (
            TREE_STATE_MATCH,
            TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS,
        ):
            reasons.add("SOURCE_TREE_NOT_VERIFIED")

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
        STATUS_LOCAL_PATCHES_DECLARED,
        STATUS_PATCH_HASH_MATCH,
        STATUS_PATCH_HASH_MISMATCH,
        STATUS_PATCH_CHECKSUM_MISSING,
        STATUS_PATCH_FILE_MISSING,
        STATUS_PATCH_RECORD_MISMATCH,
        STATUS_TREE_MATCH_CLEAN,
        STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS,
        STATUS_TREE_MISMATCH,
        STATUS_UNEXPECTED_VENDOR_MODIFICATION,
        STATUS_UNEXPECTED_VENDOR_ADDITION,
        STATUS_VENDORED_SOURCE_MISSING,
        STATUS_SCAN_ERROR,
    )
    status_counts = {
        code: sum(1 for c in components if code in c["statuses"])
        for code in all_status_codes
    }
    verification_status_counts: Dict[str, int] = {}
    for comp in components:
        vs = str(comp.get("verification_status", VERIFICATION_UNVERIFIED))
        verification_status_counts[vs] = verification_status_counts.get(vs, 0) + 1
    total_findings = sum(len(c["findings"]) for c in components) + len(top_level_findings)

    summary: Dict[str, Any] = {
        "component_count": len(components),
        "status_counts": status_counts,
        "verification_status_counts": dict(sorted(verification_status_counts.items())),
        "archive_verified_count": status_counts[STATUS_ARCHIVE_HASH_MATCH],
        "archive_mismatch_count": status_counts[STATUS_ARCHIVE_HASH_MISMATCH],
        "archive_not_performed_count": sum(
            1
            for c in components
            if c["archive_verification"]["state"] == ARCHIVE_STATE_NOT_PERFORMED
        ),
        "source_tree_verified_clean_count": sum(
            1 for c in components if c.get("tree_verification", {}).get("state") == TREE_STATE_MATCH
        ),
        "source_tree_verified_with_modifications_count": sum(
            1
            for c in components
            if c.get("tree_verification", {}).get("state")
            == TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS
        ),
        "source_tree_mismatch_count": sum(
            1 for c in components if c.get("tree_verification", {}).get("state") == TREE_STATE_MISMATCH
        ),
        "declared_local_patch_count": sum(
            len(c.get("provenance", {}).get("local_patch_records", [])) for c in components
        ),
        "modified_vendored_file_count": sum(
            len(c.get("tree_verification", {}).get("modified_files", [])) for c in components
        ),
        "added_vendored_file_count": sum(
            len(c.get("tree_verification", {}).get("added_files", [])) for c in components
        ),
        "missing_vendored_file_count": sum(
            len(c.get("tree_verification", {}).get("missing_files", [])) for c in components
        ),
        "excluded_vendored_file_count": sum(
            len(c.get("tree_verification", {}).get("excluded_files", [])) for c in components
        ),
        "unexpected_modification_count": sum(
            len(c.get("tree_verification", {}).get("unexpected_modified_files", []))
            + len(c.get("tree_verification", {}).get("unexpected_added_files", []))
            for c in components
        ),
        "top_level_error_count": len(top_level_findings),
        "findings_requiring_review_count": total_findings,
    }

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
        "summary": summary,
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
        f"  TREE_MATCH_CLEAN:               {sc[STATUS_TREE_MATCH_CLEAN]}",
        f"  TREE_MATCH_WITH_LOCAL_MODS:     {sc[STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS]}",
        f"  TREE_MISMATCH:                  {sc[STATUS_TREE_MISMATCH]}",
        f"  LOCAL_PATCHES_DECLARED:         {sc[STATUS_LOCAL_PATCHES_DECLARED]}",
        f"  Declared local patch records:   {s['declared_local_patch_count']}",
        f"  Modified vendored files:        {s['modified_vendored_file_count']}",
        f"  Added vendored files:           {s['added_vendored_file_count']}",
        f"  Missing vendored files:         {s['missing_vendored_file_count']}",
        f"  Excluded upstream files:        {s['excluded_vendored_file_count']}",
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
                f"  Source artifact URL: {p['archive_url']['value']} (source={p['archive_url']['source']})",
                f"  Verification status: {comp['verification_status']}",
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
        tv = comp.get("tree_verification", {})
        if tv.get("vendored_root"):
            lines.append(
                "  Source tree check:   "
                f"{tv.get('state')} (root={tv.get('vendored_root')}, "
                f"upstream={tv.get('upstream_file_count')}, vendored={tv.get('vendored_file_count')}, "
                f"identical={tv.get('identical_file_count')}, modified={len(tv.get('modified_files', []))}, "
                f"added={len(tv.get('added_files', []))}, missing={len(tv.get('missing_files', []))}, "
                f"excluded={len(tv.get('excluded_files', []))})"
            )
            if tv.get("excluded_patterns"):
                lines.append(
                    f"  Excluded patterns:   {', '.join(tv['excluded_patterns'])}"
                )
        for patch_record in p.get("local_patch_records", []):
            lines.append(
                "  Local patch:         "
                f"{patch_record.get('id')} "
                f"(upstream_status={patch_record.get('upstream_status')}, "
                f"patch_verification={patch_record.get('patch_verification', {}).get('state')})"
            )
            if patch_record.get("modified_files"):
                lines.append(
                    f"    Modified files:    {', '.join(patch_record['modified_files'])}"
                )
            if patch_record.get("added_files"):
                lines.append(
                    f"    Added files:       {', '.join(patch_record['added_files'])}"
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
            "Read-only, offline third-party source provenance, local archive "
            "integrity, vendored-tree comparison, and patch-record verifier for "
            "Bharat-OS."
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
            "to a locally available original source archive. When SOURCE.json declares "
            "source_comparison, the archive is also compared with the vendored tree. "
            "May be repeated."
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
