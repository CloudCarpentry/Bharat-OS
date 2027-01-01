#!/usr/bin/env python3
"""Deterministic, offline SPDX 2.3 SBOM generator for Bharat-OS third-party dependencies.

This tool is a read-only consumer of the existing FB-007 dependency inventory
(``tools/verify/license_inventory.py``) and the FB-007B provenance verifier
(``tools/verify/source_provenance.py``). It does not re-implement dependency
discovery. It emits a repository-level source dependency SBOM in SPDX 2.3 JSON
format and validates the generated document against the bundled official SPDX
2.3 JSON schema (``tools/verify/schemas/spdx-2.3.schema.json``).

Guarantees and limits:
- Strictly offline: no network access is performed for generation or schema
  validation.
- Never invents component versions, licenses, dependency relationships, or
  package checksums. Missing SPDX metadata is represented with ``NOASSERTION``
  or omitted where SPDX has no assertion form.
- Describes source-level third-party dependencies found in the repository. It
  is NOT an inventory of a compiled OS image and does not prove legal license
  compliance or absence of vulnerabilities.
- Output is reproducible given the same repository state, inventory input,
  archive mappings, and explicit timestamp (``--timestamp`` or
  ``SOURCE_DATE_EPOCH``). Without either, the creation timestamp is the
  current UTC time.

Exit codes:
    0: SBOM generated, schema-validated, and no blocking integrity or strict
       policy problems were found.
    1: An archive checksum mismatch was detected, or ``--strict`` requirements
       were not satisfied (incomplete/unknown/placeholder metadata, unverified
       source checksums, or unknown local patch information).
    2: CLI, inventory input, filesystem, execution, or SPDX validation error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Set, Tuple

try:
    from verify import license_inventory as _li
    from verify import source_provenance as _sp
except ImportError:  # pragma: no cover - direct script execution
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from verify import license_inventory as _li
    from verify import source_provenance as _sp


TOOL_NAME = "generate_sbom.py"
TOOL_VERSION = "1.0.0"
SPDX_VERSION = "SPDX-2.3"
INVENTORY_SCHEMA_VERSION = "1.0"
NOASSERTION = "NOASSERTION"
UNKNOWN = _li.UNKNOWN

DOCUMENT_ID = "SPDXRef-DOCUMENT"
ROOT_PACKAGE_ID = "SPDXRef-Package-bharat-os-root"
ROOT_PACKAGE_NAME = "Bharat-OS"
REPOSITORY_URL = "https://github.com/CloudCarpentry/Bharat-OS"
SCHEMA_PATH = Path(__file__).resolve().parent / "schemas" / "spdx-2.3.schema.json"

SPDXID_RE = re.compile(r"^SPDXRef-[A-Za-z0-9.\-]+$")
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")

DISCLAIMER = (
    "This is a repository-level source dependency SBOM generated from local "
    "repository evidence. It does not represent the exact set of components "
    "compiled into a particular OS image. It does not constitute legal advice, "
    "license compliance certification, or a vulnerability assessment. Human "
    "review is required."
)


class SbomError(Exception):
    """Raised when generation, input validation, or file output fails."""


class InventoryInputError(SbomError):
    """Raised when a supplied inventory report is malformed or invalid."""


# ---------------------------------------------------------------------------
# Path and identifier helpers
# ---------------------------------------------------------------------------


def default_repo_root() -> Path:
    """Infer the repository root relative to tools/verify/generate_sbom.py."""
    return Path(__file__).resolve().parent.parent.parent


def normalize_repo_relative_path(raw: Any, field_name: str = "path") -> str:
    """Normalize a repo-relative path to POSIX form and reject unsafe paths.

    Accepts both Windows backslash and POSIX forward slash separators. Rejects
    absolute paths, drive-qualified paths, UNC paths, empty paths, and any path
    containing '..'. This makes inventory input portable across Windows, Linux,
    and WSL while preventing references outside the repository.
    """
    if not isinstance(raw, str):
        raise InventoryInputError(
            f"{field_name}: expected path string, got {type(raw).__name__}"
        )
    cleaned = raw.strip().replace("\\", "/")
    if not cleaned:
        raise InventoryInputError(f"{field_name}: path must not be empty")
    if cleaned.startswith("/") or cleaned.startswith("//"):
        raise InventoryInputError(
            f"{field_name}: absolute path is not allowed: {raw!r}"
        )
    if WINDOWS_DRIVE_RE.match(cleaned):
        raise InventoryInputError(
            f"{field_name}: drive-qualified path is not allowed: {raw!r}"
        )
    parts: List[str] = []
    for part in cleaned.split("/"):
        if part in ("", "."):
            continue
        if part == "..":
            raise InventoryInputError(
                f"{field_name}: path escapes repository root: {raw!r}"
            )
        parts.append(part)
    if not parts:
        raise InventoryInputError(f"{field_name}: path must not be empty")
    return "/".join(parts)


def normalize_license_expression(expression: Any) -> str:
    """Return an SPDX license expression string or NOASSERTION when unknown.

    Only the boolean operator keywords AND/OR/WITH are uppercased. License
    identifiers and other text are preserved exactly as declared. No license
    identifier is guessed or substituted.
    """
    if not isinstance(expression, str):
        return NOASSERTION
    stripped = expression.strip()
    if not stripped or stripped == UNKNOWN:
        return NOASSERTION
    pieces = re.split(r"(\s+|\(|\))", stripped)
    out: List[str] = []
    for piece in pieces:
        if piece.upper() in ("AND", "OR", "WITH"):
            out.append(piece.upper())
        else:
            out.append(piece)
    normalized = "".join(out)
    normalized = re.sub(r"\s+", " ", normalized).strip()
    return normalized or NOASSERTION


def sanitize_id_fragment(text: str) -> str:
    """Convert arbitrary text into an SPDXID-safe fragment."""
    fragment = re.sub(r"[^A-Za-z0-9.\-]+", "-", text).strip("-.")
    return fragment or "item"


def assign_stable_ids(keys: Sequence[str], prefix: str, reserved: Set[str] = frozenset()) -> Dict[str, str]:
    """Assign deterministic, collision-resistant SPDX identifiers.

    The identifier is derived from the stable key (usually the repo-relative
    path). If sanitization collides with another key or a reserved identifier,
    a short SHA-256 suffix of the original key is appended.
    """
    used: Set[str] = set(reserved)
    assigned: Dict[str, str] = {}
    for key in sorted(set(keys)):
        base = f"{prefix}-{sanitize_id_fragment(key.replace('/', '-'))}"
        candidate = base
        if candidate in used:
            suffix = hashlib.sha256(key.encode("utf-8")).hexdigest()[:12]
            candidate = f"{base}-{suffix}"
            counter = 1
            while candidate in used:
                candidate = f"{base}-{suffix}-{counter}"
                counter += 1
        used.add(candidate)
        assigned[key] = candidate
    return assigned


def _sha256_text(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


# ---------------------------------------------------------------------------
# Timestamp and git provenance
# ---------------------------------------------------------------------------


def parse_explicit_timestamp(raw: str) -> str:
    """Validate an ISO 8601 timestamp and normalize it to UTC ending in 'Z'."""
    text = raw.strip()
    if not text:
        raise SbomError("timestamp must not be empty")
    candidate = text
    if candidate.endswith("Z") or candidate.endswith("z"):
        candidate = candidate[:-1] + "+00:00"
    try:
        parsed = datetime.fromisoformat(candidate)
    except ValueError as exc:
        raise SbomError(
            f"invalid timestamp {raw!r}: expected ISO 8601 date-time"
        ) from exc
    if parsed.tzinfo is None:
        raise SbomError(
            f"invalid timestamp {raw!r}: timezone offset or 'Z' is required"
        )
    return parsed.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def resolve_creation_timestamp(raw_override: Optional[str]) -> str:
    """Resolve the SPDX creation timestamp reproducibly when possible.

    Priority: explicit --timestamp, then SOURCE_DATE_EPOCH, then current UTC.
    """
    if raw_override:
        return parse_explicit_timestamp(raw_override)
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    if epoch is not None and epoch.strip():
        try:
            seconds = int(epoch.strip())
        except ValueError as exc:
            raise SbomError(
                f"invalid SOURCE_DATE_EPOCH {epoch!r}: expected integer seconds"
            ) from exc
        if seconds < 0:
            raise SbomError(
                f"invalid SOURCE_DATE_EPOCH {epoch!r}: must not be negative"
            )
        return datetime.fromtimestamp(seconds, tz=timezone.utc).strftime(
            "%Y-%m-%dT%H:%M:%SZ"
        )
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def collect_git_provenance(repo_root: Path) -> Dict[str, Any]:
    """Return best-effort local git revision information without network access."""
    info: Dict[str, Any] = {
        "revision": NOASSERTION,
        "dirty": None,
        "repository_url": NOASSERTION,
    }
    try:
        res = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if res.returncode == 0 and res.stdout.strip():
            info["revision"] = res.stdout.strip()
        st = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if st.returncode == 0:
            info["dirty"] = bool(st.stdout.strip())
        rem = subprocess.run(
            ["git", "remote", "get-url", "origin"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if rem.returncode == 0 and rem.stdout.strip():
            info["repository_url"] = rem.stdout.strip()
    except Exception:
        pass
    return info


# ---------------------------------------------------------------------------
# Inventory input validation
# ---------------------------------------------------------------------------


def _require_string(value: Any, context: str, *, allow_empty: bool = False) -> str:
    if not isinstance(value, str):
        raise InventoryInputError(
            f"{context}: expected string, got {type(value).__name__}"
        )
    if not allow_empty and not value.strip():
        raise InventoryInputError(f"{context}: string must not be empty")
    return value.strip()


def _require_dict(value: Any, context: str) -> Dict[str, Any]:
    if not isinstance(value, dict):
        raise InventoryInputError(
            f"{context}: expected JSON object, got {type(value).__name__}"
        )
    return value


def _require_list(value: Any, context: str) -> List[Any]:
    if not isinstance(value, list):
        raise InventoryInputError(
            f"{context}: expected JSON array, got {type(value).__name__}"
        )
    return value


def normalize_inventory_report(report: Any) -> Dict[str, Any]:
    """Validate and normalize an inventory report into a safe internal shape.

    Raises InventoryInputError on structural errors, invalid types, unsafe or
    non-repo-relative paths, invalid license file checksums, or duplicate
    component source paths.
    """
    data = _require_dict(report, "inventory")
    schema_version = data.get("schema_version")
    if schema_version != INVENTORY_SCHEMA_VERSION:
        raise InventoryInputError(
            "inventory: unsupported or missing schema_version "
            f"(expected {INVENTORY_SCHEMA_VERSION!r}, got {schema_version!r})"
        )
    raw_components = _require_list(data.get("components"), "inventory.components")

    normalized_components: List[Dict[str, Any]] = []
    seen_paths: Set[str] = set()

    for idx, raw_comp in enumerate(raw_components):
        ctx = f"inventory.components[{idx}]"
        comp = _require_dict(raw_comp, ctx)
        name = _require_string(comp.get("component"), f"{ctx}.component")
        path = normalize_repo_relative_path(comp.get("path"), f"{ctx}.path")
        if path in seen_paths:
            raise InventoryInputError(
                f"{ctx}.path: duplicate component source path {path!r}"
            )
        seen_paths.add(path)

        resolved_raw = _require_dict(comp.get("resolved"), f"{ctx}.resolved")
        resolved: Dict[str, Any] = {}
        for field in (
            "name",
            "version",
            "repository_url",
            "revision",
            "license_expression",
            "local_patches",
        ):
            field_raw = _require_dict(
                resolved_raw.get(field), f"{ctx}.resolved.{field}"
            )
            if "value" not in field_raw:
                raise InventoryInputError(
                    f"{ctx}.resolved.{field}: missing 'value' key"
                )
            entry: Dict[str, Any] = {"value": field_raw.get("value")}
            for extra in ("source", "origin", "confidence", "has_local_patches"):
                if extra in field_raw:
                    entry[extra] = field_raw[extra]
            resolved[field] = entry

        statuses_raw = _require_list(comp.get("statuses"), f"{ctx}.statuses")
        statuses = [
            _require_string(item, f"{ctx}.statuses[{sidx}]")
            for sidx, item in enumerate(statuses_raw)
        ]

        license_files_raw = _require_list(
            comp.get("license_files"), f"{ctx}.license_files"
        )
        license_files: List[Dict[str, Any]] = []
        for lidx, raw_lf in enumerate(license_files_raw):
            lctx = f"{ctx}.license_files[{lidx}]"
            lf = _require_dict(raw_lf, lctx)
            lf_path = normalize_repo_relative_path(lf.get("path"), f"{lctx}.path")
            sha = _require_string(lf.get("sha256"), f"{lctx}.sha256")
            if not SHA256_RE.fullmatch(sha):
                raise InventoryInputError(
                    f"{lctx}.sha256: expected 64 hexadecimal characters"
                )
            size_raw = lf.get("size_bytes", 0)
            if not isinstance(size_raw, int) or isinstance(size_raw, bool) or size_raw < 0:
                raise InventoryInputError(
                    f"{lctx}.size_bytes: expected non-negative integer"
                )
            scope = lf.get("scope", "unknown")
            if not isinstance(scope, str):
                raise InventoryInputError(f"{lctx}.scope: expected string")
            spdx_ids_raw = lf.get("spdx_identifiers", [])
            spdx_ids: List[Dict[str, Any]] = []
            for sidx, item in enumerate(_require_list(spdx_ids_raw, f"{lctx}.spdx_identifiers")):
                item_d = _require_dict(item, f"{lctx}.spdx_identifiers[{sidx}]")
                expr = _require_string(
                    item_d.get("expression"),
                    f"{lctx}.spdx_identifiers[{sidx}].expression",
                )
                spdx_ids.append({"expression": expr})
            heuristics_raw = lf.get("heuristic_matches", [])
            heuristics: List[Dict[str, str]] = []
            for hidx, item in enumerate(
                _require_list(heuristics_raw, f"{lctx}.heuristic_matches")
            ):
                item_d = _require_dict(item, f"{lctx}.heuristic_matches[{hidx}]")
                heuristics.append(
                    {
                        "candidate_id": _require_string(
                            item_d.get("candidate_id"),
                            f"{lctx}.heuristic_matches[{hidx}].candidate_id",
                        ),
                        "confidence": _require_string(
                            item_d.get("confidence", "heuristic"),
                            f"{lctx}.heuristic_matches[{hidx}].confidence",
                        ),
                    }
                )
            license_files.append(
                {
                    "path": lf_path,
                    "filename": _require_string(
                        lf.get("filename", Path(lf_path).name),
                        f"{lctx}.filename",
                    ),
                    "scope": scope,
                    "size_bytes": size_raw,
                    "sha256": sha.lower(),
                    "spdx_identifiers": spdx_ids,
                    "heuristic_matches": heuristics,
                }
            )
        license_files.sort(key=lambda item: item["path"])

        findings_raw = comp.get("findings", [])
        findings: List[Dict[str, str]] = []
        for fidx, raw_finding in enumerate(
            _require_list(findings_raw, f"{ctx}.findings")
        ):
            fctx = f"{ctx}.findings[{fidx}]"
            fdict = _require_dict(raw_finding, fctx)
            findings.append(
                {
                    "code": _require_string(fdict.get("code"), f"{fctx}.code"),
                    "message": _require_string(
                        fdict.get("message"), f"{fctx}.message", allow_empty=True
                    ),
                    "source": _require_string(
                        fdict.get("source", ""), f"{fctx}.source", allow_empty=True
                    ),
                }
            )
        findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))

        local_metadata_raw = comp.get("local_metadata", {})
        local_metadata = _require_dict(local_metadata_raw, f"{ctx}.local_metadata")

        normalized_components.append(
            {
                "component": name,
                "scan_root": comp.get("scan_root", ""),
                "path": path,
                "statuses": sorted(set(statuses)),
                "resolved": resolved,
                "license_files": license_files,
                "findings": findings,
                "local_metadata": local_metadata,
            }
        )

    normalized_components.sort(key=lambda item: (item["path"], item["component"]))
    top_findings_raw = data.get("top_level_findings", [])
    top_findings: List[Dict[str, str]] = []
    for fidx, raw_finding in enumerate(
        _require_list(top_findings_raw, "inventory.top_level_findings")
    ):
        fdict = _require_dict(raw_finding, f"inventory.top_level_findings[{fidx}]")
        top_findings.append(
            {
                "code": _require_string(fdict.get("code"), "top_level_finding.code"),
                "message": _require_string(
                    fdict.get("message"), "top_level_finding.message", allow_empty=True
                ),
                "source": _require_string(
                    fdict.get("source", ""),
                    "top_level_finding.source",
                    allow_empty=True,
                ),
            }
        )
    top_findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))

    summary_raw = data.get("summary", {})
    summary = summary_raw if isinstance(summary_raw, dict) else {}

    return {
        "schema_version": INVENTORY_SCHEMA_VERSION,
        "components": normalized_components,
        "top_level_findings": top_findings,
        "summary": summary,
    }


def load_inventory_file(path: Path) -> Dict[str, Any]:
    """Read and parse an existing inventory JSON report from disk."""
    try:
        raw_text = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise SbomError(
            f"unable to read inventory report '{path}': {type(exc).__name__}"
        ) from exc
    try:
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        raise InventoryInputError(
            f"inventory report '{path}' is not valid JSON: {exc.msg} "
            f"at line {exc.lineno}, column {exc.colno}"
        ) from exc
    return normalize_inventory_report(data)


# ---------------------------------------------------------------------------
# Source checksum and archive evidence
# ---------------------------------------------------------------------------


def resolve_archive_evidence(
    component: Dict[str, Any], provenance_component: Optional[Dict[str, Any]]
) -> Dict[str, Any]:
    """Combine inventory and provenance evidence about source archive checksums.

    Never substitutes a source-tree hash for an original archive checksum and
    never invents a checksum.
    """
    expected_raw: Any = UNKNOWN
    source_json = component.get("local_metadata", {}).get("source_json")
    if isinstance(source_json, dict):
        raw_sha = source_json.get("archive_sha256")
        if isinstance(raw_sha, str) and raw_sha.strip():
            expected_raw = raw_sha.strip()

    state = _sp.ARCHIVE_STATE_NOT_PERFORMED
    calculated: Optional[str] = None
    archive_path: Optional[str] = None
    archive_scope: Optional[str] = None
    archive_size: Optional[int] = None

    if provenance_component is not None:
        av = provenance_component.get("archive_verification", {})
        if isinstance(av, dict):
            state = av.get("state", _sp.ARCHIVE_STATE_NOT_PERFORMED)
            if isinstance(av.get("expected_archive_sha256"), str):
                expected_raw = av["expected_archive_sha256"]
            calc_value = av.get("calculated_archive_sha256")
            if isinstance(calc_value, str) and calc_value:
                calculated = calc_value
            if isinstance(av.get("archive_path"), str):
                archive_path = av["archive_path"]
            if isinstance(av.get("archive_path_scope"), str):
                archive_scope = av["archive_path_scope"]
            if isinstance(av.get("archive_size_bytes"), int):
                archive_size = av["archive_size_bytes"]

    expected_kind = "missing"
    expected_sha256: Optional[str] = None
    if isinstance(expected_raw, str) and expected_raw.strip() and expected_raw != UNKNOWN:
        kind, normalized, _err = _sp.validate_sha256_digest(expected_raw)
        if kind == "valid" and normalized is not None:
            expected_kind = "valid"
            expected_sha256 = normalized
        elif kind == "placeholder":
            expected_kind = "placeholder"
        else:
            expected_kind = "invalid"

    return {
        "state": state,
        "expected_raw": expected_raw if isinstance(expected_raw, str) else UNKNOWN,
        "expected_kind": expected_kind,
        "expected_sha256": expected_sha256,
        "calculated_sha256": calculated,
        "archive_path": archive_path,
        "archive_path_scope": archive_scope,
        "archive_size_bytes": archive_size,
    }


# ---------------------------------------------------------------------------
# SPDX 2.3 JSON schema validation (stdlib-only draft-07 subset)
# ---------------------------------------------------------------------------


def _json_type_matches(instance: Any, expected: str) -> bool:
    if expected == "object":
        return isinstance(instance, dict)
    if expected == "array":
        return isinstance(instance, list)
    if expected == "string":
        return isinstance(instance, str)
    if expected == "boolean":
        return isinstance(instance, bool)
    if expected == "integer":
        return isinstance(instance, int) and not isinstance(instance, bool)
    if expected == "number":
        return isinstance(instance, (int, float)) and not isinstance(instance, bool)
    if expected == "null":
        return instance is None
    return True


def validate_against_schema(
    instance: Any, schema: Dict[str, Any], pointer: str = "$"
) -> List[str]:
    """Validate a JSON instance against the keyword subset used by SPDX schema.

    The bundled SPDX 2.3 schema uses only: type, required, properties,
    additionalProperties, items, enum, and minItems.
    """
    errors: List[str] = []
    if not isinstance(schema, dict):
        return errors

    expected_type = schema.get("type")
    if isinstance(expected_type, str) and not _json_type_matches(instance, expected_type):
        errors.append(
            f"{pointer}: expected type {expected_type}, got {type(instance).__name__}"
        )
        return errors

    if "enum" in schema and instance not in schema["enum"]:
        errors.append(f"{pointer}: value {instance!r} is not in allowed enum")

    if isinstance(instance, dict):
        required = schema.get("required", [])
        if isinstance(required, list):
            for key in required:
                if key not in instance:
                    errors.append(f"{pointer}: missing required property '{key}'")
        properties = schema.get("properties", {})
        if not isinstance(properties, dict):
            properties = {}
        additional = schema.get("additionalProperties", True)
        for key in sorted(instance.keys()):
            child_ptr = f"{pointer}/{key}"
            if key in properties:
                errors.extend(
                    validate_against_schema(instance[key], properties[key], child_ptr)
                )
            elif additional is False:
                errors.append(f"{child_ptr}: unexpected property")
            elif isinstance(additional, dict):
                errors.extend(
                    validate_against_schema(instance[key], additional, child_ptr)
                )

    if isinstance(instance, list):
        min_items = schema.get("minItems")
        if isinstance(min_items, int) and len(instance) < min_items:
            errors.append(
                f"{pointer}: expected at least {min_items} item(s), got {len(instance)}"
            )
        item_schema = schema.get("items")
        if isinstance(item_schema, dict):
            for idx, item in enumerate(instance):
                errors.extend(
                    validate_against_schema(item, item_schema, f"{pointer}/{idx}")
                )

    return errors


def validate_relationship_integrity(document: Dict[str, Any]) -> List[str]:
    """Check SPDXID uniqueness, syntax, and relationship/document references."""
    errors: List[str] = []
    ids: List[str] = []
    if isinstance(document.get("SPDXID"), str):
        ids.append(document["SPDXID"])
    else:
        errors.append("$: missing top-level SPDXID")

    package_ids: List[str] = []
    for idx, package in enumerate(document.get("packages", []) or []):
        if not isinstance(package, dict):
            continue
        pid = package.get("SPDXID")
        if isinstance(pid, str):
            package_ids.append(pid)
            ids.append(pid)
        else:
            errors.append(f"$.packages[{idx}]: missing SPDXID")

    file_ids: List[str] = []
    for idx, file_entry in enumerate(document.get("files", []) or []):
        if not isinstance(file_entry, dict):
            continue
        fid = file_entry.get("SPDXID")
        if isinstance(fid, str):
            file_ids.append(fid)
            ids.append(fid)
        else:
            errors.append(f"$.files[{idx}]: missing SPDXID")

    seen: Set[str] = set()
    for spdx_id in ids:
        if spdx_id in seen:
            errors.append(f"duplicate SPDXID: {spdx_id}")
        seen.add(spdx_id)
        if not SPDXID_RE.fullmatch(spdx_id):
            errors.append(f"invalid SPDXID syntax: {spdx_id!r}")

    all_element_ids = set(ids)
    for idx, described in enumerate(document.get("documentDescribes", []) or []):
        if described not in all_element_ids:
            errors.append(
                f"$.documentDescribes[{idx}]: unknown SPDXID {described!r}"
            )
        elif described not in package_ids:
            errors.append(
                f"$.documentDescribes[{idx}]: described element {described!r} is not a package"
            )

    for idx, rel in enumerate(document.get("relationships", []) or []):
        if not isinstance(rel, dict):
            continue
        source = rel.get("spdxElementId")
        target = rel.get("relatedSpdxElement")
        rel_type = rel.get("relationshipType")
        if not isinstance(rel_type, str):
            errors.append(f"$.relationships[{idx}]: missing relationshipType")
        if source not in all_element_ids:
            errors.append(
                f"$.relationships[{idx}].spdxElementId: unknown SPDXID {source!r}"
            )
        if target not in all_element_ids:
            errors.append(
                f"$.relationships[{idx}].relatedSpdxElement: unknown SPDXID {target!r}"
            )

    # No file should be orphaned from all relationships.
    related_targets = {
        rel.get("relatedSpdxElement")
        for rel in (document.get("relationships", []) or [])
        if isinstance(rel, dict)
    }
    for fid in file_ids:
        if fid not in related_targets:
            errors.append(f"file element {fid!r} is not referenced by a relationship")

    return errors


def validate_spdx_document(
    document: Dict[str, Any], schema_path: Path = SCHEMA_PATH
) -> List[str]:
    """Validate an SPDX document against the bundled SPDX 2.3 JSON schema."""
    try:
        schema = json.loads(schema_path.read_text(encoding="utf-8"))
    except OSError as exc:
        raise SbomError(
            f"unable to read SPDX schema '{schema_path}': {type(exc).__name__}"
        ) from exc
    except json.JSONDecodeError as exc:
        raise SbomError(
            f"invalid SPDX schema JSON '{schema_path}': {exc.msg}"
        ) from exc
    if not isinstance(schema, dict):
        raise SbomError(f"invalid SPDX schema '{schema_path}': root is not an object")
    errors = validate_against_schema(document, schema)
    errors.extend(validate_relationship_integrity(document))
    return errors


# ---------------------------------------------------------------------------
# SBOM construction
# ---------------------------------------------------------------------------


def _resolved_value(component: Dict[str, Any], field: str) -> str:
    entry = component.get("resolved", {}).get(field, {})
    value = entry.get("value") if isinstance(entry, dict) else None
    return value if isinstance(value, str) else UNKNOWN


def _resolved_lookup(component: Dict[str, Any], field: str) -> Any:
    entry = component.get("resolved", {}).get(field, {})
    return entry.get("value") if isinstance(entry, dict) else UNKNOWN


def _resolved_source(component: Dict[str, Any], field: str) -> str:
    entry = component.get("resolved", {}).get(field, {})
    value = entry.get("source") if isinstance(entry, dict) else None
    return value if isinstance(value, str) and value else UNKNOWN


def _resolved_origin(component: Dict[str, Any], field: str) -> str:
    entry = component.get("resolved", {}).get(field, {})
    value = entry.get("origin") if isinstance(entry, dict) else None
    return value if isinstance(value, str) and value else UNKNOWN


def _format_local_patches(component: Dict[str, Any]) -> str:
    entry = component.get("resolved", {}).get("local_patches", {})
    value = entry.get("value") if isinstance(entry, dict) else UNKNOWN
    source = _resolved_source(component, "local_patches")
    if value == UNKNOWN or value is None:
        return f"NOASSERTION (evidence source: {source})"
    if isinstance(value, list):
        if not value:
            return f"none declared (source: {source})"
        return (
            json.dumps(value, sort_keys=True, ensure_ascii=False)
            + f" (source: {source})"
        )
    if isinstance(value, bool):
        return f"{'yes' if value else 'no'} (source: {source})"
    return f"{value} (source: {source})"


def _collect_findings(
    component: Dict[str, Any], provenance_component: Optional[Dict[str, Any]]
) -> List[Dict[str, str]]:
    combined: Dict[Tuple[str, str, str], Dict[str, str]] = {}
    for source_list in (
        component.get("findings", []),
        provenance_component.get("findings", []) if provenance_component else [],
    ):
        for finding in source_list:
            if not isinstance(finding, dict):
                continue
            code = str(finding.get("code", UNKNOWN))
            message = str(finding.get("message", ""))
            src = str(finding.get("source", ""))
            combined[(code, src, message)] = {
                "code": code,
                "message": message,
                "source": src,
            }
    return [combined[key] for key in sorted(combined.keys())]


def _build_package_comment(
    component: Dict[str, Any],
    archive: Dict[str, Any],
    provenance_component: Optional[Dict[str, Any]],
) -> str:
    lines: List[str] = [
        f"Repository-relative source location: {component['path']}",
        f"Inventory statuses: {', '.join(component['statuses']) or '(none)'}",
    ]
    version = _resolved_value(component, "version")
    if version == UNKNOWN:
        lines.append("Version: NOASSERTION (no explicit version evidence found)")
    else:
        lines.append(
            f"Version: {version} (source: {_resolved_source(component, 'version')})"
        )
    license_value = _resolved_value(component, "license_expression")
    if license_value == UNKNOWN:
        lines.append(
            "Declared license: NOASSERTION (no explicit declaration or SPDX identifier found)"
        )
    else:
        lines.append(
            "Declared license: "
            f"{normalize_license_expression(license_value)} "
            f"(source: {_resolved_source(component, 'license_expression')}, "
            f"origin: {_resolved_origin(component, 'license_expression')})"
        )
    lines.append(
        f"License evidence files: {len(component['license_files'])} "
        "(each listed as an SPDX File element with its own SHA-256)"
    )

    expected_raw = archive["expected_raw"]
    if archive["expected_kind"] == "missing":
        lines.append("Source archive SHA-256: NOASSERTION (not declared)")
    elif archive["expected_kind"] == "placeholder":
        lines.append(
            f"Source archive SHA-256: declared value {expected_raw!r} is a placeholder, not a checksum"
        )
    elif archive["expected_kind"] == "invalid":
        lines.append(
            f"Source archive SHA-256: declared value {expected_raw!r} is not a valid SHA-256 digest"
        )
    else:
        lines.append(f"Source archive SHA-256 (declared): {archive['expected_sha256']}")
    lines.append(f"Source archive verification state: {archive['state']}")
    if archive["state"] == _sp.ARCHIVE_STATE_MATCH and archive["calculated_sha256"]:
        lines.append(
            "Verified SHA-256 of local source archive "
            f"'{archive['archive_path']}': {archive['calculated_sha256']} "
            f"(size: {archive['archive_size_bytes']} bytes; path scope: "
            f"{archive['archive_path_scope']})"
        )
    elif archive["state"] == _sp.ARCHIVE_STATE_MISMATCH:
        lines.append(
            "Local source archive checksum mismatch: "
            f"expected {archive['expected_sha256']}, calculated "
            f"{archive['calculated_sha256']} for '{archive['archive_path']}'"
        )
    lines.append(f"Local patches: {_format_local_patches(component)}")

    source_json = component.get("local_metadata", {}).get("source_json")
    archive_url = None
    if isinstance(source_json, dict):
        raw_url = source_json.get("archive_url")
        if isinstance(raw_url, str) and raw_url.strip():
            archive_url = raw_url.strip()
    if archive_url is None and provenance_component is not None:
        prov_url = provenance_component.get("provenance", {}).get("archive_url", {})
        if isinstance(prov_url, dict) and isinstance(prov_url.get("value"), str):
            value = prov_url["value"]
            if value != UNKNOWN:
                archive_url = value
    lines.append(
        f"Source artifact URL: {archive_url if archive_url else NOASSERTION}"
    )

    if provenance_component is not None:
        lines.append(
            "Provenance verification status: "
            f"{provenance_component.get('verification_status', UNKNOWN)}"
        )
        tree = provenance_component.get("tree_verification", {})
        if isinstance(tree, dict) and tree.get("vendored_root"):
            lines.append(
                "Source tree verification: "
                f"{tree.get('state', _sp.TREE_STATE_NOT_PERFORMED)} "
                f"(vendored root: {tree.get('vendored_root')}; "
                f"upstream files: {tree.get('upstream_file_count')}; "
                f"vendored files: {tree.get('vendored_file_count')}; "
                f"identical: {tree.get('identical_file_count')}; "
                f"modified: {len(tree.get('modified_files', []))}; "
                f"added: {len(tree.get('added_files', []))}; "
                f"missing: {len(tree.get('missing_files', []))}; "
                f"excluded: {len(tree.get('excluded_files', []))})"
            )
        patch_records = provenance_component.get("provenance", {}).get(
            "local_patch_records", []
        )
        if patch_records:
            lines.append(
                "Structured local patch records: "
                + ", ".join(
                    str(record.get("id", UNKNOWN))
                    for record in patch_records
                    if isinstance(record, dict)
                )
            )
        missing = provenance_component.get("missing_metadata", [])
        invalid = provenance_component.get("invalid_metadata", [])
        lines.append(
            "Provenance missing metadata: " + (", ".join(missing) if missing else "none")
        )
        lines.append(
            "Provenance invalid metadata: " + (", ".join(invalid) if invalid else "none")
        )

    findings = _collect_findings(component, provenance_component)
    if findings:
        lines.append("Findings requiring human review:")
        for finding in findings:
            lines.append(
                f"- [{finding['code']}] {finding['source']}: {finding['message']}"
            )
    else:
        lines.append("Findings requiring human review: none")
    return "\n".join(lines)


def _build_package_source_info(
    component: Dict[str, Any], upstream_revision_note: str = ""
) -> str:
    repo_url = _resolved_value(component, "repository_url")
    revision = _resolved_value(component, "revision")
    parts = [
        f"Upstream repository: {repo_url if repo_url != UNKNOWN else NOASSERTION}",
        f"Upstream revision: {revision if revision != UNKNOWN else NOASSERTION}",
        f"Local patches: {_format_local_patches(component)}",
    ]
    if upstream_revision_note:
        parts.append(upstream_revision_note)
    return "; ".join(parts)


def _build_license_file_element(
    spdx_id: str,
    component: Dict[str, Any],
    license_file: Dict[str, Any],
) -> Dict[str, Any]:
    explicit = [
        item["expression"]
        for item in license_file.get("spdx_identifiers", [])
        if isinstance(item, dict) and isinstance(item.get("expression"), str)
    ]
    explicit = [normalize_license_expression(expr) for expr in explicit]
    explicit = [expr for expr in explicit if expr != NOASSERTION]
    license_info_in_files = explicit if explicit else [NOASSERTION]

    heuristic_candidates = sorted(
        {
            item["candidate_id"]
            for item in license_file.get("heuristic_matches", [])
            if isinstance(item, dict) and isinstance(item.get("candidate_id"), str)
        }
    )
    comment_lines = [
        "Repository-relative license/copyright evidence file.",
        f"Component source location: {component['path']}",
        f"Evidence scope: {license_file.get('scope', 'unknown')}",
        f"File size: {license_file.get('size_bytes', 0)} bytes",
        f"SHA-256 of file bytes: {license_file.get('sha256')}",
    ]
    if explicit:
        comment_lines.append("Explicit SPDX identifiers found in file: " + ", ".join(explicit))
    else:
        comment_lines.append("Explicit SPDX identifiers found in file: none")
    if heuristic_candidates:
        comment_lines.append(
            "Heuristic text matches (not asserted as license): "
            + ", ".join(heuristic_candidates)
        )
    else:
        comment_lines.append("Heuristic text matches (not asserted as license): none")

    return {
        "SPDXID": spdx_id,
        "fileName": license_file["path"],
        "checksums": [
            {"algorithm": "SHA256", "checksumValue": license_file["sha256"]}
        ],
        "licenseConcluded": NOASSERTION,
        "licenseInfoInFiles": license_info_in_files,
        "copyrightText": NOASSERTION,
        "comment": "\n".join(comment_lines),
    }


def build_sbom(
    repo_root: Path,
    directories: Sequence[str],
    timestamp: str,
    *,
    inventory_report: Optional[Dict[str, Any]] = None,
    inventory_had_scanner_error: bool = False,
    archive_mappings: Sequence[Tuple[str, Path]] = (),
    document_namespace: Optional[str] = None,
) -> Dict[str, Any]:
    """Build an SPDX 2.3 JSON document and its analysis summary."""
    repo_root = Path(repo_root)
    if not repo_root.exists() or not repo_root.is_dir():
        raise SbomError(
            f"repository root does not exist or is not a directory: {repo_root}"
        )
    repo_resolved = repo_root.resolve()

    # 1. Reuse existing dependency discovery / inventory (read-only).
    if inventory_report is None:
        raw_inventory, inventory_scan_error = _li.run_inventory(
            repo_resolved, directories
        )
    else:
        raw_inventory = inventory_report
        inventory_scan_error = inventory_had_scanner_error
    inventory = normalize_inventory_report(raw_inventory)

    # 2. Reuse existing provenance and source archive verification (read-only).
    provenance_report, provenance_exec_error, provenance_mismatch = (
        _sp.run_verification(
            repo_resolved,
            directories=directories,
            archive_mappings=archive_mappings,
        )
    )
    provenance_by_path: Dict[str, Dict[str, Any]] = {}
    for prov_comp in provenance_report.get("components", []):
        if isinstance(prov_comp, dict) and isinstance(prov_comp.get("path"), str):
            try:
                key = normalize_repo_relative_path(prov_comp["path"])
            except InventoryInputError:
                continue
            provenance_by_path[key] = prov_comp

    had_scan_error = bool(inventory_scan_error or provenance_exec_error)
    for comp in inventory["components"]:
        if "SCAN_ERROR" in comp["statuses"]:
            had_scan_error = True
    if inventory.get("top_level_findings"):
        if any(f.get("code") == "SCAN_ERROR" for f in inventory["top_level_findings"]):
            had_scan_error = True

    git_info = collect_git_provenance(repo_resolved)
    revision = git_info["revision"]

    # 3. Stable identifiers.
    component_paths = [comp["path"] for comp in inventory["components"]]
    package_ids = assign_stable_ids(
        component_paths, "SPDXRef-Package", reserved={DOCUMENT_ID, ROOT_PACKAGE_ID}
    )
    file_keys: List[str] = []
    for comp in inventory["components"]:
        for lf in comp["license_files"]:
            if lf["path"] not in file_keys:
                file_keys.append(lf["path"])
    file_ids = assign_stable_ids(
        file_keys,
        "SPDXRef-File",
        reserved={DOCUMENT_ID, ROOT_PACKAGE_ID, *package_ids.values()},
    )

    # 4. Build package and file elements deterministically.
    packages: List[Dict[str, Any]] = []
    files: List[Dict[str, Any]] = []
    relationships: List[Dict[str, str]] = []
    strict_violations: List[Dict[str, Any]] = []
    outstanding: List[str] = []

    known_licenses = 0
    unknown_licenses = 0
    known_versions = 0
    unknown_versions = 0
    archive_verified = 0
    archive_mismatches = 0
    archive_checksums_expected = 0
    total_license_files = 0

    root_download_location = git_info.get("repository_url") or NOASSERTION
    if root_download_location in ("", UNKNOWN):
        root_download_location = NOASSERTION
    dirty_text = (
        "yes" if git_info["dirty"] else "no" if git_info["dirty"] is False else NOASSERTION
    )
    root_package: Dict[str, Any] = {
        "SPDXID": ROOT_PACKAGE_ID,
        "name": ROOT_PACKAGE_NAME,
        "downloadLocation": root_download_location,
        "filesAnalyzed": False,
        "primaryPackagePurpose": "OPERATING_SYSTEM",
        "licenseDeclared": NOASSERTION,
        "licenseConcluded": NOASSERTION,
        "copyrightText": NOASSERTION,
        "sourceInfo": (
            f"Bharat-OS source revision: {revision} "
            f"(working tree dirty: {dirty_text}). "
            "Repository-level source dependency SBOM; not a compiled OS image inventory."
        ),
        "comment": DISCLAIMER,
    }
    packages.append(root_package)
    relationships.append(
        {
            "spdxElementId": DOCUMENT_ID,
            "relationshipType": "DESCRIBES",
            "relatedSpdxElement": ROOT_PACKAGE_ID,
        }
    )

    for comp in inventory["components"]:
        comp_path = comp["path"]
        prov_comp = provenance_by_path.get(comp_path)
        package_id = package_ids[comp_path]
        archive = resolve_archive_evidence(comp, prov_comp)

        name_value = _resolved_value(comp, "name")
        package_name = name_value if name_value != UNKNOWN else NOASSERTION
        version_value = _resolved_value(comp, "version")
        repo_url_value = _resolved_value(comp, "repository_url")
        license_raw = _resolved_value(comp, "license_expression")
        license_declared = normalize_license_expression(license_raw)

        package: Dict[str, Any] = {
            "SPDXID": package_id,
            "name": package_name,
            "downloadLocation": (
                repo_url_value if repo_url_value != UNKNOWN else NOASSERTION
            ),
            "filesAnalyzed": False,
            "primaryPackagePurpose": "SOURCE",
            "licenseDeclared": license_declared,
            "licenseConcluded": NOASSERTION,
            "copyrightText": NOASSERTION,
            "sourceInfo": _build_package_source_info(comp),
            "comment": _build_package_comment(comp, archive, prov_comp),
        }
        if version_value != UNKNOWN:
            package["versionInfo"] = version_value
            known_versions += 1
        else:
            unknown_versions += 1
        if license_declared != NOASSERTION:
            known_licenses += 1
        else:
            unknown_licenses += 1

        if archive["expected_kind"] == "valid":
            archive_checksums_expected += 1
        if archive["state"] == _sp.ARCHIVE_STATE_MATCH and archive["calculated_sha256"]:
            archive_verified += 1
            package["checksums"] = [
                {
                    "algorithm": "SHA256",
                    "checksumValue": archive["calculated_sha256"],
                }
            ]
            if archive["archive_path"]:
                package["packageFileName"] = archive["archive_path"]
        elif archive["state"] == _sp.ARCHIVE_STATE_MISMATCH:
            archive_mismatches += 1

        packages.append(package)
        relationships.append(
            {
                "spdxElementId": ROOT_PACKAGE_ID,
                "relationshipType": "CONTAINS",
                "relatedSpdxElement": package_id,
            }
        )

        for lf in comp["license_files"]:
            fid = file_ids[lf["path"]]
            files.append(_build_license_file_element(fid, comp, lf))
            relationships.append(
                {
                    "spdxElementId": package_id,
                    "relationshipType": "CONTAINS",
                    "relatedSpdxElement": fid,
                }
            )
            total_license_files += 1

        # Strict-mode evaluation (honest reporting of incomplete evidence).
        reasons: Set[str] = set(comp["statuses"]) & set(_li.STRICT_FAILURE_STATUSES)
        if archive["expected_kind"] == "missing":
            reasons.add("SOURCE_CHECKSUM_UNKNOWN")
        elif archive["expected_kind"] == "placeholder":
            reasons.add("SOURCE_CHECKSUM_PLACEHOLDER")
        elif archive["expected_kind"] == "invalid":
            reasons.add("SOURCE_CHECKSUM_INVALID")
        if archive["state"] == _sp.ARCHIVE_STATE_MISMATCH:
            reasons.add("ARCHIVE_HASH_MISMATCH")
        elif archive["state"] != _sp.ARCHIVE_STATE_MATCH:
            reasons.add("ARCHIVE_INTEGRITY_NOT_VERIFIED")
        if _resolved_lookup(comp, "local_patches") == UNKNOWN:
            reasons.add("LOCAL_PATCH_INFO_UNKNOWN")
        if prov_comp is not None:
            pstatuses = set(prov_comp.get("statuses", []))
            if _sp.STATUS_METADATA_MISSING in pstatuses:
                reasons.add(_sp.STATUS_METADATA_MISSING)
            if _sp.STATUS_METADATA_INVALID in pstatuses:
                reasons.add(_sp.STATUS_METADATA_INVALID)
            if _sp.STATUS_PLACEHOLDER_VALUE in pstatuses:
                reasons.add(_sp.STATUS_PLACEHOLDER_VALUE)
            if _sp.STATUS_MUTABLE_REVISION_DECLARED in pstatuses:
                reasons.add(_sp.STATUS_MUTABLE_REVISION_DECLARED)
            for status_code in (
                _sp.STATUS_PATCH_HASH_MISMATCH,
                _sp.STATUS_PATCH_FILE_MISSING,
                _sp.STATUS_PATCH_CHECKSUM_MISSING,
                _sp.STATUS_PATCH_RECORD_MISMATCH,
                _sp.STATUS_TREE_MISMATCH,
                _sp.STATUS_UNEXPECTED_VENDOR_MODIFICATION,
                _sp.STATUS_UNEXPECTED_VENDOR_ADDITION,
                _sp.STATUS_VENDORED_SOURCE_MISSING,
            ):
                if status_code in pstatuses:
                    reasons.add(status_code)
            tree = prov_comp.get("tree_verification", {})
            if (
                isinstance(tree, dict)
                and tree.get("vendored_root")
                and tree.get("state")
                not in (
                    _sp.TREE_STATE_MATCH,
                    _sp.TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS,
                )
            ):
                reasons.add("SOURCE_TREE_NOT_VERIFIED")
        sorted_reasons = sorted(reasons)
        if sorted_reasons:
            strict_violations.append(
                {
                    "component": comp["component"],
                    "path": comp_path,
                    "reasons": sorted_reasons,
                }
            )
            outstanding.append(
                f"{comp['component']} ({comp_path}): {', '.join(sorted_reasons)}"
            )

    for top_finding in inventory["top_level_findings"]:
        outstanding.append(
            f"[{top_finding['code']}] {top_finding['source']}: {top_finding['message']}"
        )
    for top_finding in provenance_report.get("top_level_findings", []):
        if isinstance(top_finding, dict):
            outstanding.append(
                f"[{top_finding.get('code', UNKNOWN)}] "
                f"{top_finding.get('source', '')}: {top_finding.get('message', '')}"
            )

    files.sort(key=lambda item: item["fileName"])
    packages.sort(
        key=lambda item: (
            0 if item["SPDXID"] == ROOT_PACKAGE_ID else 1,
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

    if document_namespace:
        namespace = document_namespace
    else:
        namespace = (
            f"{REPOSITORY_URL}/spdx/source-dependencies/"
            f"{revision if revision != NOASSERTION else 'unknown'}"
        )

    document: Dict[str, Any] = {
        "spdxVersion": SPDX_VERSION,
        "dataLicense": "CC0-1.0",
        "SPDXID": DOCUMENT_ID,
        "name": "bharat-os-source-dependencies",
        "documentNamespace": namespace,
        "documentDescribes": [ROOT_PACKAGE_ID],
        "creationInfo": {
            "created": timestamp,
            "creators": [
                f"Tool: {TOOL_NAME}-{TOOL_VERSION}",
                "Organization: Bharat-OS",
            ],
            "comment": DISCLAIMER,
        },
        "comment": (
            "Repository-level source dependency SBOM built from the Bharat-OS "
            "third-party dependency inventory and source provenance verifier. "
            + DISCLAIMER
        ),
        "packages": packages,
        "files": files,
        "relationships": relationships,
    }

    validation_errors = validate_spdx_document(document)

    return {
        "document": document,
        "validation_errors": validation_errors,
        "strict_violations": strict_violations,
        "outstanding": outstanding,
        "had_scan_error": had_scan_error,
        "had_integrity_mismatch": bool(provenance_mismatch or archive_mismatches > 0),
        "counts": {
            "components_discovered": len(inventory["components"]),
            "components_represented": len(packages) - 1,
            "known_licenses": known_licenses,
            "unknown_licenses": unknown_licenses,
            "known_versions": known_versions,
            "unknown_versions": unknown_versions,
            "known_revisions": sum(
                1
                for comp in inventory["components"]
                if _resolved_value(comp, "revision") != UNKNOWN
            ),
            "archive_checksums_expected": archive_checksums_expected,
            "archive_verified": archive_verified,
            "archive_mismatches": archive_mismatches,
            "source_tree_verified_clean": sum(
                1
                for comp in provenance_report.get("components", [])
                if isinstance(comp, dict)
                and isinstance(comp.get("tree_verification"), dict)
                and comp["tree_verification"].get("state") == _sp.TREE_STATE_MATCH
            ),
            "source_tree_verified_with_modifications": sum(
                1
                for comp in provenance_report.get("components", [])
                if isinstance(comp, dict)
                and isinstance(comp.get("tree_verification"), dict)
                and comp["tree_verification"].get("state")
                == _sp.TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS
            ),
            "local_patch_records": sum(
                len(
                    (comp.get("provenance") or {}).get("local_patch_records", [])
                )
                for comp in provenance_report.get("components", [])
                if isinstance(comp, dict)
            ),
            "modified_vendored_files": sum(
                len((comp.get("tree_verification") or {}).get("modified_files", []))
                for comp in provenance_report.get("components", [])
                if isinstance(comp, dict)
            ),
            "added_vendored_files": sum(
                len((comp.get("tree_verification") or {}).get("added_files", []))
                for comp in provenance_report.get("components", [])
                if isinstance(comp, dict)
            ),
            "license_files_hashed": total_license_files,
        },
        "revision": revision,
        "repository_url": root_download_location,
    }


def serialize_sbom(document: Dict[str, Any]) -> str:
    """Serialize the SPDX document deterministically."""
    return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


# ---------------------------------------------------------------------------
# Human-readable summary
# ---------------------------------------------------------------------------


def format_summary(
    result: Dict[str, Any],
    *,
    output_display: str,
    output_size_bytes: int,
    elapsed_seconds: float,
) -> str:
    """Format a deterministic human-readable generation summary (no date except SPDX)."""
    counts = result["counts"]
    lines: List[str] = [
        "Bharat-OS Repository-Level Source Dependency SBOM (SPDX 2.3 JSON)",
        "=================================================================",
        "Scope: repository-level source dependency SBOM, not an exact inventory",
        "of any compiled OS image. No legal compliance or vulnerability claim.",
        f"Bharat-OS source revision: {result['revision']}",
        f"Output: {output_display} ({output_size_bytes} bytes)",
        f"Execution time: {elapsed_seconds:.3f} s",
        "",
        "Summary:",
        f"  Total components discovered:          {counts['components_discovered']}",
        f"  Total components represented:         {counts['components_represented']}",
        f"  Components with known licenses:       {counts['known_licenses']}",
        f"  Components with unknown licenses:     {counts['unknown_licenses']}",
        f"  Components with known versions:       {counts['known_versions']}",
        f"  Components with unknown versions:     {counts['unknown_versions']}",
        f"  Components with known revisions:      {counts['known_revisions']}",
        f"  Components with verified source:      {counts['archive_verified']}",
        f"  Source trees verified (clean):        {counts['source_tree_verified_clean']}",
        f"  Source trees verified (local mods):   {counts['source_tree_verified_with_modifications']}",
        f"  Structured local patch records:       {counts['local_patch_records']}",
        f"  Modified vendored files (declared):   {counts['modified_vendored_files']}",
        f"  Added vendored files (declared):      {counts['added_vendored_files']}",
        f"  Valid declared source checksums:      {counts['archive_checksums_expected']}",
        f"  License evidence files hashed:        {counts['license_files_hashed']}",
        f"  SPDX schema validation errors:        {len(result['validation_errors'])}",
        f"  Strict policy violations:             {len(result['strict_violations'])}",
    ]
    if result["outstanding"]:
        lines.extend(["", "Outstanding metadata problems:"])
        for item in result["outstanding"]:
            lines.append(f"  - {item}")
    else:
        lines.extend(["", "Outstanding metadata problems: none"])
    if result["validation_errors"]:
        lines.extend(["", "SPDX validation errors:"])
        for err in result["validation_errors"]:
            lines.append(f"  - {err}")
    lines.extend(["", f"Note: {DISCLAIMER}"])
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog=TOOL_NAME,
        description=(
            "Deterministic, offline SPDX 2.3 JSON SBOM generator for Bharat-OS "
            "repository-level third-party source dependencies."
        ),
        epilog=(
            "Exit codes: 0 = SBOM generated and valid; "
            "1 = archive checksum mismatch or --strict policy violations; "
            "2 = CLI, inventory input, filesystem, execution, or SPDX validation error."
        ),
    )
    parser.add_argument(
        "--format",
        choices=("spdx-json",),
        default="spdx-json",
        help="SBOM output format (default: spdx-json).",
    )
    parser.add_argument(
        "--output",
        default="-",
        help="Output file path for the SBOM, or '-' for stdout (default: -).",
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=default_repo_root(),
        help="Repository root path (default: inferred Bharat-OS root).",
    )
    parser.add_argument(
        "--directory",
        action="append",
        dest="directories",
        default=None,
        help=(
            "Third-party directory relative to --repo-root. May be repeated. "
            "Defaults to 'third_party'."
        ),
    )
    parser.add_argument(
        "--inventory",
        type=Path,
        default=None,
        help="Read an existing FB-007 inventory JSON report instead of scanning.",
    )
    parser.add_argument(
        "--archive",
        action="append",
        dest="archives",
        default=None,
        metavar="COMPONENT=PATH",
        help=(
            "Local source archive mapping for checksum verification. "
            "May be repeated; reuses source_provenance verification."
        ),
    )
    parser.add_argument(
        "--timestamp",
        default=None,
        help=(
            "Explicit ISO 8601 creation timestamp (UTC normalized). "
            "If omitted, SOURCE_DATE_EPOCH is used when set; otherwise current UTC."
        ),
    )
    parser.add_argument(
        "--document-namespace",
        default=None,
        help="Override the SPDX documentNamespace URI (default derived from revision).",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help=(
            "Exit 1 when metadata is incomplete/unknown, source checksums are "
            "missing/placeholder/invalid/unverified, revisions are mutable, or "
            "local patch information is unknown."
        ),
    )
    parser.add_argument(
        "--quiet",
        action="store_true",
        help="Suppress the human-readable summary.",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return int(exc.code) if isinstance(exc.code, int) else 2

    start = time.monotonic()
    directories = args.directories if args.directories else ["third_party"]

    try:
        timestamp = resolve_creation_timestamp(args.timestamp)
        archive_mappings: List[Tuple[str, Path]] = []
        for raw_mapping in args.archives or ():
            archive_mappings.append(_sp.parse_archive_mapping_arg(raw_mapping))

        inventory_report = None
        inventory_scan_error = False
        if args.inventory is not None:
            inventory_report = load_inventory_file(args.inventory)

        result = build_sbom(
            args.repo_root,
            directories,
            timestamp,
            inventory_report=inventory_report,
            inventory_had_scanner_error=inventory_scan_error,
            archive_mappings=archive_mappings,
            document_namespace=args.document_namespace,
        )
    except InventoryInputError as exc:
        print(f"Inventory input error: {exc}", file=sys.stderr)
        return 2
    except SbomError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2
    except _li.ScannerError as exc:
        print(f"Scanner error: {exc}", file=sys.stderr)
        return 2
    except Exception as exc:  # pragma: no cover - defensive top-level guard
        print(f"SBOM generation error: {type(exc).__name__}: {exc}", file=sys.stderr)
        return 2

    if result["validation_errors"]:
        print("SPDX validation failed; no SBOM written:", file=sys.stderr)
        for err in result["validation_errors"]:
            print(f"  - {err}", file=sys.stderr)
        return 2

    serialized = serialize_sbom(result["document"])
    encoded = serialized.encode("utf-8")

    output_is_stdout = args.output == "-"
    if output_is_stdout:
        try:
            sys.stdout.write(serialized)
            sys.stdout.flush()
        except OSError as exc:
            print(f"Error: unable to write SBOM to stdout ({type(exc).__name__})", file=sys.stderr)
            return 2
        output_display = "<stdout>"
    else:
        output_path = Path(args.output)
        try:
            if output_path.exists() and output_path.is_dir():
                raise SbomError(f"output path is a directory: {output_path}")
            output_path.parent.mkdir(parents=True, exist_ok=True)
            output_path.write_bytes(encoded)
        except (OSError, SbomError) as exc:
            print(f"Error: unable to write SBOM '{output_path}': {exc}", file=sys.stderr)
            return 2
        output_display = output_path.as_posix()

    elapsed = time.monotonic() - start
    summary = format_summary(
        result,
        output_display=output_display,
        output_size_bytes=len(encoded),
        elapsed_seconds=elapsed,
    )
    if not args.quiet:
        if output_is_stdout:
            sys.stderr.write(summary)
        else:
            sys.stdout.write(summary)

    if result["had_scan_error"]:
        return 2
    if result["had_integrity_mismatch"]:
        return 1
    if args.strict and result["strict_violations"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
