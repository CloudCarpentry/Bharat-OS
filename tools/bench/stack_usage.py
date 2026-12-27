#!/usr/bin/env python3
"""Analyze compiler-generated stack usage (.su) reports and compare builds.

The analyzer is read-only. It reads GCC-compatible ``.su`` files created with
``-fstack-usage`` (including compatible Clang output) and never compiles source
files or changes compiler/build configuration.

A compiler stack-frame estimate is not a complete thread stack requirement.
See ``LIMITATIONS`` for the complete list of measurement limits.
"""

import argparse
import json
import posixpath
import re
import sys
from collections import defaultdict
from pathlib import Path


CLASS_STATIC = "static"
CLASS_DYNAMIC_BOUNDED = "dynamic_bounded"
CLASS_DYNAMIC_UNBOUNDED = "dynamic_unbounded"
CLASS_UNKNOWN = "unknown"

CLASSIFICATION_KEYS = (
    CLASS_STATIC,
    CLASS_DYNAMIC_BOUNDED,
    CLASS_DYNAMIC_UNBOUNDED,
    CLASS_UNKNOWN,
)

RELIABLE_CLASSIFICATIONS = (CLASS_STATIC, CLASS_DYNAMIC_BOUNDED)

LIMITATIONS = (
    "A compiler stack-frame estimate is not a complete thread stack requirement.",
    "Nested function calls are not included as a complete call-chain bound.",
    "Recursion, interrupt nesting, indirect calls and architecture context "
    "frames may require additional stack.",
    "Compiler optimization, architecture, ABI and build flags can change "
    "measurements.",
    "Summing unrelated function stack frames does not establish maximum "
    "runtime stack usage.",
    "No recommended kernel or thread stack allocation is calculated "
    "automatically.",
)

_UINT_RE = re.compile(r"^[0-9]+$")
_WITH_COL_RE = re.compile(r"^(?P<file>.+):(?P<line>[0-9]+):(?P<col>[0-9]+)$")
_LINE_RE = re.compile(r"^(?P<file>.+):(?P<line>[0-9]+)$")
_SPACE_RECORD_RE = re.compile(
    r"^(?P<loc>.+)\s+(?P<size>\S+)\s+(?P<qual>[A-Za-z_][A-Za-z0-9_,]*)$"
)


class StackUsageError(Exception):
    """Controlled error for invalid, missing or incomplete stack report data."""


def _is_uint(value):
    return bool(_UINT_RE.match(value))


def classify_qualifier(raw_qualifier):
    """Map a compiler qualifier to a canonical classification.

    GCC semantics:
      - ``static``: fixed frame.
      - ``dynamic,bounded``: dynamic frame with a compile-time upper bound.
      - ``dynamic`` / ``dynamic,unbounded``: dynamic frame without a known
        upper bound; the reported bytes are not a complete frame bound.

    Any other combination is preserved as ``unknown``; it is never treated as
    zero or as a reliable bound.
    """
    tokens = [
        token for token in re.split(r"[,\s]+", raw_qualifier.strip().lower()) if token
    ]
    if not tokens or len(tokens) != len(set(tokens)):
        return CLASS_UNKNOWN
    token_set = set(tokens)
    if token_set == {"static"}:
        return CLASS_STATIC
    if token_set in ({"dynamic"}, {"dynamic", "unbounded"}):
        return CLASS_DYNAMIC_UNBOUNDED
    if token_set == {"dynamic", "bounded"}:
        return CLASS_DYNAMIC_BOUNDED
    return CLASS_UNKNOWN


def normalize_source_path(path, source_root=None):
    """Normalize a source path for stable identity and root stripping.

    Handles POSIX paths, Windows drive-letter paths with either separator,
    duplicate separators and ``.``/``..`` segments. If ``source_root`` is given
    and the path is inside that root, the root prefix is removed.
    """
    if path is None:
        return None

    raw = str(path).strip()
    if not raw:
        return raw

    text = raw.replace("\\", "/")
    drive = ""
    if len(text) >= 2 and text[1] == ":" and text[0].isalpha():
        drive = text[0].lower() + ":"
        rest = text[2:]
    else:
        rest = text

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


def _parse_source_location(prefix):
    prefix = prefix.strip()
    if not prefix:
        raise StackUsageError("missing source file")
    match = _WITH_COL_RE.match(prefix)
    if match:
        source_file = match.group("file")
        line = int(match.group("line"))
        column = int(match.group("col"))
    else:
        match = _LINE_RE.match(prefix)
        if match:
            source_file = match.group("file")
            line = int(match.group("line"))
            column = None
        else:
            source_file = prefix
            line = None
            column = None

    if not source_file or source_file.endswith(":"):
        raise StackUsageError("missing source file")
    if line is not None and line <= 0:
        raise StackUsageError("source line must be positive")
    if column is not None and column <= 0:
        raise StackUsageError("source column must be positive")
    return source_file, line, column


def _parse_location_and_function(value):
    if ":" not in value:
        raise StackUsageError("missing source location and function name")
    prefix, function_name = value.rsplit(":", 1)
    function_name = function_name.strip()
    if not function_name:
        raise StackUsageError("missing function name")
    source_file, line, column = _parse_source_location(prefix)
    return function_name, source_file, line, column


def _make_record(
    function_name,
    mangled_name,
    source_file,
    source_line,
    source_column,
    stack_bytes,
    raw_qualifier,
    report_file,
    compilation_unit,
):
    classification = classify_qualifier(raw_qualifier)
    return {
        "function_name": function_name,
        "mangled_name": mangled_name,
        "source_file": source_file,
        "source_file_normalized": normalize_source_path(source_file),
        "source_line": source_line,
        "source_column": source_column,
        "stack_bytes": stack_bytes,
        "classification": classification,
        "raw_qualifier": raw_qualifier,
        "report_file": report_file,
        "compilation_unit": compilation_unit,
        "frame_bound_complete": classification in RELIABLE_CLASSIFICATIONS,
    }


def _parse_bytes(text):
    value = text.strip()
    if not _is_uint(value):
        raise StackUsageError(f"malformed frame-size value: {text!r}")
    return int(value)


def _parse_qualifier(text):
    value = text.strip()
    if not value:
        raise StackUsageError("missing stack usage qualifier")
    return value


def _parse_tab_fields(fields):
    if len(fields) == 3:
        first, size_field, qualifier_field = fields
        stack_bytes = _parse_bytes(size_field)
        raw_qualifier = _parse_qualifier(qualifier_field)
        if ":" not in first:
            raise StackUsageError("missing source location in record")
        function_name, source_file, line, column = _parse_location_and_function(first)
        return (
            function_name,
            None,
            source_file,
            line,
            column,
            stack_bytes,
            raw_qualifier,
        )

    if len(fields) == 4:
        first, second, size_field, qualifier_field = fields
        stack_bytes = _parse_bytes(size_field)
        raw_qualifier = _parse_qualifier(qualifier_field)
        if ":" in first:
            # Current GCC layout: location:function \t mangled \t bytes \t quals
            function_name, source_file, line, column = _parse_location_and_function(
                first
            )
            mangled_name = second.strip() or None
        else:
            # Older GCC layout: function \t location \t bytes \t qualifiers
            function_name = first.strip()
            if not function_name:
                raise StackUsageError("missing function name")
            mangled_name = None
            source_file, line, column = _parse_source_location(second)
        return (
            function_name,
            mangled_name,
            source_file,
            line,
            column,
            stack_bytes,
            raw_qualifier,
        )

    raise StackUsageError(
        f"malformed record: expected 3 or 4 tab-separated fields, got {len(fields)}"
    )


def _parse_su_line(line, report_file, compilation_unit, line_number):
    stripped = line.strip()
    if "\t" in line:
        fields = line.split("\t")
        try:
            (
                function_name,
                mangled_name,
                source_file,
                source_line,
                source_column,
                stack_bytes,
                raw_qualifier,
            ) = _parse_tab_fields(fields)
        except StackUsageError as exc:
            raise StackUsageError(f"{report_file}:{line_number}: {exc}") from exc
    else:
        match = _SPACE_RECORD_RE.match(line)
        if not match:
            raise StackUsageError(
                f"{report_file}:{line_number}: malformed record: expected "
                "tab-separated fields"
            )
        try:
            (
                function_name,
                mangled_name,
                source_file,
                source_line,
                source_column,
                stack_bytes,
                raw_qualifier,
            ) = _parse_tab_fields(
                [match.group("loc"), match.group("size"), match.group("qual")]
            )
        except StackUsageError as exc:
            raise StackUsageError(f"{report_file}:{line_number}: {exc}") from exc

    return _make_record(
        function_name,
        mangled_name,
        source_file,
        source_line,
        source_column,
        stack_bytes,
        raw_qualifier,
        report_file,
        compilation_unit,
    )


def _compilation_unit_for(report_file):
    if report_file.lower().endswith(".su"):
        return report_file[:-3]
    return report_file


def parse_su_file(path, report_file=None, compilation_unit=None):
    """Parse one .su report file and return its records in file order."""
    path = Path(path)
    report_file = report_file if report_file is not None else path.name
    if compilation_unit is None:
        compilation_unit = _compilation_unit_for(report_file)
    try:
        text = path.read_text(encoding="utf-8-sig")
    except UnicodeDecodeError as exc:
        raise StackUsageError(f"Cannot decode report file {path}: {exc}") from exc
    except OSError as exc:
        raise StackUsageError(f"Cannot read report file {path}: {exc}") from exc

    records = []
    for index, raw_line in enumerate(text.splitlines(), start=1):
        if not raw_line.strip():
            continue
        records.append(
            _parse_su_line(raw_line, report_file, compilation_unit, index)
        )
    return records


def discover_su_files(directory):
    """Recursively discover .su files inside an explicitly given directory."""
    directory = Path(directory)
    if not directory.exists():
        raise StackUsageError(f"Input path does not exist: {directory}")
    if not directory.is_dir():
        raise StackUsageError(f"Input path is not a directory: {directory}")

    entries = []
    for candidate in directory.rglob("*"):
        if candidate.is_file() and candidate.suffix.lower() == ".su":
            relative = candidate.relative_to(directory).as_posix()
            entries.append((candidate, relative))
    entries.sort(key=lambda item: item[1])
    if not entries:
        raise StackUsageError(f"No .su report files found in directory: {directory}")
    return entries


def _resolve_input(input_path):
    path = Path(input_path)
    if not path.exists():
        raise StackUsageError(f"Input path does not exist: {path}")
    if path.is_file():
        if path.suffix.lower() != ".su":
            raise StackUsageError(f"Input file is not a .su report: {path}")
        return "file", [(path, path.name)]
    if path.is_dir():
        return "directory", discover_su_files(path)
    raise StackUsageError(f"Input path is neither a file nor a directory: {path}")


def _load_reports(input_path):
    input_kind, entries = _resolve_input(input_path)
    report_files = []
    empty_report_files = []
    records = []
    for absolute_path, relative in entries:
        report_files.append(relative)
        file_records = parse_su_file(absolute_path, report_file=relative)
        if not file_records:
            empty_report_files.append(relative)
        records.extend(file_records)

    if not records:
        raise StackUsageError(
            f"No stack usage records found in input {input_path}; "
            "empty report inventory is not a valid measurement"
        )
    return input_kind, report_files, empty_report_files, records


def _identity_key(record):
    return (
        record["function_name"],
        record["source_file_normalized"],
        record["compilation_unit"],
    )


def _identity_dict(record):
    return {
        "function_name": record["function_name"],
        "source_file": record["source_file_normalized"],
        "compilation_unit": record["compilation_unit"],
    }


def _identity_sort_key(key):
    return (key[2], key[1], key[0])


def _record_sort_key(record):
    return (
        record["compilation_unit"],
        record["source_file_normalized"],
        record["function_name"],
        -1 if record["source_line"] is None else record["source_line"],
        -1 if record["source_column"] is None else record["source_column"],
        record["stack_bytes"],
        record["classification"],
        record["raw_qualifier"],
        record["mangled_name"] or "",
        record["report_file"],
    )


def _classification_counts(records):
    counts = {key: 0 for key in CLASSIFICATION_KEYS}
    for record in records:
        counts[record["classification"]] += 1
    return counts


def _duplicate_identities(records):
    grouped = defaultdict(list)
    for record in records:
        grouped[_identity_key(record)].append(record)
    duplicates = []
    for key in sorted(grouped, key=_identity_sort_key):
        members = sorted(grouped[key], key=_record_sort_key)
        if len(members) > 1:
            duplicates.append(
                {
                    "identity": _identity_dict(members[0]),
                    "record_count": len(members),
                    "records": members,
                }
            )
    return duplicates


def _group_records(records, group_by):
    grouped = defaultdict(list)
    for record in records:
        source = record["source_file_normalized"]
        if group_by == "directory":
            key = posixpath.dirname(source) or "."
        else:
            key = source
        grouped[key].append(record)

    groups = []
    for key in sorted(grouped):
        members = grouped[key]
        counts = _classification_counts(members)
        groups.append(
            {
                "key": key,
                "record_count": len(members),
                "classification_counts": counts,
                "max_reported_frame_bytes": max(r["stack_bytes"] for r in members),
            }
        )
    return groups


def _threshold_summary(
    max_frame_bytes,
    fail_on_unbounded,
    exceeding_frame_records,
    unbounded_count,
    max_growth_bytes=None,
    growth_exceeded_records=None,
):
    growth_exceeded_records = growth_exceeded_records or []
    max_frame_exceeded = bool(exceeding_frame_records)
    unbounded_present = unbounded_count > 0
    max_growth_exceeded = bool(growth_exceeded_records)
    configured = (
        max_frame_bytes is not None
        or max_growth_bytes is not None
        or bool(fail_on_unbounded)
    )
    exceeded = (
        max_frame_exceeded
        or max_growth_exceeded
        or (bool(fail_on_unbounded) and unbounded_present)
    )
    summary = {
        "configured": configured,
        "max_frame_bytes": max_frame_bytes,
        "max_growth_bytes": max_growth_bytes,
        "fail_on_unbounded": bool(fail_on_unbounded),
        "exceeding_frame_count": len(exceeding_frame_records),
        "exceeding_growth_count": len(growth_exceeded_records),
        "dynamic_unbounded_count": unbounded_count,
        "max_frame_exceeded": max_frame_exceeded,
        "max_growth_exceeded": max_growth_exceeded,
        "unbounded_present": unbounded_present,
        "exceeded": exceeded,
    }
    return summary


def analyze_reports(
    input_path,
    top=10,
    max_frame_bytes=None,
    fail_on_unbounded=False,
    group_by="none",
):
    """Analyze all .su reports in one explicitly given file or directory."""
    if group_by not in ("none", "file", "directory"):
        raise StackUsageError(f"Unsupported grouping mode: {group_by}")

    input_kind, report_files, empty_report_files, records = _load_reports(input_path)
    records = sorted(records, key=_record_sort_key)
    counts = _classification_counts(records)

    exceeding = []
    if max_frame_bytes is not None:
        exceeding = sorted(
            (record for record in records if record["stack_bytes"] > max_frame_bytes),
            key=lambda record: (
                -record["stack_bytes"],
                _identity_key(record),
                _record_sort_key(record),
            ),
        )

    largest_frames = sorted(
        records,
        key=lambda record: (
            -record["stack_bytes"],
            _identity_key(record),
            _record_sort_key(record),
        ),
    )[:top]

    duplicates = _duplicate_identities(records)
    warnings = []
    if empty_report_files:
        warnings.append(
            "Empty .su report files (no records): " + ", ".join(empty_report_files)
        )
    if duplicates:
        warnings.append(
            f"{len(duplicates)} duplicate function identity group(s) found; "
            "all records are preserved and not overwritten"
        )

    thresholds = _threshold_summary(
        max_frame_bytes=max_frame_bytes,
        fail_on_unbounded=fail_on_unbounded,
        exceeding_frame_records=exceeding,
        unbounded_count=counts[CLASS_DYNAMIC_UNBOUNDED],
    )

    result = {
        "tool": "stack_usage",
        "mode": "analyze",
        "input": str(input_path),
        "input_kind": input_kind,
        "report_file_count": len(report_files),
        "report_files": report_files,
        "empty_report_files": empty_report_files,
        "record_count": len(records),
        "classification_counts": counts,
        "largest_frames": largest_frames,
        "exceeding_max_frame_bytes": exceeding,
        "duplicate_identities": duplicates,
        "group_by": group_by,
        "groups": _group_records(records, group_by) if group_by != "none" else None,
        "thresholds": thresholds,
        "warnings": warnings,
        "limitations": list(LIMITATIONS),
        "records": records,
    }
    return result


def _matched_entry(baseline_record, candidate_record):
    delta = candidate_record["stack_bytes"] - baseline_record["stack_bytes"]
    baseline_bytes = baseline_record["stack_bytes"]
    percent = None
    if baseline_bytes != 0:
        percent = round(delta * 100.0 / baseline_bytes, 4)
    classification_changed = (
        baseline_record["classification"] != candidate_record["classification"]
    )
    return {
        "identity": _identity_dict(candidate_record),
        "baseline": baseline_record,
        "candidate": candidate_record,
        "delta_bytes": delta,
        "delta_percent": percent,
        "baseline_zero": baseline_bytes == 0,
        "classification_changed": classification_changed,
        "baseline_classification": baseline_record["classification"],
        "candidate_classification": candidate_record["classification"],
    }


def _with_source_root(records, source_root):
    adjusted = []
    for record in records:
        copy = dict(record)
        copy["source_file_normalized"] = normalize_source_path(
            record["source_file"], source_root
        )
        adjusted.append(copy)
    return sorted(adjusted, key=_record_sort_key)


def compare_reports(
    baseline_input,
    candidate_input,
    top=10,
    max_growth_bytes=None,
    max_frame_bytes=None,
    fail_on_unbounded=False,
    baseline_source_root=None,
    candidate_source_root=None,
):
    """Compare baseline and candidate .su reports by stable function identity."""
    base_kind, base_files, base_empty, base_records = _load_reports(baseline_input)
    cand_kind, cand_files, cand_empty, cand_records = _load_reports(candidate_input)

    base_records = _with_source_root(base_records, baseline_source_root)
    cand_records = _with_source_root(cand_records, candidate_source_root)

    base_counts = _classification_counts(base_records)
    cand_counts = _classification_counts(cand_records)

    base_map = defaultdict(list)
    for record in base_records:
        base_map[_identity_key(record)].append(record)
    cand_map = defaultdict(list)
    for record in cand_records:
        cand_map[_identity_key(record)].append(record)

    all_keys = sorted(set(base_map) | set(cand_map), key=_identity_sort_key)

    matched = []
    added = []
    removed = []
    ambiguous = []

    for key in all_keys:
        base_group = sorted(base_map.get(key, []), key=_record_sort_key)
        cand_group = sorted(cand_map.get(key, []), key=_record_sort_key)
        if base_group and cand_group:
            if len(base_group) == 1 and len(cand_group) == 1:
                matched.append(_matched_entry(base_group[0], cand_group[0]))
            else:
                ambiguous.append(
                    {
                        "identity": _identity_dict(base_group[0]),
                        "reason": (
                            "multiple records share the same function identity: "
                            f"baseline={len(base_group)}, candidate={len(cand_group)}"
                        ),
                        "baseline_records": base_group,
                        "candidate_records": cand_group,
                    }
                )
        elif base_group:
            removed.extend(base_group)
        else:
            added.extend(cand_group)

    matched.sort(key=lambda entry: _identity_sort_key(_key_from_identity(entry["identity"])))
    added.sort(key=_record_sort_key)
    removed.sort(key=_record_sort_key)
    ambiguous.sort(
        key=lambda entry: _identity_sort_key(_key_from_identity(entry["identity"]))
    )

    regressions = sorted(
        (entry for entry in matched if entry["delta_bytes"] > 0),
        key=lambda entry: (
            -entry["delta_bytes"],
            _identity_sort_key(_key_from_identity(entry["identity"])),
        ),
    )[:top]
    reductions = sorted(
        (entry for entry in matched if entry["delta_bytes"] < 0),
        key=lambda entry: (
            entry["delta_bytes"],
            _identity_sort_key(_key_from_identity(entry["identity"])),
        ),
    )[:top]
    classification_changes = [
        entry for entry in matched if entry["classification_changed"]
    ]

    growth_exceeded = []
    if max_growth_bytes is not None:
        growth_exceeded = sorted(
            (
                entry
                for entry in matched
                if entry["delta_bytes"] > max_growth_bytes
            ),
            key=lambda entry: (
                -entry["delta_bytes"],
                _identity_sort_key(_key_from_identity(entry["identity"])),
            ),
        )

    frame_exceeded = []
    if max_frame_bytes is not None:
        frame_exceeded = sorted(
            (
                record
                for record in cand_records
                if record["stack_bytes"] > max_frame_bytes
            ),
            key=lambda record: (
                -record["stack_bytes"],
                _identity_key(record),
                _record_sort_key(record),
            ),
        )

    thresholds = _threshold_summary(
        max_frame_bytes=max_frame_bytes,
        fail_on_unbounded=fail_on_unbounded,
        exceeding_frame_records=frame_exceeded,
        unbounded_count=cand_counts[CLASS_DYNAMIC_UNBOUNDED],
        max_growth_bytes=max_growth_bytes,
        growth_exceeded_records=growth_exceeded,
    )

    warnings = []
    if base_empty:
        warnings.append("Baseline empty .su report files: " + ", ".join(base_empty))
    if cand_empty:
        warnings.append("Candidate empty .su report files: " + ", ".join(cand_empty))
    if ambiguous:
        warnings.append(
            f"{len(ambiguous)} ambiguous function identity match(es); "
            "records are reported and not matched by guesswork"
        )

    return {
        "tool": "stack_usage",
        "mode": "compare",
        "baseline": {
            "input": str(baseline_input),
            "input_kind": base_kind,
            "report_file_count": len(base_files),
            "report_files": base_files,
            "empty_report_files": base_empty,
            "record_count": len(base_records),
            "classification_counts": base_counts,
            "source_root_normalization": baseline_source_root,
            "records": base_records,
        },
        "candidate": {
            "input": str(candidate_input),
            "input_kind": cand_kind,
            "report_file_count": len(cand_files),
            "report_files": cand_files,
            "empty_report_files": cand_empty,
            "record_count": len(cand_records),
            "classification_counts": cand_counts,
            "source_root_normalization": candidate_source_root,
            "records": cand_records,
        },
        "matched_count": len(matched),
        "added_count": len(added),
        "removed_count": len(removed),
        "ambiguous_count": len(ambiguous),
        "matched": matched,
        "added_functions": added,
        "removed_functions": removed,
        "ambiguous_matches": ambiguous,
        "largest_regressions": regressions,
        "largest_reductions": reductions,
        "classification_changes": classification_changes,
        "exceeding_max_frame_bytes": frame_exceeded,
        "exceeding_max_growth_bytes": growth_exceeded,
        "thresholds": thresholds,
        "warnings": warnings,
        "limitations": list(LIMITATIONS),
    }


def _key_from_identity(identity):
    return (
        identity["function_name"],
        identity["source_file"],
        identity["compilation_unit"],
    )


def _format_identity(identity):
    return (
        f"{identity['function_name']} @ {identity['source_file']} "
        f"[{identity['compilation_unit']}]"
    )


def _format_source_location(record):
    location = record["source_file"]
    if record["source_line"] is not None:
        location += f":{record['source_line']}"
        if record["source_column"] is not None:
            location += f":{record['source_column']}"
    return location


def _format_percent(value):
    if value is None:
        return "n/a (baseline is zero)"
    return f"{value:.2f}%"


def _format_frame_record(record):
    bound_note = (
        "" if record["frame_bound_complete"] else " (not a complete frame bound)"
    )
    return (
        f"{record['stack_bytes']} bytes  {record['classification']}  "
        f"{record['function_name']} @ {_format_source_location(record)} "
        f"[{record['report_file']}]{bound_note}"
    )


def _append_limitations(lines):
    lines.append("")
    lines.append("Measurement limitations:")
    for limitation in LIMITATIONS:
        lines.append(f"  - {limitation}")


def format_analysis_text(result):
    lines = [
        "Stack Usage Analysis",
        f"Input: {result['input']} ({result['input_kind']})",
        f"Report files analyzed: {result['report_file_count']}",
        f"Function records: {result['record_count']}",
        "",
        "Stack usage classifications:",
    ]
    counts = result["classification_counts"]
    for key in CLASSIFICATION_KEYS:
        lines.append(f"  {key}: {counts[key]}")

    lines.append("")
    lines.append(
        f"Largest reported stack frames (top {len(result['largest_frames'])}):"
    )
    if result["largest_frames"]:
        for record in result["largest_frames"]:
            lines.append(f"  {_format_frame_record(record)}")
    else:
        lines.append("  (none)")

    threshold = result["thresholds"]
    lines.append("")
    lines.append("Frame-size threshold:")
    if threshold["max_frame_bytes"] is None:
        lines.append("  Max frame bytes: not configured")
    else:
        status = "EXCEEDED" if threshold["max_frame_exceeded"] else "OK"
        lines.append(
            f"  Max frame bytes: {threshold['max_frame_bytes']} bytes; "
            f"exceeding functions: {threshold['exceeding_frame_count']}; {status}"
        )
        for record in result["exceeding_max_frame_bytes"]:
            lines.append(f"    - {_format_frame_record(record)}")

    if result["duplicate_identities"]:
        lines.append("")
        lines.append(
            "Duplicate function identities "
            f"({len(result['duplicate_identities'])}):"
        )
        for group in result["duplicate_identities"]:
            lines.append(f"  {_format_identity(group['identity'])}:")
            for record in group["records"]:
                lines.append(f"    - {_format_frame_record(record)}")

    if result["groups"] is not None:
        lines.append("")
        lines.append(f"Groups by {result['group_by']}:")
        for group in result["groups"]:
            lines.append(
                f"  {group['key']}: records={group['record_count']} "
                f"static={group['classification_counts'][CLASS_STATIC]} "
                f"dynamic_bounded="
                f"{group['classification_counts'][CLASS_DYNAMIC_BOUNDED]} "
                f"dynamic_unbounded="
                f"{group['classification_counts'][CLASS_DYNAMIC_UNBOUNDED]} "
                f"unknown={group['classification_counts'][CLASS_UNKNOWN]} "
                f"max_reported_frame_bytes="
                f"{group['max_reported_frame_bytes']}"
            )

    lines.append("")
    lines.append("Classification limit:")
    if not threshold["fail_on_unbounded"]:
        lines.append("  Fail on unbounded: not enabled")
    else:
        status = "EXCEEDED" if threshold["unbounded_present"] else "OK"
        lines.append(
            "  Fail on unbounded: enabled; dynamic_unbounded functions: "
            f"{threshold['dynamic_unbounded_count']}; {status}"
        )
    lines.append(
        "  Result: " + ("THRESHOLD EXCEEDED" if threshold["exceeded"] else "OK")
    )

    if result["warnings"]:
        lines.append("")
        lines.append("Warnings:")
        for warning in result["warnings"]:
            lines.append(f"  - {warning}")

    _append_limitations(lines)
    return "\n".join(lines)


def _format_matched_line(entry):
    delta = entry["delta_bytes"]
    sign = "+" if delta > 0 else ""
    return (
        f"{sign}{delta} bytes ({_format_percent(entry['delta_percent'])})  "
        f"{_format_identity(entry['identity'])}  "
        f"baseline={entry['baseline']['stack_bytes']} "
        f"candidate={entry['candidate']['stack_bytes']} "
        f"class={entry['baseline_classification']}->"
        f"{entry['candidate_classification']}"
    )


def format_comparison_text(result):
    lines = [
        "Stack Usage Comparison",
        f"Baseline: {result['baseline']['input']} "
        f"({result['baseline']['record_count']} records, "
        f"{result['baseline']['report_file_count']} files)",
        f"Candidate: {result['candidate']['input']} "
        f"({result['candidate']['record_count']} records, "
        f"{result['candidate']['report_file_count']} files)",
    ]
    if result["baseline"]["source_root_normalization"]:
        lines.append(
            "Baseline source root normalization: "
            f"{result['baseline']['source_root_normalization']}"
        )
    if result["candidate"]["source_root_normalization"]:
        lines.append(
            "Candidate source root normalization: "
            f"{result['candidate']['source_root_normalization']}"
        )

    lines += [
        "",
        f"Matched functions: {result['matched_count']}",
        f"Added functions: {result['added_count']}",
        f"Removed functions: {result['removed_count']}",
        f"Ambiguous matches: {result['ambiguous_count']}",
        "",
        f"Largest stack-frame regressions (top {len(result['largest_regressions'])}):",
    ]
    if result["largest_regressions"]:
        for entry in result["largest_regressions"]:
            lines.append(f"  {_format_matched_line(entry)}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(
        f"Largest frame-size reductions (top {len(result['largest_reductions'])}):"
    )
    if result["largest_reductions"]:
        for entry in result["largest_reductions"]:
            lines.append(f"  {_format_matched_line(entry)}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(f"Dynamic classification changes ({len(result['classification_changes'])}):")
    if result["classification_changes"]:
        for entry in result["classification_changes"]:
            lines.append(f"  {_format_matched_line(entry)}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(f"Added functions ({len(result['added_functions'])}):")
    if result["added_functions"]:
        for record in result["added_functions"]:
            lines.append(f"  + {_format_frame_record(record)}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(f"Removed functions ({len(result['removed_functions'])}):")
    if result["removed_functions"]:
        for record in result["removed_functions"]:
            lines.append(f"  - {_format_frame_record(record)}")
    else:
        lines.append("  (none)")

    lines.append("")
    lines.append(f"Ambiguous matches ({len(result['ambiguous_matches'])}):")
    if result["ambiguous_matches"]:
        for entry in result["ambiguous_matches"]:
            lines.append(
                f"  {_format_identity(entry['identity'])}: {entry['reason']}"
            )
            for record in entry["baseline_records"]:
                lines.append(f"    baseline: {_format_frame_record(record)}")
            for record in entry["candidate_records"]:
                lines.append(f"    candidate: {_format_frame_record(record)}")
    else:
        lines.append("  (none)")

    thresholds = result["thresholds"]
    lines.append("")
    lines.append("Thresholds:")
    if thresholds["max_growth_bytes"] is None:
        lines.append("  Max growth bytes: not configured")
    else:
        status = "EXCEEDED" if thresholds["max_growth_exceeded"] else "OK"
        lines.append(
            f"  Max growth bytes: {thresholds['max_growth_bytes']} bytes; "
            f"exceeding functions: {thresholds['exceeding_growth_count']}; {status}"
        )
    if thresholds["max_frame_bytes"] is None:
        lines.append("  Max frame bytes: not configured")
    else:
        status = "EXCEEDED" if thresholds["max_frame_exceeded"] else "OK"
        lines.append(
            f"  Max frame bytes: {thresholds['max_frame_bytes']} bytes; "
            f"exceeding candidate functions: {thresholds['exceeding_frame_count']}; "
            f"{status}"
        )
    if not thresholds["fail_on_unbounded"]:
        lines.append("  Fail on unbounded: not enabled")
    else:
        status = "EXCEEDED" if thresholds["unbounded_present"] else "OK"
        lines.append(
            "  Fail on unbounded: enabled; candidate dynamic_unbounded functions: "
            f"{thresholds['dynamic_unbounded_count']}; {status}"
        )
    lines.append(
        "  Result: " + ("THRESHOLD EXCEEDED" if thresholds["exceeded"] else "OK")
    )

    if result["warnings"]:
        lines.append("")
        lines.append("Warnings:")
        for warning in result["warnings"]:
            lines.append(f"  - {warning}")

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
        "--top",
        type=_non_negative_int,
        default=10,
        metavar="N",
        help="number of entries in ranked lists (default: 10)",
    )
    parser.add_argument(
        "--max-frame-bytes",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help=(
            "exit with code 1 when any reported frame exceeds BYTES "
            "(default: no limit)"
        ),
    )
    parser.add_argument(
        "--fail-on-unbounded",
        action="store_true",
        help=(
            "exit with code 1 when a dynamic unbounded stack classification "
            "is present (candidate build for compare)"
        ),
    )


def build_parser():
    parser = argparse.ArgumentParser(
        prog="stack_usage.py",
        description=(
            "Analyze compiler-generated stack usage (.su) reports and compare "
            "stack-frame requirements between two builds. Read-only: no "
            "compilation is triggered."
        ),
        epilog=(
            "Exit codes: 0 = analysis completed and configured thresholds "
            "satisfied; 1 = configured regression or classification limit "
            "exceeded; 2 = invalid, missing or incomplete input evidence."
        ),
    )
    subparsers = parser.add_subparsers(dest="command", required=True)

    analyze = subparsers.add_parser(
        "analyze",
        help="analyze one .su file or an explicitly given report directory",
        description=(
            "Analyze stack usage reports. Without thresholds, this is a "
            "descriptive report and does not fail on large frames."
        ),
    )
    analyze.add_argument(
        "input_path",
        type=Path,
        help="single .su file or build directory containing .su reports",
    )
    _add_common_options(analyze)
    analyze.add_argument(
        "--group-by",
        choices=("none", "file", "directory"),
        default="none",
        help="optional grouping of records by source file or directory",
    )

    compare = subparsers.add_parser(
        "compare",
        help="compare baseline and candidate stack usage reports",
        description=(
            "Compare two builds by stable function identity "
            "(function name, source file and compilation unit)."
        ),
    )
    compare.add_argument(
        "baseline_path",
        type=Path,
        help="baseline .su file or build directory",
    )
    compare.add_argument(
        "candidate_path",
        type=Path,
        help="candidate .su file or build directory",
    )
    _add_common_options(compare)
    compare.add_argument(
        "--max-growth-bytes",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help=(
            "exit with code 1 when a matched function frame grows by more "
            "than BYTES (default: no limit)"
        ),
    )
    compare.add_argument(
        "--baseline-source-root",
        default=None,
        metavar="PATH",
        help=(
            "strip this source root prefix from baseline source paths before "
            "matching"
        ),
    )
    compare.add_argument(
        "--candidate-source-root",
        default=None,
        metavar="PATH",
        help=(
            "strip this source root prefix from candidate source paths before "
            "matching"
        ),
    )
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "analyze":
            result = analyze_reports(
                args.input_path,
                top=args.top,
                max_frame_bytes=args.max_frame_bytes,
                fail_on_unbounded=args.fail_on_unbounded,
                group_by=args.group_by,
            )
            text = format_analysis_text(result)
        else:
            result = compare_reports(
                args.baseline_path,
                args.candidate_path,
                top=args.top,
                max_growth_bytes=args.max_growth_bytes,
                max_frame_bytes=args.max_frame_bytes,
                fail_on_unbounded=args.fail_on_unbounded,
                baseline_source_root=args.baseline_source_root,
                candidate_source_root=args.candidate_source_root,
            )
            text = format_comparison_text(result)
    except StackUsageError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.output_format == "json":
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print(text)
    return 1 if result["thresholds"]["exceeded"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
