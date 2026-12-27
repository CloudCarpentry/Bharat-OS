#!/usr/bin/env python3
"""Compiler-measured structure layout analyzer and comparator (FB-017).

Parses Clang `-fdump-record-layouts` output (from a saved report file or by
invoking `clang -Xclang -fdump-record-layouts -fsyntax-only` read-only on a C
source/header) or saved JSON layout reports. Never guesses target layouts with
a custom C parser and never modifies source files.

Exit codes:
  0  Analysis/comparison completed and configured thresholds/policies satisfied.
  1  Configured regression threshold or ABI risk policy violated.
  2  Missing, invalid, unsupported, or ambiguous layout evidence.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

EXIT_OK = 0
EXIT_VIOLATION = 1
EXIT_INVALID = 2

DEFAULT_TIMEOUT_SECONDS = 30

RECORD_HEADER_RE = re.compile(r"^\s*(\d+)\s*\|\s*(struct|union|class)\s+([^\s]+)\s*$")
FIELD_LINE_RE = re.compile(r"^\s*(\d+)(?::(\d+-\d+))?\s*\|\s+(.+?)\s+([^\s]+)\s*$")
SUMMARY_RE = re.compile(
    r"^\s*\|\s*\[sizeof=(\d+)(?:,\s*dsize=(\d+))?,\s*align=(\d+)"
)


class StructLayoutError(Exception):
    """Raised when layout evidence is missing, invalid, or ambiguous."""


@dataclass(frozen=True)
class FieldLayout:
    offset_bytes: int
    bitfield_range: Optional[str]
    type_name: str
    name: str
    size_bytes: Optional[int] = None
    padding_after_bytes: Optional[int] = None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "offset_bytes": self.offset_bytes,
            "bitfield_range": self.bitfield_range,
            "type_name": self.type_name,
            "name": self.name,
            "size_bytes": self.size_bytes,
            "padding_after_bytes": self.padding_after_bytes,
        }


@dataclass(frozen=True)
class RecordLayout:
    name: str
    kind: str  # struct | union | class
    sizeof_bytes: int
    align_bytes: int
    dsize_bytes: Optional[int]
    packed: bool
    fields: Tuple[FieldLayout, ...]
    internal_padding_bytes: Optional[int]
    trailing_padding_bytes: Optional[int]

    def to_dict(self) -> Dict[str, Any]:
        return {
            "name": self.name,
            "kind": self.kind,
            "sizeof_bytes": self.sizeof_bytes,
            "align_bytes": self.align_bytes,
            "dsize_bytes": self.dsize_bytes,
            "packed": self.packed,
            "fields": [f.to_dict() for f in self.fields],
            "internal_padding_bytes": self.internal_padding_bytes,
            "trailing_padding_bytes": self.trailing_padding_bytes,
        }


def _extract_nested_type_sizes(blocks: Sequence[Tuple[str, str, int, int, Optional[int], List[Tuple[int, Optional[str], str, str]]]]) -> Dict[str, int]:
    sizes: Dict[str, int] = {}
    for kind, name, sizeof_b, _align_b, _dsize_b, _fields in blocks:
        sizes[f"{kind} {name}"] = sizeof_b
        sizes[name] = sizeof_b
    return sizes


def _infer_known_field_sizes(
    kind: str,
    sizeof_bytes: int,
    raw_fields: Sequence[Tuple[int, Optional[str], str, str]],
    nested_sizes: Dict[str, int],
) -> Tuple[Tuple[FieldLayout, ...], Optional[int], Optional[int]]:
    """Conservatively compute field spans and padding only when unambiguous."""
    if not raw_fields:
        return (), None, None

    if kind == "union":
        fields = tuple(
            FieldLayout(
                offset_bytes=off,
                bitfield_range=bf,
                type_name=tname,
                name=fname,
                size_bytes=nested_sizes.get(tname),
                padding_after_bytes=None,
            )
            for off, bf, tname, fname in raw_fields
        )
        return fields, None, None

    # For structs: if there are bitfields or flexible array members, mark padding conservative (None)
    has_bitfield = any(bf is not None for _, bf, _, _ in raw_fields)
    fields_out: List[FieldLayout] = []
    known_internal_pad = 0
    internal_pad_complete = not has_bitfield

    for idx, (off, bf, tname, fname) in enumerate(raw_fields):
        f_size = nested_sizes.get(tname)
        if f_size is None and idx + 1 < len(raw_fields) and bf is None:
            next_off = raw_fields[idx + 1][0]
            if next_off >= off:
                # Span to next field includes any alignment padding after this field
                f_size = None
        pad_after: Optional[int] = None
        if f_size is not None and idx + 1 < len(raw_fields) and bf is None:
            next_off = raw_fields[idx + 1][0]
            if next_off >= off + f_size:
                pad_after = next_off - (off + f_size)
                known_internal_pad += pad_after
        elif idx + 1 < len(raw_fields):
            internal_pad_complete = False

        fields_out.append(
            FieldLayout(
                offset_bytes=off,
                bitfield_range=bf,
                type_name=tname,
                name=fname,
                size_bytes=f_size,
                padding_after_bytes=pad_after,
            )
        )

    last_off, last_bf, last_tname, _ = raw_fields[-1]
    trailing_pad: Optional[int] = None
    last_size = nested_sizes.get(last_tname)
    if last_size is not None and last_bf is None and sizeof_bytes >= last_off + last_size:
        trailing_pad = sizeof_bytes - (last_off + last_size)

    return (
        tuple(fields_out),
        known_internal_pad if internal_pad_complete else None,
        trailing_pad,
    )


def parse_clang_record_layouts(
    text: str,
    source_path: str,
    target: Optional[str] = None,
    compiler: Optional[str] = None,
) -> Dict[str, Any]:
    """Parse Clang `-fdump-record-layouts` text output."""
    if not text.strip():
        raise StructLayoutError(f"Empty layout report: {source_path}")

    blocks: List[Tuple[str, str, int, int, Optional[int], List[Tuple[int, Optional[str], str, str]]]] = []
    lines = text.splitlines()
    i = 0
    while i < len(lines):
        m_hdr = RECORD_HEADER_RE.match(lines[i])
        if not m_hdr:
            i += 1
            continue
        _base_off, kind, name = m_hdr.groups()
        i += 1
        raw_fields: List[Tuple[int, Optional[str], str, str]] = []
        sizeof_b: Optional[int] = None
        align_b: Optional[int] = None
        dsize_b: Optional[int] = None

        while i < len(lines):
            line = lines[i]
            m_sum = SUMMARY_RE.match(line)
            if m_sum:
                sizeof_b = int(m_sum.group(1))
                dsize_b = int(m_sum.group(2)) if m_sum.group(2) is not None else None
                align_b = int(m_sum.group(3))
                i += 1
                break
            if RECORD_HEADER_RE.match(line) or line.startswith("*** Dumping AST Record Layout"):
                break
            m_fld = FIELD_LINE_RE.match(line)
            if m_fld:
                off = int(m_fld.group(1))
                bf = m_fld.group(2)
                tname = m_fld.group(3).strip()
                fname = m_fld.group(4).strip()
                raw_fields.append((off, bf, tname, fname))
            i += 1

        if sizeof_b is None or align_b is None:
            raise StructLayoutError(
                f"Incomplete or unsupported record layout block for '{kind} {name}' in {source_path}"
            )
        blocks.append((kind, name, sizeof_b, align_b, dsize_b, raw_fields))

    if not blocks:
        raise StructLayoutError(f"No Clang record layout blocks found in {source_path}")

    nested_sizes = _extract_nested_type_sizes(blocks)
    records_by_name: Dict[str, List[RecordLayout]] = {}
    for kind, name, sizeof_b, align_b, dsize_b, raw_fields in blocks:
        fields, internal_pad, trailing_pad = _infer_known_field_sizes(
            kind, sizeof_b, raw_fields, nested_sizes
        )
        packed = align_b == 1
        rec = RecordLayout(
            name=name,
            kind=kind,
            sizeof_bytes=sizeof_b,
            align_bytes=align_b,
            dsize_bytes=dsize_b,
            packed=packed,
            fields=fields,
            internal_padding_bytes=internal_pad,
            trailing_padding_bytes=trailing_pad,
        )
        records_by_name.setdefault(name, []).append(rec)

    ambiguous: List[str] = []
    unique_records: Dict[str, Dict[str, Any]] = {}
    for name in sorted(records_by_name):
        variants = records_by_name[name]
        sigs = {(v.kind, v.sizeof_bytes, v.align_bytes, v.fields) for v in variants}
        if len(sigs) > 1:
            ambiguous.append(name)
        unique_records[name] = variants[-1].to_dict()

    limitations = [
        "Field sizes and padding are reported only when directly observable from nested record sizes; "
        "scalar/opaque field sizes are not guessed."
    ]
    if ambiguous:
        limitations.append(
            f"Ambiguous/duplicate structure identities detected: {', '.join(ambiguous)}"
        )

    return {
        "schema_version": 1,
        "source": source_path,
        "format": "clang_record_layout",
        "metadata": {
            "target": target or "unspecified",
            "compiler": compiler or "clang_dump",
        },
        "record_count": len(unique_records),
        "ambiguous_identities": ambiguous,
        "records": unique_records,
        "limitations": limitations,
    }


def run_clang_layout_dump(
    source_path: Path,
    clang_path: Optional[str] = None,
    target: Optional[str] = None,
    include_dirs: Sequence[Path] = (),
    timeout: int = DEFAULT_TIMEOUT_SECONDS,
) -> Tuple[str, str]:
    """Invoke clang read-only with -fdump-record-layouts."""
    compiler = clang_path or shutil.which("clang")
    if not compiler or (clang_path and not Path(compiler).is_file() and not shutil.which(compiler)):
        raise StructLayoutError(f"Clang compiler not found: {clang_path or 'clang'}")
    resolved_compiler = shutil.which(compiler) or compiler

    import os
    cmd = [resolved_compiler, "-Xclang", "-fdump-record-layouts", "-S", "-o", os.devnull]
    if target:
        cmd.extend(["--target=" + target])
    for inc in include_dirs:
        cmd.extend(["-I", str(inc)])
    cmd.append(str(source_path))

    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise StructLayoutError(f"Clang layout dump timed out after {timeout}s") from exc
    except OSError as exc:
        raise StructLayoutError(f"Failed to execute {resolved_compiler}: {exc}") from exc

    if proc.returncode != 0:
        raise StructLayoutError(
            f"Clang failed (exit {proc.returncode}) on {source_path}: {proc.stderr.strip()}"
        )
    return proc.stdout, resolved_compiler


def load_layout_report(
    path: Path,
    source_c: bool = False,
    clang_path: Optional[str] = None,
    target: Optional[str] = None,
    include_dirs: Sequence[Path] = (),
    timeout: int = DEFAULT_TIMEOUT_SECONDS,
) -> Dict[str, Any]:
    if not path.exists():
        raise StructLayoutError(f"Input file not found: {path}")
    if not path.is_file():
        raise StructLayoutError(f"Input path is not a regular file: {path}")
    if path.stat().st_size == 0:
        raise StructLayoutError(f"Input file is empty: {path}")

    if source_c or path.suffix in (".c", ".h", ".cc", ".cpp"):
        dump_text, compiler = run_clang_layout_dump(
            path, clang_path=clang_path, target=target, include_dirs=include_dirs, timeout=timeout
        )
        return parse_clang_record_layouts(dump_text, str(path), target=target, compiler=compiler)

    raw = path.read_text(encoding="utf-8", errors="replace")
    if raw.lstrip().startswith("{"):
        try:
            data = json.loads(raw)
        except json.JSONDecodeError as exc:
            raise StructLayoutError(f"Malformed JSON layout report {path}: {exc}") from exc
        if not isinstance(data, dict) or "records" not in data:
            raise StructLayoutError(f"JSON file {path} is not a valid struct_layout report")
        return data

    return parse_clang_record_layouts(raw, str(path), target=target)


def apply_memory_estimates(
    report: Dict[str, Any],
    counts: Dict[str, int],
    default_count: Optional[int] = None,
) -> Dict[str, Any]:
    estimates: Dict[str, Any] = {}
    for name, rec in sorted(report["records"].items()):
        cnt = counts.get(name, default_count)
        if cnt is not None:
            estimates[name] = {
                "assumed_count": cnt,
                "sizeof_bytes": rec["sizeof_bytes"],
                "estimated_total_bytes": rec["sizeof_bytes"] * cnt,
                "estimate_only": True,
                "note": "Estimated static storage (sizeof * assumed_count); not measured runtime RAM.",
            }
    out = dict(report)
    out["memory_estimates"] = estimates
    return out


def compare_layouts(
    baseline: Dict[str, Any],
    candidate: Dict[str, Any],
    abi_prefixes: Sequence[str] = ("bh_", "bharat_"),
    counts: Optional[Dict[str, int]] = None,
    default_count: Optional[int] = None,
    max_size_growth_bytes: Optional[int] = None,
) -> Dict[str, Any]:
    warnings: List[str] = []
    b_meta = baseline.get("metadata", {})
    c_meta = candidate.get("metadata", {})
    for key in ("target", "compiler"):
        if b_meta.get(key) != c_meta.get(key):
            warnings.append(
                f"Metadata mismatch for '{key}': baseline='{b_meta.get(key)}', candidate='{c_meta.get(key)}'"
            )

    if baseline.get("ambiguous_identities") or candidate.get("ambiguous_identities"):
        warnings.append("Ambiguous structure identities present in baseline or candidate")

    b_recs = baseline["records"]
    c_recs = candidate["records"]
    b_names = set(b_recs.keys())
    c_names = set(c_recs.keys())

    changes: List[Dict[str, Any]] = []
    abi_risks: List[Dict[str, Any]] = []
    threshold_violations: List[Dict[str, Any]] = []

    for name in sorted(b_names & c_names):
        br = b_recs[name]
        cr = c_recs[name]
        size_delta = cr["sizeof_bytes"] - br["sizeof_bytes"]
        align_delta = cr["align_bytes"] - br["align_bytes"]

        b_fields = {f["name"]: f for f in br["fields"]}
        c_fields = {f["name"]: f for f in cr["fields"]}
        added_members = sorted(set(c_fields.keys()) - set(b_fields.keys()))
        removed_members = sorted(set(b_fields.keys()) - set(c_fields.keys()))
        offset_changes = [
            {
                "member": fn,
                "baseline_offset": b_fields[fn]["offset_bytes"],
                "candidate_offset": c_fields[fn]["offset_bytes"],
            }
            for fn in sorted(set(b_fields.keys()) & set(c_fields.keys()))
            if b_fields[fn]["offset_bytes"] != c_fields[fn]["offset_bytes"]
        ]

        is_changed = bool(size_delta or align_delta or added_members or removed_members or offset_changes)
        if not is_changed:
            continue

        is_abi_struct = any(name.startswith(p) for p in abi_prefixes) or name.endswith("_t")
        cnt = (counts or {}).get(name, default_count)
        est_delta = size_delta * cnt if cnt is not None else None

        entry = {
            "name": name,
            "baseline_sizeof": br["sizeof_bytes"],
            "candidate_sizeof": cr["sizeof_bytes"],
            "size_delta_bytes": size_delta,
            "baseline_align": br["align_bytes"],
            "candidate_align": cr["align_bytes"],
            "align_delta_bytes": align_delta,
            "added_members": added_members,
            "removed_members": removed_members,
            "offset_changes": offset_changes,
            "abi_surface": is_abi_struct,
            "assumed_count": cnt,
            "estimated_storage_delta_bytes": est_delta,
        }
        changes.append(entry)
        if is_abi_struct:
            abi_risks.append({
                "name": name,
                "reason": "Externally visible / ABI-named structure layout changed",
                "size_delta_bytes": size_delta,
                "offset_changes_count": len(offset_changes),
            })
        if max_size_growth_bytes is not None and size_delta > max_size_growth_bytes:
            threshold_violations.append({
                "name": name,
                "size_delta_bytes": size_delta,
                "limit_bytes": max_size_growth_bytes,
            })

    return {
        "schema_version": 1,
        "baseline_source": baseline.get("source"),
        "candidate_source": candidate.get("source"),
        "warnings": sorted(set(warnings)),
        "added_structs": sorted(c_names - b_names),
        "removed_structs": sorted(b_names - c_names),
        "changes": changes,
        "potential_abi_changes": abi_risks,
        "threshold_violations": threshold_violations,
        "estimate_disclaimer": "Any estimated_storage_delta_bytes values are static sizeof * assumed_count projections, not measured runtime RAM savings.",
    }


def _parse_counts(raw_counts: Sequence[str]) -> Dict[str, int]:
    parsed: Dict[str, int] = {}
    for item in raw_counts:
        if "=" not in item:
            raise StructLayoutError(f"Invalid --count '{item}'; expected STRUCT=N")
        name, val_str = item.split("=", 1)
        try:
            val = int(val_str)
        except ValueError as exc:
            raise StructLayoutError(f"Invalid count integer in '{item}'") from exc
        if val < 0:
            raise StructLayoutError(f"Count must be non-negative in '{item}'")
        parsed[name.strip()] = val
    return parsed


def format_analyze_text(report: Dict[str, Any]) -> str:
    lines = [
        f"Source: {report['source']} (format={report['format']}, target={report['metadata'].get('target')})",
        f"Records: {report['record_count']} | Ambiguous: {len(report.get('ambiguous_identities', []))}",
    ]
    for name, rec in sorted(report["records"].items()):
        lines.append(
            f"  {rec['kind']} {name}: sizeof={rec['sizeof_bytes']}, align={rec['align_bytes']}, "
            f"packed={rec['packed']}, fields={len(rec['fields'])}"
        )
    if report.get("memory_estimates"):
        lines.append("Memory storage estimates (assumed counts, not runtime RAM):")
        for name, est in sorted(report["memory_estimates"].items()):
            lines.append(
                f"  {name} x {est['assumed_count']} = {est['estimated_total_bytes']} bytes"
            )
    for note in report.get("limitations", []):
        lines.append(f"NOTE: {note}")
    return "\n".join(lines)


def format_compare_text(diff: Dict[str, Any]) -> str:
    lines = [
        f"Baseline:  {diff['baseline_source']}",
        f"Candidate: {diff['candidate_source']}",
    ]
    for w in diff["warnings"]:
        lines.append(f"WARNING: {w}")
    lines.append(
        f"Added structs: {len(diff['added_structs'])} | Removed: {len(diff['removed_structs'])} | "
        f"Changed: {len(diff['changes'])} | Potential ABI risks: {len(diff['potential_abi_changes'])}"
    )
    for ch in diff["changes"]:
        lines.append(
            f"  ~ {ch['name']}: sizeof {ch['baseline_sizeof']} -> {ch['candidate_sizeof']} "
            f"(delta={ch['size_delta_bytes']:+d}B), align {ch['baseline_align']} -> {ch['candidate_align']}"
        )
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--format", choices=("text", "json"), default="text", help="Output format")
    common.add_argument("--source-c", action="store_true", help="Treat inputs as C/C++ source files and invoke clang")
    common.add_argument("--clang", default=None, help="Explicit path to clang binary")
    common.add_argument("--target", default=None, help="Target triple for clang (e.g., x86_64-unknown-none-elf)")
    common.add_argument("-I", "--include-dir", type=Path, action="append", default=[], help="Include directory for clang")
    common.add_argument("--count", action="append", default=[], help="Object count assumption STRUCT=N")
    common.add_argument("--assume-count", type=int, default=None, help="Default object count assumption for all structs")
    common.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT_SECONDS, help="Compiler timeout (s)")

    parser = argparse.ArgumentParser(
        prog="struct_layout.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_an = sub.add_parser("analyze", parents=[common], help="Analyze structure layouts")
    p_an.add_argument("input", type=Path, help="Clang layout dump, JSON report, or C source")

    p_cmp = sub.add_parser("compare", parents=[common], help="Compare baseline and candidate layouts")
    p_cmp.add_argument("baseline", type=Path, help="Baseline layout report or C source")
    p_cmp.add_argument("candidate", type=Path, help="Candidate layout report or C source")
    p_cmp.add_argument("--max-size-growth-bytes", type=int, default=None, help="Exit 1 if any struct grows more than N bytes")
    p_cmp.add_argument("--fail-on-abi-risk", action="store_true", help="Exit 1 if potential ABI changes are detected")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INVALID

    try:
        counts = _parse_counts(args.count)
        if args.assume_count is not None and args.assume_count < 0:
            raise StructLayoutError("--assume-count must be non-negative")

        if args.command == "analyze":
            report = load_layout_report(
                args.input,
                source_c=args.source_c,
                clang_path=args.clang,
                target=args.target,
                include_dirs=args.include_dir,
                timeout=args.timeout,
            )
            if counts or args.assume_count is not None:
                report = apply_memory_estimates(report, counts, args.assume_count)
            if args.format == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_analyze_text(report))
            return EXIT_INVALID if report.get("ambiguous_identities") else EXIT_OK

        base = load_layout_report(
            args.baseline,
            source_c=args.source_c,
            clang_path=args.clang,
            target=args.target,
            include_dirs=args.include_dir,
            timeout=args.timeout,
        )
        cand = load_layout_report(
            args.candidate,
            source_c=args.source_c,
            clang_path=args.clang,
            target=args.target,
            include_dirs=args.include_dir,
            timeout=args.timeout,
        )
        diff = compare_layouts(
            base,
            cand,
            counts=counts,
            default_count=args.assume_count,
            max_size_growth_bytes=args.max_size_growth_bytes,
        )
        if args.format == "json":
            print(json.dumps(diff, indent=2, sort_keys=True))
        else:
            print(format_compare_text(diff))

        if base.get("ambiguous_identities") or cand.get("ambiguous_identities"):
            return EXIT_INVALID
        if diff["threshold_violations"]:
            return EXIT_VIOLATION
        if args.fail_on_abi_risk and diff["potential_abi_changes"]:
            return EXIT_VIOLATION
        return EXIT_OK
    except StructLayoutError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INVALID


if __name__ == "__main__":
    raise SystemExit(main())
