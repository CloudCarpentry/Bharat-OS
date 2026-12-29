#!/usr/bin/env python3
"""Read-only third-party license and dependency inventory scanner for Bharat-OS.

Discovers third-party components dynamically, collects local and upstream
licensing and provenance evidence, and emits deterministic reports in text,
JSON, or Markdown format.

This tool is strictly read-only and offline:
- It never modifies repository files or third-party components.
- It never fetches data from the network.
- It never invents missing versions, revisions, sources, or license IDs.
- It does not perform legal compatibility analysis or certify compliance.

Exit codes:
    0: Inventory scan completed successfully (and strict checks passed if
       --strict was specified).
    1: Explicit --strict mode requirements were not satisfied.
       Strict mode fails when any discovered component has any of:
         - LICENSE_EVIDENCE_MISSING
         - VERSION_UNKNOWN
         - SOURCE_UNKNOWN
         - REVISION_UNKNOWN
         - LICENSE_ID_UNKNOWN
         - METADATA_INVALID
    2: Scanner execution, CLI argument, or filesystem error (e.g., missing or
       unreadable --repo-root / --directory, or SCAN_ERROR during traversal).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import stat
import sys
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Set, Tuple

try:
    import tomllib  # Python 3.11+
except ImportError:  # pragma: no cover - Python < 3.11 fallback
    tomllib = None  # type: ignore[assignment]


SCHEMA_VERSION = "1.0"
UNKNOWN = "UNKNOWN"

# Component-level inventory status codes
STATUS_LICENSE_EVIDENCE_FOUND = "LICENSE_EVIDENCE_FOUND"
STATUS_LICENSE_EVIDENCE_MISSING = "LICENSE_EVIDENCE_MISSING"
STATUS_VERSION_UNKNOWN = "VERSION_UNKNOWN"
STATUS_SOURCE_UNKNOWN = "SOURCE_UNKNOWN"
STATUS_REVISION_UNKNOWN = "REVISION_UNKNOWN"
STATUS_LICENSE_ID_UNKNOWN = "LICENSE_ID_UNKNOWN"
STATUS_METADATA_INVALID = "METADATA_INVALID"
STATUS_SCAN_ERROR = "SCAN_ERROR"

# Strict-mode failure conditions (exit code 1)
STRICT_FAILURE_STATUSES = frozenset(
    {
        STATUS_LICENSE_EVIDENCE_MISSING,
        STATUS_VERSION_UNKNOWN,
        STATUS_SOURCE_UNKNOWN,
        STATUS_REVISION_UNKNOWN,
        STATUS_LICENSE_ID_UNKNOWN,
        STATUS_METADATA_INVALID,
    }
)

DISCLAIMER = (
    "Inventory findings are factual repository evidence only and do not "
    "constitute legal advice, license compatibility analysis, or compliance "
    "certification. Human review is required."
)

# Directories excluded from component discovery and recursive traversal
EXCLUDED_DIR_NAMES = frozenset(
    {
        ".cache",
        ".eggs",
        ".git",
        ".hg",
        ".mypy_cache",
        ".pytest_cache",
        ".ruff_cache",
        ".svn",
        ".tox",
        ".venv",
        "__pycache__",
        "artifacts",
        "build",
        "cmakefiles",
        "dist",
        "node_modules",
        "out",
        "target",
        "venv",
    }
)

# Extensions excluded from license-file matching to avoid matching source/binary files
EXCLUDED_LICENSE_EXTENSIONS = frozenset(
    {
        ".a",
        ".asm",
        ".bat",
        ".bin",
        ".bmp",
        ".bz2",
        ".c",
        ".cc",
        ".cjs",
        ".cmake",
        ".cmd",
        ".cpp",
        ".cxx",
        ".dll",
        ".dylib",
        ".elf",
        ".exe",
        ".gif",
        ".go",
        ".gz",
        ".h",
        ".hh",
        ".hpp",
        ".hxx",
        ".ico",
        ".java",
        ".jpeg",
        ".jpg",
        ".js",
        ".jsx",
        ".kt",
        ".lib",
        ".mjs",
        ".mk",
        ".o",
        ".obj",
        ".otf",
        ".pdf",
        ".php",
        ".png",
        ".ps1",
        ".py",
        ".pyc",
        ".pyo",
        ".rb",
        ".rs",
        ".s",
        ".sh",
        ".so",
        ".svg",
        ".tar",
        ".ts",
        ".tsx",
        ".ttf",
        ".webp",
        ".woff",
        ".woff2",
        ".xz",
        ".zip",
        ".7z",
    }
)

LICENSE_DIR_NAMES = frozenset({"licenses", "licences"})
LICENSE_NAME_PREFIXES = (
    "license",
    "licence",
    "copying",
    "notice",
    "copyright",
    "unlicense",
)

# Conservative heuristic text fingerprints (never treated as definitive legal classification)
HEURISTIC_LICENSE_PATTERNS: Tuple[Tuple[str, Tuple[str, ...], str], ...] = (
    (
        "MIT",
        (
            "permission is hereby granted, free of charge",
            "in the software without restriction",
        ),
        "MIT permission grant clause",
    ),
    (
        "Apache-2.0",
        ("apache license", "version 2.0, january 2004"),
        "Apache License Version 2.0 header",
    ),
    (
        "GPL-2.0",
        ("gnu general public license", "version 2, june 1991"),
        "GNU General Public License Version 2 header",
    ),
    (
        "GPL-3.0",
        ("gnu general public license", "version 3, 29 june 2007"),
        "GNU General Public License Version 3 header",
    ),
    (
        "LGPL-2.1",
        ("gnu lesser general public license", "version 2.1, february 1999"),
        "GNU Lesser General Public License Version 2.1 header",
    ),
    (
        "LGPL-3.0",
        ("gnu lesser general public license", "version 3, 29 june 2007"),
        "GNU Lesser General Public License Version 3 header",
    ),
    (
        "BSD-3-Clause",
        (
            "redistribution and use in source and binary forms",
            "neither the name of",
        ),
        "BSD 3-Clause redistribution and endorsement clauses",
    ),
    (
        "BSD-2-Clause",
        (
            "redistribution and use in source and binary forms",
            "redistributions in binary form must reproduce",
        ),
        "BSD 2-Clause redistribution clauses",
    ),
    (
        "ISC",
        (
            "permission to use, copy, modify, and/or distribute this software",
            "for any purpose with or without fee",
        ),
        "ISC permission clause",
    ),
    (
        "Zlib",
        (
            "this software is provided 'as-is', without any express or implied warranty",
            "altered source versions must be plainly marked",
        ),
        "zlib/libpng warranty and altered-source clauses",
    ),
    (
        "MPL-2.0",
        ("mozilla public license", "version 2.0"),
        "Mozilla Public License Version 2.0 header",
    ),
    (
        "BSL-1.0",
        ("boost software license - version 1.0",),
        "Boost Software License 1.0 header",
    ),
    (
        "Unlicense",
        ("this is free and unencumbered software released into the public domain",),
        "Unlicense public domain dedication",
    ),
)

SPDX_LINE_RE = re.compile(
    r"SPDX-License-Identifier\s*:\s*([^\r\n]+)", re.IGNORECASE
)
SPDX_OPERATORS = frozenset({"AND", "OR", "WITH"})
SPDX_TOKEN_RE = re.compile(r"[A-Za-z0-9.+_-]+")
MARKDOWN_KV_RE = re.compile(
    r"^\s*(?:[-*+]\s*)?(?:\*\*|__)?([A-Za-z][A-Za-z0-9 _/-]{1,32}?)(?:\*\*|__)?\s*:\s*(?:\*\*|__)?\s*(.+?)\s*$"
)
MARKDOWN_LINK_RE = re.compile(r"\[[^\]]*\]\(([^)]+)\)")
URL_RE = re.compile(r"https?://[^\s)>'\"]+")
CMAKE_SET_RE = re.compile(
    r"set\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s+\"?([0-9]+(?:\.[0-9]+){1,3}(?:[-+][A-Za-z0-9._-]+)?)\"?\s*\)",
    re.IGNORECASE,
)
CMAKE_PROJECT_RE = re.compile(
    r"project\s*\(([^)]*)\)", re.IGNORECASE | re.DOTALL
)

MAX_TEXT_READ_BYTES = 256 * 1024
HASH_CHUNK_BYTES = 64 * 1024


class ScannerError(Exception):
    """Raised when a top-level scanner/filesystem precondition fails."""


def to_repo_rel_posix(path: Path, repo_root: Path) -> str:
    """Return a normalized POSIX repository-relative path without host prefixes."""
    try:
        rel = path.relative_to(repo_root)
    except ValueError:
        rel = Path(os.path.relpath(path, repo_root))
    return rel.as_posix()


def is_within_repo(candidate: Path, repo_root: Path) -> bool:
    """Return True if candidate resolves inside (or equal to) repo_root."""
    try:
        resolved = candidate.resolve(strict=False)
        root_resolved = repo_root.resolve(strict=False)
        return resolved.is_relative_to(root_resolved)
    except (OSError, ValueError):
        return False


def is_excluded_dir(name: str) -> bool:
    """Return True if directory name is a generated build artifact or cache."""
    return name.lower() in EXCLUDED_DIR_NAMES


def is_license_filename(filename: str, in_licenses_dir: bool) -> bool:
    """Return True if filename represents a license, notice, or copyright document."""
    if not filename or filename.startswith("."):
        return False
    lower = filename.lower()
    suffix = Path(lower).suffix
    if suffix in EXCLUDED_LICENSE_EXTENSIONS:
        return False
    if in_licenses_dir:
        return True
    for prefix in LICENSE_NAME_PREFIXES:
        if lower == prefix:
            return True
        if (
            lower.startswith(prefix + ".")
            or lower.startswith(prefix + "_")
            or lower.startswith(prefix + "-")
        ):
            return True
    return False


def sha256_file(path: Path) -> Tuple[str, int]:
    """Compute SHA-256 hex digest and byte length of a file."""
    hasher = hashlib.sha256()
    total_size = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(HASH_CHUNK_BYTES)
            if not chunk:
                break
            hasher.update(chunk)
            total_size += len(chunk)
    return hasher.hexdigest(), total_size


def read_text_prefix(path: Path, max_bytes: int = MAX_TEXT_READ_BYTES) -> str:
    """Read up to max_bytes of a file as UTF-8 with replacement for invalid bytes."""
    with path.open("rb") as fh:
        raw = fh.read(max_bytes)
    return raw.decode("utf-8", errors="replace")


def clean_spdx_expression(raw: str) -> str:
    """Strip comment delimiters and excess whitespace from an SPDX expression."""
    cleaned = raw.strip()
    for trailer in ("*/", "-->", "*)", "-->"):
        if trailer in cleaned:
            cleaned = cleaned.split(trailer, 1)[0].strip()
    cleaned = cleaned.strip("`\"' ")
    cleaned = re.sub(r"\s+", " ", cleaned)
    return cleaned


def parse_spdx_expression(expr: str) -> Dict[str, Any]:
    """Parse an SPDX-like license expression while preserving AND/OR/WITH."""
    cleaned = clean_spdx_expression(expr)
    tokens = SPDX_TOKEN_RE.findall(cleaned)
    operators: Set[str] = set()
    identifiers: Set[str] = set()

    for tok in tokens:
        upper = tok.upper()
        if upper in SPDX_OPERATORS:
            operators.add(upper)
        else:
            identifiers.add(tok)

    return {
        "expression": cleaned,
        "operators": sorted(operators),
        "identifiers": sorted(identifiers),
    }


def extract_spdx_from_text(text: str) -> List[Dict[str, Any]]:
    """Extract explicit SPDX-License-Identifier lines from text."""
    seen: Set[str] = set()
    results: List[Dict[str, Any]] = []
    for match in SPDX_LINE_RE.finditer(text):
        cleaned = clean_spdx_expression(match.group(1))
        if cleaned and cleaned not in seen:
            seen.add(cleaned)
            results.append(parse_spdx_expression(cleaned))
    results.sort(key=lambda item: item["expression"])
    return results


def detect_heuristic_licenses(text: str, rel_path: str) -> List[Dict[str, Any]]:
    """Conservatively match well-known license text phrases, marked heuristic."""
    normalized = re.sub(r"\s+", " ", text.lower())
    matches: List[Dict[str, Any]] = []
    matched_ids: Set[str] = set()

    for lic_id, phrases, evidence_desc in HEURISTIC_LICENSE_PATTERNS:
        if lic_id == "BSD-2-Clause" and "BSD-3-Clause" in matched_ids:
            continue
        if all(phrase in normalized for phrase in phrases):
            matched_ids.add(lic_id)
            matches.append(
                {
                    "candidate_id": lic_id,
                    "confidence": "heuristic",
                    "evidence": evidence_desc,
                    "source": rel_path,
                }
            )
    matches.sort(key=lambda item: item["candidate_id"])
    return matches


def extract_url_or_value(raw_value: str) -> str:
    """Extract a clean URL from a markdown link or plain text value."""
    val = raw_value.strip().strip("`\"' ")
    link_match = MARKDOWN_LINK_RE.search(val)
    if link_match:
        return link_match.group(1).strip()
    url_match = URL_RE.search(val)
    if url_match:
        return url_match.group(0).rstrip(".,;")
    return val


def parse_readme_metadata(path: Path, rel_path: str) -> Dict[str, Any]:
    """Extract explicit Key: Value metadata lines from a README file."""
    text = read_text_prefix(path, max_bytes=64 * 1024)
    extracted: Dict[str, Any] = {"source": rel_path}
    for line in text.splitlines()[:120]:
        match = MARKDOWN_KV_RE.match(line)
        if not match:
            continue
        key = match.group(1).strip().lower()
        val = match.group(2).strip().strip("` ")
        if not val:
            continue
        if key == "version" and "version" not in extracted:
            extracted["version"] = val
        elif key in ("upstream", "source", "repository", "repo", "url") and "repository_url" not in extracted:
            extracted["repository_url"] = extract_url_or_value(val)
        elif key in ("commit", "revision", "rev", "ref") and "revision" not in extracted:
            extracted["revision"] = val
        elif key in ("license", "spdx-license-identifier") and "license" not in extracted:
            extracted["license"] = clean_spdx_expression(val)
    spdx_lines = extract_spdx_from_text(text)
    if spdx_lines and "license" not in extracted:
        extracted["license"] = spdx_lines[0]["expression"]
    return extracted


def parse_patches_md(path: Path, rel_path: str) -> Dict[str, Any]:
    """Extract local patch summary from PATCHES.md."""
    text = read_text_prefix(path, max_bytes=64 * 1024)
    content_lines = [
        line.strip()
        for line in text.splitlines()
        if line.strip() and not line.strip().startswith("#")
    ]
    summary = " ".join(content_lines)[:300] if content_lines else ""
    no_patches = bool(
        re.search(r"\bno\s+local\s+patches\b|\bnone\b", summary, re.IGNORECASE)
    )
    return {
        "source": rel_path,
        "has_local_patches": not no_patches if summary else None,
        "summary": summary or UNKNOWN,
    }


def parse_source_json(
    path: Path, rel_path: str
) -> Tuple[Dict[str, Any], List[str], List[Dict[str, str]]]:
    """Parse and validate SOURCE.json.

    Returns (metadata_dict, validation_errors, review_findings).
    """
    errors: List[str] = []
    findings: List[Dict[str, str]] = []
    try:
        raw_text = read_text_prefix(path)
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        errors.append(f"{rel_path}: invalid JSON ({exc.msg} at line {exc.lineno})")
        return {"source": rel_path, "valid": False}, errors, findings
    except OSError as exc:
        errors.append(f"{rel_path}: read error ({type(exc).__name__})")
        return {"source": rel_path, "valid": False}, errors, findings

    if not isinstance(data, dict):
        errors.append(
            f"{rel_path}: expected JSON object at root, got {type(data).__name__}"
        )
        return {"source": rel_path, "valid": False}, errors, findings

    parsed: Dict[str, Any] = {"source": rel_path, "valid": True}

    def check_str_field(field_names: Sequence[str], out_key: str) -> None:
        for fname in field_names:
            if fname in data:
                val = data[fname]
                if val is None:
                    continue
                if not isinstance(val, str):
                    errors.append(
                        f"{rel_path}: field '{fname}' must be string, got {type(val).__name__}"
                    )
                    parsed["valid"] = False
                    return
                stripped = val.strip()
                if stripped:
                    parsed[out_key] = stripped
                return

    check_str_field(("name",), "name")
    check_str_field(("version",), "version")
    check_str_field(("tag",), "tag")
    check_str_field(("commit", "revision"), "revision")
    check_str_field(("repository", "url", "source"), "repository_url")
    check_str_field(("license", "spdx_license"), "license")
    check_str_field(("archive_sha256",), "archive_sha256")
    check_str_field(("archive_url",), "archive_url")
    check_str_field(("vendoring_method",), "vendoring_method")

    if "source_comparison" in data:
        sc = data["source_comparison"]
        if isinstance(sc, dict):
            parsed["source_comparison"] = sc
        else:
            errors.append(
                f"{rel_path}: field 'source_comparison' must be object, got {type(sc).__name__}"
            )
            parsed["valid"] = False

    if "local_patches" in data:
        lp = data["local_patches"]
        if isinstance(lp, list):
            if all(isinstance(item, (str, dict)) for item in lp):
                parsed["local_patches"] = lp
            else:
                errors.append(
                    f"{rel_path}: field 'local_patches' list must contain strings or objects"
                )
                parsed["valid"] = False
        elif isinstance(lp, (str, bool)):
            parsed["local_patches"] = lp
        elif lp is not None:
            errors.append(
                f"{rel_path}: field 'local_patches' must be list, string, or boolean, got {type(lp).__name__}"
            )
            parsed["valid"] = False

    if parsed.get("archive_sha256", "").lower() == "placeholder":
        findings.append(
            {
                "code": "PLACEHOLDER_ARCHIVE_SHA256",
                "message": f"{rel_path}: archive_sha256 is set to 'placeholder'",
                "source": rel_path,
            }
        )

    return parsed, errors, findings


def parse_package_json(
    path: Path, rel_path: str
) -> Tuple[Dict[str, Any], List[str]]:
    """Extract upstream metadata from package.json."""
    errors: List[str] = []
    try:
        data = json.loads(read_text_prefix(path))
    except json.JSONDecodeError as exc:
        return {"source": rel_path, "valid": False}, [
            f"{rel_path}: invalid JSON ({exc.msg} at line {exc.lineno})"
        ]
    except OSError as exc:
        return {"source": rel_path, "valid": False}, [
            f"{rel_path}: read error ({type(exc).__name__})"
        ]

    if not isinstance(data, dict):
        return {"source": rel_path, "valid": False}, [
            f"{rel_path}: expected JSON object at root, got {type(data).__name__}"
        ]

    parsed: Dict[str, Any] = {"source": rel_path, "valid": True}
    for key in ("name", "version"):
        if key in data and data[key] is not None:
            if isinstance(data[key], str) and data[key].strip():
                parsed[key] = data[key].strip()
            elif not isinstance(data[key], str):
                errors.append(
                    f"{rel_path}: field '{key}' must be string, got {type(data[key]).__name__}"
                )
                parsed["valid"] = False

    if "license" in data and data["license"] is not None:
        lic = data["license"]
        if isinstance(lic, str) and lic.strip():
            parsed["license"] = clean_spdx_expression(lic)
        elif isinstance(lic, dict) and isinstance(lic.get("type"), str) and lic["type"].strip():
            parsed["license"] = clean_spdx_expression(lic["type"])
        else:
            errors.append(
                f"{rel_path}: field 'license' must be string or object with 'type'"
            )
            parsed["valid"] = False

    if "repository" in data and data["repository"] is not None:
        repo = data["repository"]
        if isinstance(repo, str) and repo.strip():
            parsed["repository_url"] = repo.strip()
        elif isinstance(repo, dict) and isinstance(repo.get("url"), str) and repo["url"].strip():
            parsed["repository_url"] = repo["url"].strip()
        else:
            errors.append(
                f"{rel_path}: field 'repository' must be string or object with 'url'"
            )
            parsed["valid"] = False

    return parsed, errors


def parse_toml_package(
    path: Path, rel_path: str, kind: str
) -> Tuple[Dict[str, Any], List[str]]:
    """Extract upstream metadata from Cargo.toml or pyproject.toml."""
    if tomllib is None:  # pragma: no cover
        return {"source": rel_path, "valid": True}, []
    errors: List[str] = []
    try:
        data = tomllib.loads(read_text_prefix(path))
    except Exception as exc:
        return {"source": rel_path, "valid": False}, [
            f"{rel_path}: invalid TOML ({type(exc).__name__})"
        ]

    if not isinstance(data, dict):
        return {"source": rel_path, "valid": False}, [
            f"{rel_path}: expected TOML table at root"
        ]

    section_name = "package" if kind == "cargo" else "project"
    section = data.get(section_name)
    parsed: Dict[str, Any] = {"source": rel_path, "valid": True}
    if not isinstance(section, dict):
        return parsed, errors

    for key in ("name", "version"):
        val = section.get(key)
        if isinstance(val, str) and val.strip():
            parsed[key] = val.strip()

    lic = section.get("license")
    if isinstance(lic, str) and lic.strip():
        parsed["license"] = clean_spdx_expression(lic)
    elif isinstance(lic, dict) and isinstance(lic.get("text"), str) and lic["text"].strip():
        parsed["license"] = clean_spdx_expression(lic["text"])

    repo = section.get("repository")
    if isinstance(repo, str) and repo.strip():
        parsed["repository_url"] = repo.strip()
    elif isinstance(section.get("urls"), dict):
        urls = section["urls"]
        for url_key in ("Repository", "Source", "Homepage", "repository", "source", "homepage"):
            uval = urls.get(url_key)
            if isinstance(uval, str) and uval.strip():
                parsed["repository_url"] = uval.strip()
                break

    return parsed, errors


def parse_cmake_metadata(path: Path, rel_path: str) -> Dict[str, Any]:
    """Extract explicit project name and literal version from CMakeLists.txt."""
    text = read_text_prefix(path, max_bytes=64 * 1024)
    # Strip CMake line comments
    uncommented = "\n".join(line.split("#", 1)[0] for line in text.splitlines())
    vars_map: Dict[str, str] = {}
    for m in CMAKE_SET_RE.finditer(uncommented):
        vars_map[m.group(1)] = m.group(2)

    parsed: Dict[str, Any] = {"source": rel_path}
    proj_match = CMAKE_PROJECT_RE.search(uncommented)
    if not proj_match:
        return parsed

    tokens = re.findall(r'"[^"]*"|\S+', proj_match.group(1))
    if tokens:
        name = tokens[0].strip('"')
        if name and not name.startswith("${"):
            parsed["name"] = name
    for idx, tok in enumerate(tokens):
        if tok.upper() == "VERSION" and idx + 1 < len(tokens):
            raw_ver = tokens[idx + 1].strip('"')
            var_match = re.fullmatch(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}", raw_ver)
            if var_match:
                resolved = vars_map.get(var_match.group(1))
                if resolved:
                    parsed["version"] = resolved
            elif re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,3}(?:[-+][A-Za-z0-9._-]+)?", raw_ver):
                parsed["version"] = raw_ver
            break
    return parsed


def scan_component(
    component_dir: Path,
    scan_root_rel: str,
    repo_root: Path,
) -> Dict[str, Any]:
    """Scan a single third-party component directory."""
    comp_rel = to_repo_rel_posix(component_dir, repo_root)
    comp_name = component_dir.name

    statuses: Set[str] = set()
    findings: List[Dict[str, str]] = []
    license_files: List[Dict[str, Any]] = []
    local_metadata: Dict[str, Any] = {}
    upstream_metadata: Dict[str, Any] = {}
    metadata_errors: List[str] = []
    scan_errors: List[str] = []

    # 1. Discover license files recursively with strict symlink & cycle safety
    visited_dirs: Set[Tuple[int, int]] = set()
    try:
        root_stat = component_dir.stat()
        visited_dirs.add((root_stat.st_dev, root_stat.st_ino))
    except OSError as exc:
        msg = f"{comp_rel}: unable to stat component directory ({type(exc).__name__})"
        scan_errors.append(msg)
        statuses.add(STATUS_SCAN_ERROR)
        findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": comp_rel})

    def walk_dir(current_dir: Path, in_licenses_dir: bool, in_upstream: bool) -> None:
        try:
            with os.scandir(current_dir) as it:
                entries = sorted(list(it), key=lambda e: e.name)
        except OSError as exc:
            rel_cur = to_repo_rel_posix(current_dir, repo_root)
            msg = f"{rel_cur}: unable to read directory ({type(exc).__name__})"
            scan_errors.append(msg)
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel_cur})
            return

        for entry in entries:
            entry_path = Path(entry.path)
            entry_rel = to_repo_rel_posix(entry_path, repo_root)

            try:
                is_link = entry.is_symlink()
            except OSError as exc:
                msg = f"{entry_rel}: unable to inspect entry ({type(exc).__name__})"
                scan_errors.append(msg)
                statuses.add(STATUS_SCAN_ERROR)
                findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": entry_rel})
                continue

            if is_link:
                if not is_within_repo(entry_path, repo_root):
                    findings.append(
                        {
                            "code": "SYMLINK_ESCAPES_REPO",
                            "message": f"{entry_rel}: skipped symlink resolving outside repository root",
                            "source": entry_rel,
                        }
                    )
                    continue
                if not entry_path.exists():
                    findings.append(
                        {
                            "code": "BROKEN_SYMLINK",
                            "message": f"{entry_rel}: skipped broken symlink",
                            "source": entry_rel,
                        }
                    )
                    continue

            try:
                st = entry_path.stat()
            except OSError as exc:
                msg = f"{entry_rel}: unable to stat entry ({type(exc).__name__})"
                scan_errors.append(msg)
                statuses.add(STATUS_SCAN_ERROR)
                findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": entry_rel})
                continue

            if stat.S_ISDIR(st.st_mode):
                if is_excluded_dir(entry.name):
                    continue
                dir_key = (st.st_dev, st.st_ino)
                if dir_key in visited_dirs:
                    continue
                visited_dirs.add(dir_key)
                next_in_licenses = in_licenses_dir or (
                    entry.name.lower() in LICENSE_DIR_NAMES
                )
                next_in_upstream = in_upstream or (
                    current_dir == component_dir and entry.name.lower() == "upstream"
                )
                walk_dir(entry_path, next_in_licenses, next_in_upstream)
            elif stat.S_ISREG(st.st_mode):
                if is_license_filename(entry.name, in_licenses_dir):
                    try:
                        digest, size_bytes = sha256_file(entry_path)
                        text = read_text_prefix(entry_path)
                    except OSError as exc:
                        msg = f"{entry_rel}: unable to read license file ({type(exc).__name__})"
                        scan_errors.append(msg)
                        statuses.add(STATUS_SCAN_ERROR)
                        findings.append(
                            {"code": STATUS_SCAN_ERROR, "message": msg, "source": entry_rel}
                        )
                        continue

                    spdx_ids = extract_spdx_from_text(text)
                    heuristics = detect_heuristic_licenses(text, entry_rel)
                    license_files.append(
                        {
                            "path": entry_rel,
                            "filename": entry.name,
                            "scope": "upstream" if in_upstream else "local",
                            "size_bytes": size_bytes,
                            "sha256": digest,
                            "spdx_identifiers": spdx_ids,
                            "heuristic_matches": heuristics,
                        }
                    )

    if not scan_errors:
        walk_dir(component_dir, in_licenses_dir=False, in_upstream=False)

    license_files.sort(key=lambda item: item["path"])

    # 2. Extract local metadata (component root, outside upstream/)
    def safe_local_file(filename: str) -> Optional[Path]:
        candidate = component_dir / filename
        if candidate.is_symlink() and not is_within_repo(candidate, repo_root):
            rel = to_repo_rel_posix(candidate, repo_root)
            findings.append(
                {
                    "code": "SYMLINK_ESCAPES_REPO",
                    "message": f"{rel}: skipped metadata symlink resolving outside repository root",
                    "source": rel,
                }
            )
            return None
        if candidate.is_file():
            return candidate
        return None

    source_json_path = safe_local_file("SOURCE.json")
    if source_json_path is not None:
        rel = to_repo_rel_posix(source_json_path, repo_root)
        sj_data, sj_errs, sj_findings = parse_source_json(source_json_path, rel)
        local_metadata["source_json"] = sj_data
        metadata_errors.extend(sj_errs)
        findings.extend(sj_findings)

    version_path = safe_local_file("VERSION")
    if version_path is not None:
        rel = to_repo_rel_posix(version_path, repo_root)
        try:
            lines = [
                ln.strip()
                for ln in read_text_prefix(version_path, 4096).splitlines()
                if ln.strip()
            ]
            if lines:
                local_metadata["version_file"] = {"source": rel, "version": lines[0]}
            else:
                metadata_errors.append(f"{rel}: VERSION file is empty")
        except OSError as exc:
            msg = f"{rel}: unable to read VERSION ({type(exc).__name__})"
            scan_errors.append(msg)
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})

    readme_bharat = safe_local_file("README.bharat.md")
    if readme_bharat is not None:
        rel = to_repo_rel_posix(readme_bharat, repo_root)
        try:
            local_metadata["readme_bharat"] = parse_readme_metadata(readme_bharat, rel)
        except OSError as exc:
            msg = f"{rel}: unable to read README.bharat.md ({type(exc).__name__})"
            scan_errors.append(msg)
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})

    readme_local = safe_local_file("README.md")
    if readme_local is not None:
        rel = to_repo_rel_posix(readme_local, repo_root)
        try:
            local_metadata["readme"] = parse_readme_metadata(readme_local, rel)
        except OSError as exc:
            msg = f"{rel}: unable to read README.md ({type(exc).__name__})"
            scan_errors.append(msg)
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})

    patches_md = safe_local_file("PATCHES.md")
    if patches_md is not None:
        rel = to_repo_rel_posix(patches_md, repo_root)
        try:
            local_metadata["patches_md"] = parse_patches_md(patches_md, rel)
        except OSError as exc:
            msg = f"{rel}: unable to read PATCHES.md ({type(exc).__name__})"
            scan_errors.append(msg)
            statuses.add(STATUS_SCAN_ERROR)
            findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})

    # 3. Extract upstream metadata (prefer component/upstream/, fallback component root for package manifests)
    upstream_root = component_dir / "upstream"
    if upstream_root.is_symlink() and not is_within_repo(upstream_root, repo_root):
        upstream_search_dir: Optional[Path] = None
    elif upstream_root.is_dir():
        upstream_search_dir = upstream_root
    else:
        upstream_search_dir = component_dir

    if upstream_search_dir is not None:
        def safe_upstream_file(filename: str) -> Optional[Path]:
            candidate = upstream_search_dir / filename
            if candidate.is_symlink() and not is_within_repo(candidate, repo_root):
                return None
            return candidate if candidate.is_file() else None

        pkg_json = safe_upstream_file("package.json")
        if pkg_json is not None:
            rel = to_repo_rel_posix(pkg_json, repo_root)
            pj_data, pj_errs = parse_package_json(pkg_json, rel)
            upstream_metadata["package_json"] = pj_data
            metadata_errors.extend(pj_errs)

        cargo_toml = safe_upstream_file("Cargo.toml")
        if cargo_toml is not None:
            rel = to_repo_rel_posix(cargo_toml, repo_root)
            ct_data, ct_errs = parse_toml_package(cargo_toml, rel, kind="cargo")
            upstream_metadata["cargo_toml"] = ct_data
            metadata_errors.extend(ct_errs)

        pyproject_toml = safe_upstream_file("pyproject.toml")
        if pyproject_toml is not None:
            rel = to_repo_rel_posix(pyproject_toml, repo_root)
            pp_data, pp_errs = parse_toml_package(pyproject_toml, rel, kind="pyproject")
            upstream_metadata["pyproject_toml"] = pp_data
            metadata_errors.extend(pp_errs)

        cmake_lists = safe_upstream_file("CMakeLists.txt")
        if cmake_lists is not None:
            rel = to_repo_rel_posix(cmake_lists, repo_root)
            try:
                cm_data = parse_cmake_metadata(cmake_lists, rel)
                if len(cm_data) > 1:
                    upstream_metadata["cmake_lists"] = cm_data
            except OSError as exc:
                msg = f"{rel}: unable to read CMakeLists.txt ({type(exc).__name__})"
                scan_errors.append(msg)
                statuses.add(STATUS_SCAN_ERROR)
                findings.append({"code": STATUS_SCAN_ERROR, "message": msg, "source": rel})

        if upstream_search_dir == upstream_root:
            up_readme = safe_upstream_file("README.md")
            if up_readme is not None:
                rel = to_repo_rel_posix(up_readme, repo_root)
                try:
                    ur_data = parse_readme_metadata(up_readme, rel)
                    if len(ur_data) > 1:
                        upstream_metadata["readme"] = ur_data
                except OSError:
                    pass

    if metadata_errors:
        statuses.add(STATUS_METADATA_INVALID)
        for err in sorted(set(metadata_errors)):
            findings.append(
                {
                    "code": STATUS_METADATA_INVALID,
                    "message": err,
                    "source": comp_rel,
                }
            )

    # 4. Resolve provenance fields with explicit source attribution (never invent values)
    def pick_field(
        candidates: Sequence[Tuple[Optional[str], str, str]]
    ) -> Dict[str, str]:
        for val, src, origin in candidates:
            if isinstance(val, str) and val.strip():
                return {"value": val.strip(), "source": src, "origin": origin}
        return {"value": UNKNOWN, "source": UNKNOWN, "origin": UNKNOWN}

    sj = local_metadata.get("source_json", {})
    vf = local_metadata.get("version_file", {})
    rb = local_metadata.get("readme_bharat", {})
    rm = local_metadata.get("readme", {})
    pm = local_metadata.get("patches_md", {})

    up_pj = upstream_metadata.get("package_json", {})
    up_ct = upstream_metadata.get("cargo_toml", {})
    up_pp = upstream_metadata.get("pyproject_toml", {})
    up_cm = upstream_metadata.get("cmake_lists", {})
    up_rm = upstream_metadata.get("readme", {})

    resolved_name = pick_field(
        [
            (sj.get("name"), sj.get("source", UNKNOWN), "local"),
            (up_pj.get("name"), up_pj.get("source", UNKNOWN), "upstream"),
            (up_ct.get("name"), up_ct.get("source", UNKNOWN), "upstream"),
            (up_pp.get("name"), up_pp.get("source", UNKNOWN), "upstream"),
            (up_cm.get("name"), up_cm.get("source", UNKNOWN), "upstream"),
            (comp_name, comp_rel, "directory"),
        ]
    )

    resolved_version = pick_field(
        [
            (sj.get("version"), sj.get("source", UNKNOWN), "local"),
            (vf.get("version"), vf.get("source", UNKNOWN), "local"),
            (rb.get("version"), rb.get("source", UNKNOWN), "local"),
            (rm.get("version"), rm.get("source", UNKNOWN), "local"),
            (up_pj.get("version"), up_pj.get("source", UNKNOWN), "upstream"),
            (up_ct.get("version"), up_ct.get("source", UNKNOWN), "upstream"),
            (up_pp.get("version"), up_pp.get("source", UNKNOWN), "upstream"),
            (up_cm.get("version"), up_cm.get("source", UNKNOWN), "upstream"),
            (up_rm.get("version"), up_rm.get("source", UNKNOWN), "upstream"),
        ]
    )

    resolved_source = pick_field(
        [
            (sj.get("repository_url"), sj.get("source", UNKNOWN), "local"),
            (rb.get("repository_url"), rb.get("source", UNKNOWN), "local"),
            (rm.get("repository_url"), rm.get("source", UNKNOWN), "local"),
            (up_pj.get("repository_url"), up_pj.get("source", UNKNOWN), "upstream"),
            (up_ct.get("repository_url"), up_ct.get("source", UNKNOWN), "upstream"),
            (up_pp.get("repository_url"), up_pp.get("source", UNKNOWN), "upstream"),
            (up_rm.get("repository_url"), up_rm.get("source", UNKNOWN), "upstream"),
        ]
    )

    resolved_revision = pick_field(
        [
            (sj.get("revision"), sj.get("source", UNKNOWN), "local"),
            (sj.get("tag"), sj.get("source", UNKNOWN), "local"),
            (rb.get("revision"), rb.get("source", UNKNOWN), "local"),
            (rm.get("revision"), rm.get("source", UNKNOWN), "local"),
            (up_rm.get("revision"), up_rm.get("source", UNKNOWN), "upstream"),
        ]
    )

    # Collect all explicit declared license expressions
    declared_licenses: List[Dict[str, Any]] = []
    declared_seen: Set[Tuple[str, str]] = set()

    def add_declared(expr: Optional[str], src: str, origin: str) -> None:
        if not isinstance(expr, str) or not expr.strip():
            return
        parsed_expr = parse_spdx_expression(expr)
        key = (parsed_expr["expression"], src)
        if key in declared_seen:
            return
        declared_seen.add(key)
        declared_licenses.append(
            {
                **parsed_expr,
                "source": src,
                "origin": origin,
                "confidence": "declared",
            }
        )

    add_declared(sj.get("license"), sj.get("source", UNKNOWN), "local")
    add_declared(rb.get("license"), rb.get("source", UNKNOWN), "local")
    add_declared(rm.get("license"), rm.get("source", UNKNOWN), "local")
    add_declared(up_pj.get("license"), up_pj.get("source", UNKNOWN), "upstream")
    add_declared(up_ct.get("license"), up_ct.get("source", UNKNOWN), "upstream")
    add_declared(up_pp.get("license"), up_pp.get("source", UNKNOWN), "upstream")
    add_declared(up_rm.get("license"), up_rm.get("source", UNKNOWN), "upstream")
    for lf in license_files:
        for spdx_item in lf["spdx_identifiers"]:
            add_declared(spdx_item["expression"], lf["path"], lf["scope"])

    if declared_licenses:
        primary_lic = declared_licenses[0]
        resolved_license: Dict[str, Any] = {
            "value": primary_lic["expression"],
            "operators": primary_lic["operators"],
            "identifiers": primary_lic["identifiers"],
            "source": primary_lic["source"],
            "origin": primary_lic["origin"],
            "confidence": "declared",
        }
    else:
        resolved_license = {
            "value": UNKNOWN,
            "operators": [],
            "identifiers": [],
            "source": UNKNOWN,
            "origin": UNKNOWN,
            "confidence": UNKNOWN,
        }

    # Local patches provenance
    local_patches_info: Dict[str, Any]
    if "local_patches" in sj:
        local_patches_info = {
            "value": sj["local_patches"],
            "source": sj.get("source", UNKNOWN),
            "origin": "local",
        }
    elif pm:
        local_patches_info = {
            "value": pm.get("summary", UNKNOWN),
            "has_local_patches": pm.get("has_local_patches"),
            "source": pm.get("source", UNKNOWN),
            "origin": "local",
        }
    else:
        local_patches_info = {
            "value": UNKNOWN,
            "source": UNKNOWN,
            "origin": UNKNOWN,
        }

    # 5. Compute independent component-level statuses
    if license_files:
        statuses.add(STATUS_LICENSE_EVIDENCE_FOUND)
    else:
        statuses.add(STATUS_LICENSE_EVIDENCE_MISSING)
        findings.append(
            {
                "code": STATUS_LICENSE_EVIDENCE_MISSING,
                "message": f"{comp_rel}: no license or copyright files discovered",
                "source": comp_rel,
            }
        )

    if resolved_version["value"] == UNKNOWN:
        statuses.add(STATUS_VERSION_UNKNOWN)
        findings.append(
            {
                "code": STATUS_VERSION_UNKNOWN,
                "message": f"{comp_rel}: explicit component version not found",
                "source": comp_rel,
            }
        )

    if resolved_source["value"] == UNKNOWN:
        statuses.add(STATUS_SOURCE_UNKNOWN)
        findings.append(
            {
                "code": STATUS_SOURCE_UNKNOWN,
                "message": f"{comp_rel}: upstream repository URL not found",
                "source": comp_rel,
            }
        )

    if resolved_revision["value"] == UNKNOWN:
        statuses.add(STATUS_REVISION_UNKNOWN)
        findings.append(
            {
                "code": STATUS_REVISION_UNKNOWN,
                "message": f"{comp_rel}: upstream commit or revision not found",
                "source": comp_rel,
            }
        )

    if resolved_license["value"] == UNKNOWN:
        statuses.add(STATUS_LICENSE_ID_UNKNOWN)
        findings.append(
            {
                "code": STATUS_LICENSE_ID_UNKNOWN,
                "message": f"{comp_rel}: explicit SPDX license identifier or declared license expression not found",
                "source": comp_rel,
            }
        )

    # Human-review findings for multi-license / compound expressions / duplicate files
    if len(license_files) > 1:
        findings.append(
            {
                "code": "MULTIPLE_LICENSE_FILES",
                "message": f"{comp_rel}: {len(license_files)} license/copyright files discovered; human review required",
                "source": comp_rel,
            }
        )

    if resolved_license["operators"]:
        ops_str = ", ".join(resolved_license["operators"])
        findings.append(
            {
                "code": "COMPOUND_LICENSE_EXPRESSION",
                "message": f"{comp_rel}: declared license expression uses {ops_str} ({resolved_license['value']}); human review required",
                "source": resolved_license["source"],
            }
        )

    # Track duplicate filenames and duplicate SHA-256 digests within the component
    by_filename: Dict[str, List[str]] = {}
    by_sha256: Dict[str, List[str]] = {}
    for lf in license_files:
        by_filename.setdefault(lf["filename"], []).append(lf["path"])
        by_sha256.setdefault(lf["sha256"], []).append(lf["path"])

    duplicate_license_filenames = {
        fname: sorted(paths)
        for fname, paths in sorted(by_filename.items())
        if len(paths) > 1
    }
    duplicate_license_hashes = {
        digest: sorted(paths)
        for digest, paths in sorted(by_sha256.items())
        if len(paths) > 1
    }

    # Check for distinct declared license expressions across metadata files
    distinct_declared = sorted({item["expression"] for item in declared_licenses})
    if len(distinct_declared) > 1:
        findings.append(
            {
                "code": "MULTIPLE_DECLARED_LICENSES",
                "message": f"{comp_rel}: multiple declared license expressions found ({'; '.join(distinct_declared)}); human review required",
                "source": comp_rel,
            }
        )

    # Deterministic sorting of findings and statuses
    findings.sort(key=lambda item: (item["code"], item["source"], item["message"]))
    sorted_statuses = sorted(statuses)

    return {
        "component": comp_name,
        "scan_root": scan_root_rel,
        "path": comp_rel,
        "statuses": sorted_statuses,
        "resolved": {
            "name": resolved_name,
            "version": resolved_version,
            "repository_url": resolved_source,
            "revision": resolved_revision,
            "license_expression": resolved_license,
            "local_patches": local_patches_info,
        },
        "declared_licenses": declared_licenses,
        "local_metadata": local_metadata,
        "upstream_metadata": upstream_metadata,
        "license_files": license_files,
        "duplicate_license_filenames": duplicate_license_filenames,
        "duplicate_license_hashes": duplicate_license_hashes,
        "findings": findings,
    }


def run_inventory(
    repo_root: Path,
    directories: Sequence[str],
) -> Tuple[Dict[str, Any], bool]:
    """Run the third-party inventory across the requested directories.

    Returns (report_dict, had_scanner_error).
    """
    if not repo_root.exists() or not repo_root.is_dir():
        raise ScannerError(f"Repository root does not exist or is not a directory: {repo_root}")

    repo_root_resolved = repo_root.resolve()
    components: List[Dict[str, Any]] = []
    scanned_roots: List[str] = []
    top_level_errors: List[Dict[str, str]] = []
    had_scanner_error = False

    seen_root_paths: Set[Path] = set()

    for raw_dir in directories:
        candidate = Path(raw_dir)
        if not candidate.is_absolute():
            target_dir = repo_root_resolved / candidate
        else:
            target_dir = candidate

        if not is_within_repo(target_dir, repo_root_resolved):
            had_scanner_error = True
            top_level_errors.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"Target directory resolves outside repository root: {Path(raw_dir).as_posix()}",
                    "source": Path(raw_dir).as_posix(),
                }
            )
            continue

        target_resolved = target_dir.resolve()
        rel_root = to_repo_rel_posix(target_resolved, repo_root_resolved)

        if target_resolved in seen_root_paths:
            continue
        seen_root_paths.add(target_resolved)

        if not target_resolved.exists():
            had_scanner_error = True
            top_level_errors.append(
                {
                    "code": STATUS_SCAN_ERROR,
                    "message": f"{rel_root}: directory does not exist",
                    "source": rel_root,
                }
            )
            continue

        if not target_resolved.is_dir():
            had_scanner_error = True
            top_level_errors.append(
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
            had_scanner_error = True
            top_level_errors.append(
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
            if entry.is_symlink() and not is_within_repo(entry_path, repo_root_resolved):
                entry_rel = to_repo_rel_posix(entry_path, repo_root_resolved)
                top_level_errors.append(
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
                had_scanner_error = True
                entry_rel = to_repo_rel_posix(entry_path, repo_root_resolved)
                top_level_errors.append(
                    {
                        "code": STATUS_SCAN_ERROR,
                        "message": f"{entry_rel}: unable to inspect entry ({type(exc).__name__})",
                        "source": entry_rel,
                    }
                )
                continue

            if not is_dir or is_excluded_dir(entry.name) or entry.name.startswith("."):
                continue

            comp_report = scan_component(entry_path, rel_root, repo_root_resolved)
            if STATUS_SCAN_ERROR in comp_report["statuses"]:
                had_scanner_error = True
            components.append(comp_report)

    components.sort(key=lambda item: (item["scan_root"], item["component"], item["path"]))
    scanned_roots.sort()
    top_level_errors.sort(key=lambda item: (item["code"], item["source"], item["message"]))

    # Aggregate summary counts
    with_license = sum(
        1 for c in components if STATUS_LICENSE_EVIDENCE_FOUND in c["statuses"]
    )
    missing_license = sum(
        1 for c in components if STATUS_LICENSE_EVIDENCE_MISSING in c["statuses"]
    )
    unknown_counts = {
        "version_unknown": sum(
            1 for c in components if STATUS_VERSION_UNKNOWN in c["statuses"]
        ),
        "source_unknown": sum(
            1 for c in components if STATUS_SOURCE_UNKNOWN in c["statuses"]
        ),
        "revision_unknown": sum(
            1 for c in components if STATUS_REVISION_UNKNOWN in c["statuses"]
        ),
        "license_id_unknown": sum(
            1 for c in components if STATUS_LICENSE_ID_UNKNOWN in c["statuses"]
        ),
    }
    metadata_invalid_count = sum(
        1 for c in components if STATUS_METADATA_INVALID in c["statuses"]
    )
    scan_error_count = sum(
        1 for c in components if STATUS_SCAN_ERROR in c["statuses"]
    ) + sum(1 for e in top_level_errors if e["code"] == STATUS_SCAN_ERROR)
    total_license_files = sum(len(c["license_files"]) for c in components)
    total_findings = sum(len(c["findings"]) for c in components) + len(top_level_errors)

    strict_violations: List[Dict[str, Any]] = []
    for comp in components:
        failed = sorted(set(comp["statuses"]) & STRICT_FAILURE_STATUSES)
        if failed:
            strict_violations.append(
                {
                    "component": comp["component"],
                    "path": comp["path"],
                    "failed_statuses": failed,
                }
            )

    report: Dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "disclaimer": DISCLAIMER,
        "scanned_directories": scanned_roots,
        "strict_mode_policy": {
            "failing_statuses": sorted(STRICT_FAILURE_STATUSES),
            "violations": strict_violations,
        },
        "summary": {
            "component_count": len(components),
            "components_with_license_evidence": with_license,
            "components_missing_license_evidence": missing_license,
            "unknown_metadata_counts": unknown_counts,
            "metadata_invalid_count": metadata_invalid_count,
            "scan_error_count": scan_error_count,
            "total_license_files": total_license_files,
            "findings_requiring_review_count": total_findings,
        },
        "top_level_findings": top_level_errors,
        "components": components,
    }
    return report, had_scanner_error


def format_json(report: Dict[str, Any]) -> str:
    """Serialize report to deterministic JSON."""
    return json.dumps(report, indent=2, sort_keys=True) + "\n"


def format_text(report: Dict[str, Any]) -> str:
    """Format report as deterministic human-readable plain text."""
    s = report["summary"]
    u = s["unknown_metadata_counts"]
    lines: List[str] = [
        "Bharat-OS Third-Party License and Dependency Inventory",
        "======================================================",
        f"Disclaimer: {report['disclaimer']}",
        f"Scanned directories: {', '.join(report['scanned_directories']) or '(none)'}",
        "",
        "Summary:",
        f"  Components discovered:            {s['component_count']}",
        f"  Components with license evidence: {s['components_with_license_evidence']}",
        f"  Components missing license:       {s['components_missing_license_evidence']}",
        f"  Total license files discovered:   {s['total_license_files']}",
        f"  VERSION_UNKNOWN:                  {u['version_unknown']}",
        f"  SOURCE_UNKNOWN:                   {u['source_unknown']}",
        f"  REVISION_UNKNOWN:                 {u['revision_unknown']}",
        f"  LICENSE_ID_UNKNOWN:               {u['license_id_unknown']}",
        f"  METADATA_INVALID:                 {s['metadata_invalid_count']}",
        f"  SCAN_ERROR:                       {s['scan_error_count']}",
        f"  Findings requiring review:        {s['findings_requiring_review_count']}",
    ]

    if report["top_level_findings"]:
        lines.append("")
        lines.append("Top-Level Findings:")
        for finding in report["top_level_findings"]:
            lines.append(f"  - [{finding['code']}] {finding['message']}")

    for comp in report["components"]:
        r = comp["resolved"]
        lines.extend(
            [
                "",
                f"Component: {comp['component']} ({comp['path']})",
                f"  Statuses:       {', '.join(comp['statuses'])}",
                f"  Name:           {r['name']['value']} (origin={r['name']['origin']}, source={r['name']['source']})",
                f"  Version:        {r['version']['value']} (origin={r['version']['origin']}, source={r['version']['source']})",
                f"  Repository:     {r['repository_url']['value']} (origin={r['repository_url']['origin']}, source={r['repository_url']['source']})",
                f"  Revision:       {r['revision']['value']} (origin={r['revision']['origin']}, source={r['revision']['source']})",
                f"  License (decl): {r['license_expression']['value']} (origin={r['license_expression']['origin']}, source={r['license_expression']['source']})",
                f"  Local patches:  {r['local_patches']['value']} (source={r['local_patches']['source']})",
                f"  License files ({len(comp['license_files'])}):",
            ]
        )
        if not comp["license_files"]:
            lines.append("    (none)")
        else:
            for lf in comp["license_files"]:
                heur = ", ".join(
                    f"{h['candidate_id']} [heuristic]" for h in lf["heuristic_matches"]
                )
                spdx = ", ".join(x["expression"] for x in lf["spdx_identifiers"])
                extra_parts = []
                if spdx:
                    extra_parts.append(f"spdx={spdx}")
                if heur:
                    extra_parts.append(f"heuristic={heur}")
                extra = f" | {'; '.join(extra_parts)}" if extra_parts else ""
                lines.append(
                    f"    - {lf['path']} [{lf['scope']}] sha256={lf['sha256']}{extra}"
                )

        if comp["findings"]:
            lines.append("  Findings requiring human review:")
            for finding in comp["findings"]:
                lines.append(f"    - [{finding['code']}] {finding['message']}")

    return "\n".join(lines) + "\n"


def format_markdown(report: Dict[str, Any]) -> str:
    """Format report as deterministic Markdown."""
    s = report["summary"]
    u = s["unknown_metadata_counts"]
    lines: List[str] = [
        "# Bharat-OS Third-Party License and Dependency Inventory",
        "",
        f"> **Disclaimer:** {report['disclaimer']}",
        "",
        "## Summary",
        "",
        "| Metric | Count |",
        "|---|---:|",
        f"| Components discovered | {s['component_count']} |",
        f"| Components with license evidence | {s['components_with_license_evidence']} |",
        f"| Components missing license evidence | {s['components_missing_license_evidence']} |",
        f"| Total license files discovered | {s['total_license_files']} |",
        f"| `VERSION_UNKNOWN` | {u['version_unknown']} |",
        f"| `SOURCE_UNKNOWN` | {u['source_unknown']} |",
        f"| `REVISION_UNKNOWN` | {u['revision_unknown']} |",
        f"| `LICENSE_ID_UNKNOWN` | {u['license_id_unknown']} |",
        f"| `METADATA_INVALID` | {s['metadata_invalid_count']} |",
        f"| `SCAN_ERROR` | {s['scan_error_count']} |",
        f"| Findings requiring review | {s['findings_requiring_review_count']} |",
    ]

    if report["top_level_findings"]:
        lines.extend(["", "## Top-Level Findings", ""])
        for finding in report["top_level_findings"]:
            lines.append(f"- **`{finding['code']}`**: {finding['message']}")

    lines.extend(["", "## Components", ""])
    if not report["components"]:
        lines.append("_No third-party components discovered._")
    else:
        for comp in report["components"]:
            r = comp["resolved"]
            lines.extend(
                [
                    f"### `{comp['component']}` (`{comp['path']}`)",
                    "",
                    f"- **Statuses:** {', '.join(f'`{st}`' for st in comp['statuses'])}",
                    f"- **Version:** `{r['version']['value']}` (`{r['version']['origin']}`, `{r['version']['source']}`)",
                    f"- **Repository:** `{r['repository_url']['value']}` (`{r['repository_url']['origin']}`, `{r['repository_url']['source']}`)",
                    f"- **Revision:** `{r['revision']['value']}` (`{r['revision']['origin']}`, `{r['revision']['source']}`)",
                    f"- **Declared License:** `{r['license_expression']['value']}` (`{r['license_expression']['origin']}`, `{r['license_expression']['source']}`)",
                    f"- **Local Patches:** `{r['local_patches']['value']}` (`{r['local_patches']['source']}`)",
                    "",
                    "#### Discovered License Files",
                    "",
                ]
            )
            if not comp["license_files"]:
                lines.append("_None discovered._")
            else:
                lines.extend(
                    [
                        "| Path | Scope | SHA-256 | Explicit SPDX | Heuristic Matches |",
                        "|---|---|---|---|---|",
                    ]
                )
                for lf in comp["license_files"]:
                    spdx = ", ".join(x["expression"] for x in lf["spdx_identifiers"]) or "-"
                    heur = (
                        ", ".join(
                            f"{h['candidate_id']} (heuristic)"
                            for h in lf["heuristic_matches"]
                        )
                        or "-"
                    )
                    lines.append(
                        f"| `{lf['path']}` | `{lf['scope']}` | `{lf['sha256']}` | `{spdx}` | {heur} |"
                    )

            if comp["findings"]:
                lines.extend(["", "#### Findings Requiring Human Review", ""])
                for finding in comp["findings"]:
                    lines.append(f"- **`{finding['code']}`**: {finding['message']}")
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def default_repo_root() -> Path:
    """Infer repository root relative to tools/verify/license_inventory.py."""
    return Path(__file__).resolve().parent.parent.parent


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="license_inventory.py",
        description=(
            "Read-only third-party license and dependency inventory scanner. "
            "Discovers components dynamically and emits deterministic evidence "
            "without making legal compliance claims."
        ),
        epilog=(
            "Exit codes: 0 = scan completed; "
            "1 = --strict failed (any component has LICENSE_EVIDENCE_MISSING, "
            "VERSION_UNKNOWN, SOURCE_UNKNOWN, REVISION_UNKNOWN, "
            "LICENSE_ID_UNKNOWN, or METADATA_INVALID); "
            "2 = scanner execution, parsing, or filesystem error."
        ),
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=default_repo_root(),
        help="Path to the repository root (default: inferred Bharat-OS root).",
    )
    parser.add_argument(
        "--directory",
        action="append",
        dest="directories",
        default=None,
        help=(
            "Third-party directory to scan (relative to --repo-root or path "
            "inside --repo-root). May be repeated. Defaults to 'third_party'."
        ),
    )
    parser.add_argument(
        "--format",
        choices=("text", "json", "markdown"),
        default="text",
        help="Deterministic output format (default: text).",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help=(
            "Exit with code 1 if any component has missing license evidence, "
            "unknown version/source/revision/license ID, or invalid metadata."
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

    try:
        report, had_scanner_error = run_inventory(args.repo_root, directories)
    except ScannerError as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 2
    except Exception as exc:  # pragma: no cover - defensive top-level guard
        print(f"Scanner execution error: {type(exc).__name__}: {exc}", file=sys.stderr)
        return 2

    if args.format == "json":
        output = format_json(report)
    elif args.format == "markdown":
        output = format_markdown(report)
    else:
        output = format_text(report)

    sys.stdout.write(output)

    if had_scanner_error:
        return 2
    if args.strict and report["strict_mode_policy"]["violations"]:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
