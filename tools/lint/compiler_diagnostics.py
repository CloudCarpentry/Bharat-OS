#!/usr/bin/env python3
"""Analyze compiler and linker diagnostic logs and compare two builds.

The analyzer is read-only. It reads existing textual build logs produced by
GCC, Clang, GNU ld or LLVM lld and reports warnings, errors, fatal errors and
notes. Nothing is compiled, no compiler flag is changed and no warning is
fixed automatically.

An empty or missing input log is treated as missing evidence (exit code 2).
The absence of diagnostics in a log is never reported as proof that a build
succeeded. See ``LIMITATIONS`` for the full list of measurement limits.
"""

from __future__ import annotations

import argparse
import json
import posixpath
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

TOOL_NAME = "compiler_diagnostics"
SCHEMA_VERSION = 1

EXIT_OK = 0
EXIT_THRESHOLD = 1
EXIT_INPUT = 2

SEVERITY_FATAL = "fatal error"
SEVERITY_ERROR = "error"
SEVERITY_WARNING = "warning"
SEVERITY_NOTE = "note"

SEVERITY_TOKEN_RE = r"(?:fatal error|error|warning|note)"
SEVERITY_RANK = {
    SEVERITY_NOTE: 0,
    SEVERITY_WARNING: 1,
    SEVERITY_ERROR: 2,
    SEVERITY_FATAL: 3,
}
WARNING_SEVERITIES = (SEVERITY_WARNING,)
ERROR_SEVERITIES = (SEVERITY_ERROR, SEVERITY_FATAL)

ORIGIN_GCC = "gcc"
ORIGIN_CLANG = "clang"
ORIGIN_LD = "ld"
ORIGIN_LLD = "lld"
ORIGIN_UNKNOWN = "unknown"

NO_CATEGORY = "(none)"

LIMITATIONS = (
    "Only textual, line-oriented diagnostics from GCC, Clang, GNU ld and "
    "LLVM lld are recognized.",
    "Messages are matched after whitespace normalization; semantically equal "
    "messages with different wording are not merged.",
    "Source line and column numbers are evidence only and are never used to "
    "match diagnostics, because source edits move them.",
    "Comparison matches on normalized source path, warning category and "
    "normalized message; diagnostics without a category may group together.",
    "A summarized or truncated build log can hide diagnostics; absence of "
    "diagnostics never proves that a build succeeded.",
    "Warnings that appear only in unparsed records are preserved as "
    "unsupported evidence and are not counted as warnings.",
    "Machine-specific source prefixes are only removed when --source-root is "
    "given explicitly.",
)

_COMPILER_HINT_PATTERNS = (
    (
        re.compile(
            r"clang version|Apple clang|clang\+\+|LLVM version|"
            r"compiler identification is Clang",
            re.IGNORECASE,
        ),
        ORIGIN_CLANG,
    ),
    (
        re.compile(
            r"gcc version|GNU C Compiler|GNU C\+\+|gcc -|g\+\+ -|"
            r"compiler identification is GNU",
            re.IGNORECASE,
        ),
        ORIGIN_GCC,
    ),
)

_TOOL_BASENAMES_ORIGIN = {
    "cc1": ORIGIN_GCC,
    "cc1plus": ORIGIN_GCC,
    "gcc": ORIGIN_GCC,
    "g++": ORIGIN_GCC,
    "clang": ORIGIN_CLANG,
    "clang++": ORIGIN_CLANG,
    "clang-cc1": ORIGIN_CLANG,
    "ld": ORIGIN_LD,
    "ld.bfd": ORIGIN_LD,
    "ld.gold": ORIGIN_LD,
    "ld.lld": ORIGIN_LLD,
    "ld64.lld": ORIGIN_LLD,
    "wasm-ld": ORIGIN_LLD,
    "lld": ORIGIN_LLD,
    "collect2": ORIGIN_UNKNOWN,
    "as": ORIGIN_UNKNOWN,
    "ar": ORIGIN_UNKNOWN,
}

_LINKER_TOOL_BASENAMES = frozenset(
    {
        "ld",
        "ld.exe",
        "ld.bfd",
        "ld.gold",
        "ld.lld",
        "ld64.lld",
        "wasm-ld",
        "lld",
    }
)

# Linker failure messages that carry no severity keyword but are always errors.
_LINK_FAILURE_PATTERNS = (
    ("undefined reference", re.compile(r"undefined reference to\b")),
    ("multiple definition", re.compile(r"multiple definition of\b")),
    ("missing library", re.compile(r"cannot find -l\S")),
)

_ANSI_ESCAPE_RE = re.compile(
    r"\x1b\[[0-9;?]*[ -/]*[@-~]"  # CSI sequences
    r"|\x1b\][^\x07]*(?:\x07|\x1b\\)"  # OSC sequences
    r"|\x1b[@-Z\\-_]"  # other two-character escapes
)

_LOCATION_RE = re.compile(
    r"^(?P<file>[A-Za-z]:[\\/][^:]*|[^:\s][^:]*?):"
    r"(?P<line>[0-9]+)"
    r"(?::(?P<column>[0-9]+))?"
    r":\s+(?P<severity>" + SEVERITY_TOKEN_RE + r"):\s*(?P<message>.*)$"
)

_TOOL_RE = re.compile(
    r"^(?P<tool>(?:[A-Za-z]:[\\/])?(?:[^\s:]+[\\/])*[A-Za-z0-9_+.-]+):\s+"
    r"(?P<severity>" + SEVERITY_TOKEN_RE + r"):\s*(?P<message>.*)$"
)

_TOOL_MESSAGE_RE = re.compile(
    r"^(?P<tool>(?:[A-Za-z]:[\\/])?(?:[^\s:]+[\\/])*[A-Za-z0-9_+.-]+):\s*(?P<message>.+)$"
)

_INCLUDE_STACK_RE = re.compile(
    r"^(?:In file included from|required from|from)\b|^\s+(?:In file included from|required from)\b"
)
_CONTEXT_ECHO_RE = re.compile(r"^\s*[0-9]*\s*\|")
_CONTEXT_INDENTED_RE = re.compile(r"^\s+\S")
_CONTEXT_CARET_RE = re.compile(r"^\s*[\^~]+\s*$")

_LOCATION_SHAPED_RE = re.compile(
    r"^(?:[A-Za-z]:[\\/][^:]*|[^:\s][^:]*?):[0-9]+(?::[0-9]+)?:\s+[A-Za-z][A-Za-z ]*:"
)

_CATEGORY_SUFFIX_RE = re.compile(r"\s*\[(?P<content>[^\[\]]*)\]\s*$")


class DiagnosticsError(Exception):
    """Controlled error for missing, unreadable or insufficient input."""


class InsufficientEvidenceError(DiagnosticsError):
    """Raised when a log has no usable diagnostic evidence."""


def strip_ansi(text: str) -> str:
    """Remove terminal control sequences from one line of text."""
    return _ANSI_ESCAPE_RE.sub("", text)


def normalize_source_path(path, source_root=None):
    """Normalize a source path for stable identity and optional root removal.

    Handles POSIX paths, Windows drive-letter paths with either separator and
    WSL ``/mnt/<letter>/`` paths. WSL drive paths are rewritten to the
    equivalent drive-letter form so that a Windows and a WSL build of the same
    tree produce the same identity. The path is never lowercased.
    """
    if path is None:
        return None

    raw = str(path).strip()
    if not raw:
        return raw

    text = raw.replace("\\", "/")
    drive = ""
    rest = text

    if len(text) >= 2 and text[1] == ":" and text[0].isalpha():
        drive = text[0].lower() + ":"
        rest = text[2:]
    else:
        wsl = re.match(r"^/mnt/([A-Za-z])(?:/(.*))?$", text)
        if wsl:
            drive = wsl.group(1).lower() + ":"
            rest = "/" + (wsl.group(2) or "")

    prefix = ""
    if not drive and rest.startswith("//"):
        prefix = "//"
        rest = rest.lstrip("/")
    elif rest.startswith("/"):
        prefix = "/"
        rest = rest.lstrip("/")

    while "//" in rest:
        rest = rest.replace("//", "/")

    if rest:
        rest = posixpath.normpath(rest)
        if rest == ".":
            rest = ""
        rest = prefix + rest
    else:
        rest = prefix

    normalized = drive + rest if drive else rest
    if not normalized:
        normalized = "." if raw in (".", "./") else text
    if normalized.startswith("./"):
        normalized = normalized[2:]

    if source_root:
        root = normalize_source_path(source_root).rstrip("/")
        if root and normalized.startswith(root + "/"):
            normalized = normalized[len(root) + 1:]
        elif normalized == root:
            normalized = "."

    return normalized


def split_warning_category(message):
    """Split a trailing GCC/Clang ``[-Wname]`` marker from a message."""
    match = _CATEGORY_SUFFIX_RE.search(message)
    if not match:
        return None, message

    content = match.group("content").strip()
    category = None
    for token in (part.strip() for part in content.split(",")):
        if not token:
            continue
        if token.startswith("-Werror="):
            category = "-W" + token[len("-Werror="):]
        elif token.startswith("-W") and token != "-Werror":
            category = token

    if category is None:
        return None, message
    return category, message[: match.start()].rstrip()


def normalize_message(message: str) -> str:
    """Collapse whitespace so byte-identical wording compares equal."""
    return " ".join(message.split())


def _tool_basename(tool: str) -> str:
    name = tool.replace("\\", "/").rsplit("/", 1)[-1]
    return name.lower()


def detect_compiler_hint(text: str):
    """Return the compiler observed in the log text, or ``unknown``."""
    for pattern, origin in _COMPILER_HINT_PATTERNS:
        if pattern.search(text):
            return origin
    return ORIGIN_UNKNOWN


def _identity(diagnostic):
    return (
        diagnostic["source_file_normalized"] or "",
        diagnostic["category"] or "",
        diagnostic["message"],
    )


def _identity_dict(identity):
    return {
        "source_file": identity[0] or None,
        "category": identity[1] or None,
        "message": identity[2],
    }


def _identity_sort_key(identity):
    return (identity[0], identity[1], identity[2])


def _make_diagnostic(
    *,
    source_file,
    source_line,
    source_column,
    severity,
    category,
    message,
    origin,
    tool,
    log_file,
    log_line,
    raw,
    context,
    source_root,
):
    normalized_message = normalize_message(message)
    return {
        "source_file": source_file,
        "source_file_normalized": normalize_source_path(source_file, source_root),
        "source_line": source_line,
        "source_column": source_column,
        "severity": severity,
        "category": category,
        "message": normalized_message,
        "raw_message": message,
        "origin": origin,
        "tool": tool,
        "log_file": log_file,
        "log_line": log_line,
        "raw": raw,
        "context": list(context),
        "record_kind": "diagnostic",
    }


def _parse_location(
    match, *, origin, log_file, log_line, raw, context, source_root
):
    source_file = match.group("file").strip()
    line_text = match.group("line")
    column_text = match.group("column")
    severity = match.group("severity")
    category, message = split_warning_category(match.group("message"))
    return _make_diagnostic(
        source_file=source_file,
        source_line=int(line_text) if line_text else None,
        source_column=int(column_text) if column_text else None,
        severity=severity,
        category=category,
        message=message,
        origin=origin,
        tool=None,
        log_file=log_file,
        log_line=log_line,
        raw=raw,
        context=context,
        source_root=source_root,
    )


def _parse_tool(
    match, *, compiler_hint, log_file, log_line, raw, context, source_root
):
    tool = match.group("tool")
    basename = _tool_basename(tool)
    origin = _TOOL_BASENAMES_ORIGIN.get(basename)
    if origin is None:
        origin = compiler_hint
    elif origin == ORIGIN_UNKNOWN and basename in _TOOL_BASENAMES_ORIGIN:
        origin = compiler_hint
    severity = match.group("severity")
    category, message = split_warning_category(match.group("message"))
    return _make_diagnostic(
        source_file=None,
        source_line=None,
        source_column=None,
        severity=severity,
        category=category,
        message=message,
        origin=origin,
        tool=basename,
        log_file=log_file,
        log_line=log_line,
        raw=raw,
        context=context,
        source_root=source_root,
    )


def _unsupported_reason(line: str):
    """Return a reason when a line looks like a diagnostic but is unsupported."""
    if re.search(r"\b" + SEVERITY_TOKEN_RE + r"\s*:", line):
        return "recognized severity keyword in an unsupported diagnostic shape"
    if _LOCATION_SHAPED_RE.match(line):
        return "source location followed by an unrecognized severity keyword"
    tool_match = _TOOL_MESSAGE_RE.match(line)
    if tool_match:
        basename = _tool_basename(tool_match.group("tool"))
        if basename in _LINKER_TOOL_BASENAMES:
            return "linker message without a severity keyword"
    return None


def _make_unsupported(log_file, log_line, text, reason):
    return {
        "log_file": log_file,
        "log_line": log_line,
        "text": text.strip(),
        "reason": reason,
        "record_kind": "unsupported",
    }


def parse_log_text(text, log_file, source_root=None, compiler_hint=None):
    """Parse one log text and return (diagnostics, unsupported records)."""
    if compiler_hint is None:
        compiler_hint = detect_compiler_hint(text)

    diagnostics = []
    unsupported = []
    pending_context = []
    current = None

    for log_line, raw_line in enumerate(text.splitlines(), start=1):
        line = strip_ansi(raw_line).replace("\r", "")
        if not line.strip():
            continue

        location = _LOCATION_RE.match(line)
        if location:
            diagnostic = _parse_location(
                location,
                origin=compiler_hint,
                log_file=log_file,
                log_line=log_line,
                raw=line.strip(),
                context=pending_context,
                source_root=source_root,
            )
            pending_context = []
            diagnostics.append(diagnostic)
            current = diagnostic
            continue

        tool = _TOOL_RE.match(line)
        if tool:
            diagnostic = _parse_tool(
                tool,
                compiler_hint=compiler_hint,
                log_file=log_file,
                log_line=log_line,
                raw=line.strip(),
                context=pending_context,
                source_root=source_root,
            )
            pending_context = []
            diagnostics.append(diagnostic)
            current = diagnostic
            continue

        if _INCLUDE_STACK_RE.match(line):
            pending_context.append(line.strip())
            continue

        if current is not None and (
            _CONTEXT_ECHO_RE.match(line)
            or _CONTEXT_CARET_RE.match(line)
            or _CONTEXT_INDENTED_RE.match(line)
        ):
            current["context"].append(line.rstrip())
            continue

        link_failure = next(
            (
                label
                for label, pattern in _LINK_FAILURE_PATTERNS
                if pattern.search(line)
            ),
            None,
        )
        if link_failure is not None:
            tool_match = _TOOL_MESSAGE_RE.match(line)
            tool = (
                _tool_basename(tool_match.group("tool")) if tool_match else None
            )
            diagnostics.append(
                _make_diagnostic(
                    source_file=None,
                    source_line=None,
                    source_column=None,
                    severity=SEVERITY_ERROR,
                    category=None,
                    message=line.strip(),
                    origin=ORIGIN_LD,
                    tool=tool,
                    log_file=log_file,
                    log_line=log_line,
                    raw=line.strip(),
                    context=pending_context,
                    source_root=source_root,
                )
            )
            pending_context = []
            current = diagnostics[-1]
            continue

        reason = _unsupported_reason(line)
        if reason is not None:
            unsupported.append(_make_unsupported(log_file, log_line, line, reason))
            current = None
            continue

        # Ordinary build output: kept out of the diagnostic evidence.
        current = None

    return diagnostics, unsupported


def load_log(path, source_root=None):
    """Read one log file and return its metadata plus parsed records."""
    log_path = Path(path)
    if not log_path.exists():
        raise DiagnosticsError(f"Input log does not exist: {path}")
    if log_path.is_dir():
        raise DiagnosticsError(f"Input log is a directory, not a file: {path}")

    try:
        raw = log_path.read_bytes()
    except OSError as exc:
        raise DiagnosticsError(f"Cannot read input log {path}: {exc}") from exc

    if not raw.strip():
        raise InsufficientEvidenceError(
            f"Input log is empty: {path}; an empty log is missing evidence and "
            "cannot be treated as a clean build"
        )

    decode_note = None
    try:
        text = raw.decode("utf-8-sig")
    except UnicodeDecodeError:
        text = raw.decode("utf-8", errors="replace")
        decode_note = "Log decoded with replacement characters (not valid UTF-8)."

    log_label = log_path.name
    compiler_hint = detect_compiler_hint(text)
    diagnostics, unsupported = parse_log_text(
        text, log_label, source_root=source_root, compiler_hint=compiler_hint
    )

    return {
        "path": str(path),
        "log_file": log_label,
        "byte_count": len(raw),
        "line_count": len(text.splitlines()),
        "compiler_hint": compiler_hint,
        "decode_note": decode_note,
        "diagnostics": diagnostics,
        "unsupported": unsupported,
    }


def _counts(diagnostics):
    severity_counts = Counter(diagnostic["severity"] for diagnostic in diagnostics)
    unique = defaultdict(set)
    for diagnostic in diagnostics:
        unique[diagnostic["severity"]].add(_identity(diagnostic))
    return {
        "raw_warnings": severity_counts[SEVERITY_WARNING],
        "unique_warnings": len(unique[SEVERITY_WARNING]),
        "raw_errors": severity_counts[SEVERITY_ERROR],
        "unique_errors": len(unique[SEVERITY_ERROR]),
        "raw_fatal_errors": severity_counts[SEVERITY_FATAL],
        "unique_fatal_errors": len(unique[SEVERITY_FATAL]),
        "raw_notes": severity_counts[SEVERITY_NOTE],
        "unique_notes": len(unique[SEVERITY_NOTE]),
        "diagnostic_count": len(diagnostics),
        "unique_diagnostic_count": len(
            {_identity(diagnostic) for diagnostic in diagnostics}
        ),
    }


def _distribution(diagnostics, key_name):
    occurrences = Counter()
    unique = defaultdict(set)
    for diagnostic in diagnostics:
        key = diagnostic[key_name] or NO_CATEGORY
        occurrences[key] += 1
        unique[key].add(_identity(diagnostic))
    return [
        {
            "key": key,
            "occurrences": occurrences[key],
            "unique": len(unique[key]),
        }
        for key in sorted(occurrences)
    ]


def _file_distribution(diagnostics):
    occurrences = Counter()
    unique = defaultdict(set)
    for diagnostic in diagnostics:
        key = diagnostic["source_file_normalized"] or NO_CATEGORY
        occurrences[key] += 1
        unique[key].add(_identity(diagnostic))
    return [
        {
            "source_file": key,
            "occurrences": occurrences[key],
            "unique": len(unique[key]),
        }
        for key in sorted(occurrences)
    ]


def _top_diagnostics(diagnostics, top):
    groups = defaultdict(list)
    for diagnostic in diagnostics:
        groups[_identity(diagnostic)].append(diagnostic)

    entries = []
    for identity, members in groups.items():
        members = sorted(
            members, key=lambda item: (item["log_file"], item["log_line"])
        )
        entries.append(
            {
                "identity": _identity_dict(identity),
                "occurrences": len(members),
                "severities": sorted({member["severity"] for member in members}),
                "locations": [
                    {
                        "log_file": member["log_file"],
                        "log_line": member["log_line"],
                        "source_file": member["source_file_normalized"],
                        "source_line": member["source_line"],
                        "source_column": member["source_column"],
                    }
                    for member in members
                ],
                "sample": members[0]["raw"],
            }
        )

    entries.sort(key=lambda entry: (-entry["occurrences"], _entry_identity_key(entry)))
    return entries[:top]


def _entry_identity_key(entry):
    identity = entry["identity"]
    return (
        identity["source_file"] or "",
        identity["category"] or "",
        identity["message"],
    )


def _evidence_summary(log_infos):
    diagnostic_count = sum(len(info["diagnostics"]) for info in log_infos)
    unsupported_count = sum(len(info["unsupported"]) for info in log_infos)
    return {
        "log_count": len(log_infos),
        "total_byte_count": sum(info["byte_count"] for info in log_infos),
        "total_line_count": sum(info["line_count"] for info in log_infos),
        "recognized_diagnostic_count": diagnostic_count,
        "unsupported_record_count": unsupported_count,
        "diagnostics_present": diagnostic_count > 0,
        "build_success_inferred": False,
        "note": (
            "Absence of compiler or linker diagnostics does not prove that a "
            "build succeeded; build status must be established separately."
        ),
    }


def analyze_logs(log_paths, source_root=None, top=10, fail_on_errors=False):
    """Analyze one or more diagnostic logs and return a report dictionary."""
    log_infos = [load_log(path, source_root=source_root) for path in log_paths]
    diagnostics = sorted(
        (diagnostic for info in log_infos for diagnostic in info["diagnostics"]),
        key=lambda item: (item["log_file"], item["log_line"]),
    )
    unsupported = sorted(
        (record for info in log_infos for record in info["unsupported"]),
        key=lambda item: (item["log_file"], item["log_line"]),
    )

    counts = _counts(diagnostics)
    warnings = [d for d in diagnostics if d["severity"] == SEVERITY_WARNING]
    error_count = counts["raw_errors"] + counts["raw_fatal_errors"]

    thresholds = {
        "fail_on_errors": bool(fail_on_errors),
        "error_count": error_count,
        "exceeded": bool(fail_on_errors) and error_count > 0,
        "reasons": (
            [f"{error_count} error or fatal-error diagnostic(s) present"]
            if fail_on_errors and error_count > 0
            else []
        ),
    }

    advisories = []
    if counts["diagnostic_count"] == 0:
        advisories.append(
            "No recognized diagnostics found in the input log(s); this is not "
            "evidence that the build succeeded."
        )
    if unsupported:
        advisories.append(
            f"{len(unsupported)} diagnostic-like record(s) could not be parsed "
            "and are preserved as unsupported evidence; they are not counted "
            "as warnings or errors."
        )
    for info in log_infos:
        if info["decode_note"]:
            advisories.append(f"{info['log_file']}: {info['decode_note']}")

    return {
        "tool": TOOL_NAME,
        "schema_version": SCHEMA_VERSION,
        "mode": "analyze",
        "input_logs": [info["path"] for info in log_infos],
        "source_root_normalization": source_root,
        "logs": [
            {
                "path": info["path"],
                "log_file": info["log_file"],
                "byte_count": info["byte_count"],
                "line_count": info["line_count"],
                "compiler_hint": info["compiler_hint"],
                "counts": _counts(info["diagnostics"]),
                "unsupported_record_count": len(info["unsupported"]),
            }
            for info in log_infos
        ],
        "evidence": _evidence_summary(log_infos),
        "counts": counts,
        "warning_categories": _distribution(warnings, "category"),
        "warning_files": _file_distribution(warnings),
        "top_diagnostics": _top_diagnostics(diagnostics, top),
        "diagnostics": diagnostics,
        "unsupported": unsupported,
        "thresholds": thresholds,
        "advisories": advisories,
        "limitations": list(LIMITATIONS),
    }


def _group_diagnostics(diagnostics):
    groups = defaultdict(list)
    for diagnostic in diagnostics:
        groups[_identity(diagnostic)].append(diagnostic)
    return groups


def _severity_counts(diagnostics):
    return Counter(diagnostic["severity"] for diagnostic in diagnostics)


def _severity_flags(diagnostics):
    severities = {diagnostic["severity"] for diagnostic in diagnostics}
    return {
        "warning": SEVERITY_WARNING in severities,
        "error": bool(severities & set(ERROR_SEVERITIES)),
        "note": SEVERITY_NOTE in severities,
        "severities": sorted(severities, key=lambda name: SEVERITY_RANK[name]),
    }


def _max_severity_rank(diagnostics):
    if not diagnostics:
        return -1
    return max(SEVERITY_RANK[diagnostic["severity"]] for diagnostic in diagnostics)


def _positions(diagnostics):
    return sorted(
        {
            (
                diagnostic["source_line"] if diagnostic["source_line"] is not None else -1,
                diagnostic["source_column"] if diagnostic["source_column"] is not None else -1,
            )
            for diagnostic in diagnostics
        }
    )


def _entry(identity, baseline_members, candidate_members):
    baseline_severities = _severity_counts(baseline_members)
    candidate_severities = _severity_counts(candidate_members)
    baseline_positions = _positions(baseline_members)
    candidate_positions = _positions(candidate_members)
    baseline_lines = sorted(
        {
            diagnostic["source_line"]
            for diagnostic in baseline_members
            if diagnostic["source_line"] is not None
        }
    )
    candidate_lines = sorted(
        {
            diagnostic["source_line"]
            for diagnostic in candidate_members
            if diagnostic["source_line"] is not None
        }
    )
    sample = (candidate_members or baseline_members)[0]
    return {
        "identity": _identity_dict(identity),
        "severity": (
            max(
                candidate_severities or baseline_severities,
                key=lambda name: SEVERITY_RANK[name],
            )
            if (candidate_severities or baseline_severities)
            else None
        ),
        "baseline_occurrences": len(baseline_members),
        "candidate_occurrences": len(candidate_members),
        "occurrence_delta": len(candidate_members) - len(baseline_members),
        "baseline_severity_counts": {
            name: baseline_severities[name] for name in sorted(baseline_severities)
        },
        "candidate_severity_counts": {
            name: candidate_severities[name] for name in sorted(candidate_severities)
        },
        "baseline_lines": baseline_lines,
        "candidate_lines": candidate_lines,
        "line_moved": bool(
            baseline_lines
            and candidate_lines
            and baseline_lines != candidate_lines
            and baseline_positions != candidate_positions
        ),
        "sample": sample["raw"],
    }


def compare_logs(
    baseline_path,
    candidate_path,
    source_root=None,
    top=10,
    fail_on_new_warnings=False,
    fail_on_errors=False,
):
    """Compare a baseline log against a candidate log."""
    baseline_info = load_log(baseline_path, source_root=source_root)
    candidate_info = load_log(candidate_path, source_root=source_root)

    baseline_diagnostics = sorted(
        baseline_info["diagnostics"],
        key=lambda item: (item["log_file"], item["log_line"]),
    )
    candidate_diagnostics = sorted(
        candidate_info["diagnostics"],
        key=lambda item: (item["log_file"], item["log_line"]),
    )

    baseline_groups = _group_diagnostics(baseline_diagnostics)
    candidate_groups = _group_diagnostics(candidate_diagnostics)

    all_identities = sorted(
        set(baseline_groups) | set(candidate_groups), key=_identity_sort_key
    )

    new_warnings = []
    resolved_warnings = []
    persistent_warnings = []
    new_errors = []
    resolved_errors = []
    persistent_errors = []
    occurrence_changes = []
    severity_changes = []
    ambiguous = []

    warning_categories_baseline = Counter()
    warning_categories_candidate = Counter()

    for diagnostic in baseline_diagnostics:
        if diagnostic["severity"] == SEVERITY_WARNING:
            warning_categories_baseline[diagnostic["category"] or NO_CATEGORY] += 1
    for diagnostic in candidate_diagnostics:
        if diagnostic["severity"] == SEVERITY_WARNING:
            warning_categories_candidate[diagnostic["category"] or NO_CATEGORY] += 1

    for identity in all_identities:
        baseline_members = baseline_groups.get(identity, [])
        candidate_members = candidate_groups.get(identity, [])
        entry = _entry(identity, baseline_members, candidate_members)

        baseline_flags = _severity_flags(baseline_members)
        candidate_flags = _severity_flags(candidate_members)

        if candidate_flags["warning"] and not baseline_flags["warning"]:
            new_warnings.append(entry)
        if baseline_flags["warning"] and not candidate_flags["warning"]:
            resolved_warnings.append(entry)
        if baseline_flags["warning"] and candidate_flags["warning"]:
            persistent_warnings.append(entry)

        if candidate_flags["error"] and not baseline_flags["error"]:
            new_errors.append(entry)
        if baseline_flags["error"] and not candidate_flags["error"]:
            resolved_errors.append(entry)
        if baseline_flags["error"] and candidate_flags["error"]:
            persistent_errors.append(entry)

        if baseline_members and candidate_members:
            if len(baseline_members) != len(candidate_members):
                occurrence_changes.append(entry)

            if (
                baseline_flags["severities"] != candidate_flags["severities"]
                and set(baseline_flags["severities"])
                != set(candidate_flags["severities"])
            ):
                baseline_rank = _max_severity_rank(baseline_members)
                candidate_rank = _max_severity_rank(candidate_members)
                severity_changes.append(
                    {
                        "identity": _identity_dict(identity),
                        "baseline_severities": baseline_flags["severities"],
                        "candidate_severities": candidate_flags["severities"],
                        "escalated": candidate_rank > baseline_rank,
                        "de_escalated": candidate_rank < baseline_rank,
                        "baseline_occurrences": len(baseline_members),
                        "candidate_occurrences": len(candidate_members),
                        "sample": entry["sample"],
                    }
                )

            if len(baseline_members) != len(candidate_members):
                baseline_position_count = len(_positions(baseline_members))
                candidate_position_count = len(_positions(candidate_members))
                if baseline_position_count > 1 or candidate_position_count > 1:
                    ambiguous.append(
                        {
                            "identity": _identity_dict(identity),
                            "reason": (
                                "occurrence counts differ and multiple source "
                                "positions share this identity; occurrences are "
                                "compared by count only, not paired by line"
                            ),
                            "baseline_lines": entry["baseline_lines"],
                            "candidate_lines": entry["candidate_lines"],
                            "baseline_occurrences": len(baseline_members),
                            "candidate_occurrences": len(candidate_members),
                        }
                    )

    def _sort_entries(entries):
        return sorted(
            entries,
            key=lambda item: (
                -abs(item["occurrence_delta"]),
                _entry_identity_key(item),
            ),
        )

    new_warnings = _sort_entries(new_warnings)
    resolved_warnings = _sort_entries(resolved_warnings)
    persistent_warnings = sorted(
        persistent_warnings, key=_entry_identity_key
    )
    new_errors = _sort_entries(new_errors)
    resolved_errors = _sort_entries(resolved_errors)
    persistent_errors = sorted(persistent_errors, key=_entry_identity_key)
    occurrence_changes = _sort_entries(occurrence_changes)
    severity_changes = sorted(
        severity_changes, key=lambda item: _entry_identity_key({"identity": item["identity"]})
    )
    ambiguous = sorted(
        ambiguous, key=lambda item: _entry_identity_key({"identity": item["identity"]})
    )

    category_keys = sorted(
        set(warning_categories_baseline) | set(warning_categories_candidate)
    )
    category_added = [
        key for key in category_keys if key not in warning_categories_baseline
    ]
    category_removed = [
        key for key in category_keys if key not in warning_categories_candidate
    ]
    category_changed = [
        {
            "category": key,
            "baseline_occurrences": warning_categories_baseline[key],
            "candidate_occurrences": warning_categories_candidate[key],
            "occurrence_delta": (
                warning_categories_candidate[key] - warning_categories_baseline[key]
            ),
        }
        for key in category_keys
        if key in warning_categories_baseline
        and key in warning_categories_candidate
        and warning_categories_baseline[key] != warning_categories_candidate[key]
    ]

    baseline_counts = _counts(baseline_diagnostics)
    candidate_counts = _counts(candidate_diagnostics)
    candidate_error_count = (
        candidate_counts["raw_errors"] + candidate_counts["raw_fatal_errors"]
    )

    reasons = []
    if fail_on_new_warnings and new_warnings:
        reasons.append(f"{len(new_warnings)} new warning diagnostic(s) present")
    if fail_on_errors and candidate_error_count > 0:
        reasons.append(
            f"{candidate_error_count} error or fatal-error diagnostic(s) in the "
            "candidate log"
        )

    thresholds = {
        "fail_on_new_warnings": bool(fail_on_new_warnings),
        "fail_on_errors": bool(fail_on_errors),
        "new_warning_count": len(new_warnings),
        "new_error_count": len(new_errors),
        "candidate_error_count": candidate_error_count,
        "exceeded": bool(reasons),
        "reasons": reasons,
    }

    advisories = []
    if not baseline_diagnostics:
        advisories.append(
            "Baseline log has no recognized diagnostics; every candidate "
            "diagnostic is reported as new."
        )
    if not candidate_diagnostics:
        advisories.append(
            "Candidate log has no recognized diagnostics; this is not evidence "
            "that the build succeeded."
        )
    if ambiguous:
        advisories.append(
            f"{len(ambiguous)} ambiguous occurrence match(es); they are compared "
            "by count only and not paired by source line."
        )
    unsupported_count = len(baseline_info["unsupported"]) + len(
        candidate_info["unsupported"]
    )
    if unsupported_count:
        advisories.append(
            f"{unsupported_count} diagnostic-like record(s) could not be parsed "
            "and are preserved as unsupported evidence."
        )

    return {
        "tool": TOOL_NAME,
        "schema_version": SCHEMA_VERSION,
        "mode": "compare",
        "source_root_normalization": source_root,
        "baseline": {
            "path": baseline_info["path"],
            "log_file": baseline_info["log_file"],
            "compiler_hint": baseline_info["compiler_hint"],
            "byte_count": baseline_info["byte_count"],
            "line_count": baseline_info["line_count"],
            "counts": baseline_counts,
            "unsupported_record_count": len(baseline_info["unsupported"]),
            "unsupported": baseline_info["unsupported"],
        },
        "candidate": {
            "path": candidate_info["path"],
            "log_file": candidate_info["log_file"],
            "compiler_hint": candidate_info["compiler_hint"],
            "byte_count": candidate_info["byte_count"],
            "line_count": candidate_info["line_count"],
            "counts": candidate_counts,
            "unsupported_record_count": len(candidate_info["unsupported"]),
            "unsupported": candidate_info["unsupported"],
        },
        "evidence": {
            "baseline_diagnostics_present": bool(baseline_diagnostics),
            "candidate_diagnostics_present": bool(candidate_diagnostics),
            "build_success_inferred": False,
            "note": (
                "Absence of compiler or linker diagnostics does not prove that "
                "a build succeeded; build status must be established separately."
            ),
        },
        "new_warnings": new_warnings[:top] if top else [],
        "resolved_warnings": resolved_warnings[:top] if top else [],
        "persistent_warnings": persistent_warnings[:top] if top else [],
        "new_errors": new_errors[:top] if top else [],
        "resolved_errors": resolved_errors[:top] if top else [],
        "persistent_errors": persistent_errors[:top] if top else [],
        "occurrence_changes": occurrence_changes[:top] if top else [],
        "category_changes": {
            "added": category_added,
            "removed": category_removed,
            "changed": category_changed,
        },
        "severity_changes": severity_changes[:top] if top else [],
        "ambiguous_matches": ambiguous[:top] if top else [],
        "counts": {
            "new_warnings": len(new_warnings),
            "resolved_warnings": len(resolved_warnings),
            "persistent_warnings": len(persistent_warnings),
            "new_errors": len(new_errors),
            "resolved_errors": len(resolved_errors),
            "persistent_errors": len(persistent_errors),
            "occurrence_changes": len(occurrence_changes),
            "severity_changes": len(severity_changes),
            "ambiguous_matches": len(ambiguous),
            "category_added": len(category_added),
            "category_removed": len(category_removed),
            "category_changed": len(category_changed),
        },
        "thresholds": thresholds,
        "advisories": advisories,
        "limitations": list(LIMITATIONS),
    }


def _format_identity_line(identity):
    location = identity["source_file"] or "<no source location>"
    category = identity["category"] or NO_CATEGORY
    return f"{location}  {category}  {identity['message']}"


def _append_limitations(lines):
    lines.append("")
    lines.append("Limitations:")
    for limitation in LIMITATIONS:
        lines.append(f"  - {limitation}")


def _append_advisories(lines, advisories):
    if advisories:
        lines.append("")
        lines.append("Advisories:")
        for advisory in advisories:
            lines.append(f"  - {advisory}")


def format_analysis_text(result):
    counts = result["counts"]
    lines = [
        "Compiler Diagnostics Analysis",
        *[f"Input log: {path}" for path in result["input_logs"]],
    ]
    if result["source_root_normalization"]:
        lines.append(
            f"Source root normalization: {result['source_root_normalization']}"
        )

    lines += [
        "",
        f"Raw warnings: {counts['raw_warnings']}",
        f"Unique warnings: {counts['unique_warnings']}",
        f"Errors: {counts['raw_errors']}",
        f"Fatal errors: {counts['raw_fatal_errors']}",
        f"Notes (not warnings): {counts['raw_notes']}",
        f"Diagnostic records: {counts['diagnostic_count']}",
        f"Unsupported records: {result['evidence']['unsupported_record_count']}",
        "",
        "Warnings by category:",
    ]
    if result["warning_categories"]:
        for entry in result["warning_categories"]:
            lines.append(
                f"  {entry['key']}: occurrences={entry['occurrences']} "
                f"unique={entry['unique']}"
            )
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Warnings by source file:")
    if result["warning_files"]:
        for entry in result["warning_files"]:
            lines.append(
                f"  {entry['source_file']}: occurrences={entry['occurrences']} "
                f"unique={entry['unique']}"
            )
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(
        f"Highest-frequency diagnostics (top {len(result['top_diagnostics'])}):"
    )
    if result["top_diagnostics"]:
        for entry in result["top_diagnostics"]:
            lines.append(
                f"  {entry['occurrences']}x [{', '.join(entry['severities'])}] "
                f"{_format_identity_line(entry['identity'])}"
            )
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(f"Unsupported diagnostic-like records ({len(result['unsupported'])}):")
    if result["unsupported"]:
        for record in result["unsupported"]:
            lines.append(
                f"  {record['log_file']}:{record['log_line']}: "
                f"{record['text']} ({record['reason']})"
            )
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(
        "Evidence: "
        + (
            "diagnostics found"
            if result["evidence"]["diagnostics_present"]
            else "no recognized diagnostics found; this is not proof of a clean build"
        )
    )

    thresholds = result["thresholds"]
    lines.append(
        "Error threshold: "
        + (
            "enabled"
            if thresholds["fail_on_errors"]
            else "not configured"
        )
    )
    lines.append("Result: " + ("THRESHOLD EXCEEDED" if thresholds["exceeded"] else "OK"))

    _append_advisories(lines, result["advisories"])
    _append_limitations(lines)
    return "\n".join(lines)


def _format_entry(entry, sign=""):
    delta = entry["occurrence_delta"]
    moved = " (source line moved)" if entry["line_moved"] else ""
    return (
        f"  {sign} {_format_identity_line(entry['identity'])}  "
        f"baseline={entry['baseline_occurrences']} "
        f"candidate={entry['candidate_occurrences']} delta={delta}{moved}"
    )


def format_comparison_text(result):
    lines = [
        "Compiler Diagnostics Comparison",
        f"Baseline: {result['baseline']['path']} "
        f"({result['baseline']['counts']['diagnostic_count']} diagnostics, "
        f"{result['baseline']['byte_count']} bytes)",
        f"Candidate: {result['candidate']['path']} "
        f"({result['candidate']['counts']['diagnostic_count']} diagnostics, "
        f"{result['candidate']['byte_count']} bytes)",
    ]

    counts = result["counts"]
    lines += [
        "",
        f"New warnings: {counts['new_warnings']}",
        f"Resolved warnings: {counts['resolved_warnings']}",
        f"Persistent warnings: {counts['persistent_warnings']}",
        f"New errors: {counts['new_errors']}",
        f"Resolved errors: {counts['resolved_errors']}",
        f"Severity changes: {counts['severity_changes']}",
        f"Ambiguous matches: {counts['ambiguous_matches']}",
    ]

    sections = (
        ("New warnings", result["new_warnings"], "+"),
        ("Resolved warnings", result["resolved_warnings"], "-"),
        ("Persistent warnings", result["persistent_warnings"], ""),
        ("New errors", result["new_errors"], "+"),
        ("Resolved errors", result["resolved_errors"], "-"),
        ("Warning occurrence changes", result["occurrence_changes"], ""),
    )
    for title, entries, sign in sections:
        lines.append("")
        lines.append(f"{title} ({len(entries)}):")
        if entries:
            for entry in entries:
                lines.append(_format_entry(entry, sign))
        else:
            lines.append("  (none)")

    lines.append("")
    lines.append(f"Severity changes ({len(result['severity_changes'])}):")
    if result["severity_changes"]:
        for change in result["severity_changes"]:
            direction = (
                "ESCALATED"
                if change["escalated"]
                else ("DE-ESCALATED" if change["de_escalated"] else "CHANGED")
            )
            lines.append(
                f"  {direction} {_format_identity_line(change['identity'])}  "
                f"{'->'.join(change['baseline_severities'])} -> "
                f"{'->'.join(change['candidate_severities'])}"
            )
    else:
        lines.append("  (none)")

    categories = result["category_changes"]
    lines.append("")
    lines.append("Warning category changes:")
    lines.append(
        "  added: " + (", ".join(categories["added"]) if categories["added"] else "(none)")
    )
    lines.append(
        "  removed: "
        + (", ".join(categories["removed"]) if categories["removed"] else "(none)")
    )
    if categories["changed"]:
        for change in categories["changed"]:
            lines.append(
                f"  changed {change['category']}: "
                f"baseline={change['baseline_occurrences']} "
                f"candidate={change['candidate_occurrences']}"
            )
    else:
        lines.append("  changed: (none)")

    lines.append("")
    lines.append(f"Ambiguous matches ({len(result['ambiguous_matches'])}):")
    if result["ambiguous_matches"]:
        for entry in result["ambiguous_matches"]:
            lines.append(f"  {_format_identity_line(entry['identity'])}: {entry['reason']}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append("Evidence:")
    lines.append(
        "  baseline diagnostics: "
        + ("present" if result["evidence"]["baseline_diagnostics_present"] else "none")
    )
    lines.append(
        "  candidate diagnostics: "
        + ("present" if result["evidence"]["candidate_diagnostics_present"] else "none")
    )
    lines.append("  " + result["evidence"]["note"])

    thresholds = result["thresholds"]
    lines.append("")
    lines.append("Thresholds:")
    lines.append(
        "  fail on new warnings: "
        + ("enabled" if thresholds["fail_on_new_warnings"] else "not configured")
    )
    lines.append(
        "  fail on errors: "
        + ("enabled" if thresholds["fail_on_errors"] else "not configured")
    )
    lines.append("Result: " + ("THRESHOLD EXCEEDED" if thresholds["exceeded"] else "OK"))

    _append_advisories(lines, result["advisories"])
    _append_limitations(lines)
    return "\n".join(lines)


def _non_negative_int(value):
    try:
        number = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"not an integer: {value}") from exc
    if number < 0:
        raise argparse.ArgumentTypeError("must be zero or greater")
    return number


def _add_common_options(parser):
    parser.add_argument(
        "--format",
        dest="output_format",
        choices=("text", "json"),
        default="text",
        help="output format (default: text)",
    )
    parser.add_argument(
        "--source-root",
        default=None,
        metavar="PATH",
        help=(
            "strip this source-root prefix from diagnostics in every input log "
            "before matching (default: no prefix removal)"
        ),
    )
    parser.add_argument(
        "--top",
        type=_non_negative_int,
        default=10,
        metavar="N",
        help="number of entries in ranked lists (default: 10)",
    )
    parser.add_argument(
        "--fail-on-errors",
        action="store_true",
        help=(
            "exit with code 1 when error or fatal-error diagnostics are present "
            "(candidate log for compare)"
        ),
    )


def build_parser():
    parser = argparse.ArgumentParser(
        prog="compiler_diagnostics.py",
        description=(
            "Analyze existing compiler and linker build logs and compare two "
            "builds. Read-only: nothing is compiled, no compiler flag is "
            "changed and no warning is fixed."
        ),
        epilog=(
            "Exit codes: 0 = analysis completed and configured thresholds "
            "satisfied; 1 = configured warning or error threshold exceeded; "
            "2 = missing, unreadable, malformed or insufficient input evidence. "
            "An empty log is insufficient evidence, not a clean build."
        ),
    )
    subparsers = parser.add_subparsers(dest="command", required=True)

    analyze = subparsers.add_parser(
        "analyze",
        help="analyze one or more diagnostic logs",
        description=(
            "Report raw and unique warning counts, errors, categories, source "
            "files, top diagnostics and unsupported records."
        ),
    )
    analyze.add_argument(
        "logs",
        nargs="+",
        type=Path,
        help="one or more existing build log files",
    )
    _add_common_options(analyze)

    compare = subparsers.add_parser(
        "compare",
        help="compare a baseline log against a candidate log",
        description=(
            "Match diagnostics by normalized source path, warning category and "
            "normalized message; source line numbers are evidence only."
        ),
    )
    compare.add_argument("baseline_log", type=Path, help="baseline build log")
    compare.add_argument("candidate_log", type=Path, help="candidate build log")
    _add_common_options(compare)
    compare.add_argument(
        "--fail-on-new-warnings",
        action="store_true",
        help=(
            "exit with code 1 when the candidate log contains a warning that was "
            "not present in the baseline log"
        ),
    )
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "analyze":
            result = analyze_logs(
                args.logs,
                source_root=args.source_root,
                top=args.top,
                fail_on_errors=args.fail_on_errors,
            )
            text = format_analysis_text(result)
        else:
            result = compare_logs(
                args.baseline_log,
                args.candidate_log,
                source_root=args.source_root,
                top=args.top,
                fail_on_new_warnings=args.fail_on_new_warnings,
                fail_on_errors=args.fail_on_errors,
            )
            text = format_comparison_text(result)
    except DiagnosticsError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_INPUT
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_INPUT

    if args.output_format == "json":
        print(json.dumps(result, indent=2, sort_keys=True, ensure_ascii=True))
    else:
        print(text)
    return EXIT_THRESHOLD if result["thresholds"]["exceeded"] else EXIT_OK


if __name__ == "__main__":
    raise SystemExit(main())
