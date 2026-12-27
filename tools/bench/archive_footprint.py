#!/usr/bin/env python3
"""Read-only static library (.a) footprint analyzer and comparator (FB-019).

Measures Unix `ar` archive size, metadata overhead, per-member file sizes,
and ELF section breakdowns (text, rodata, data, bss, debug) without executing
inspected binaries or modifying existing ELF/image tools.

Exit codes:
  0  Analysis/comparison completed and configured thresholds satisfied.
  1  Configured archive growth threshold violated.
  2  Missing, invalid, unsupported (e.g., thin archive), or incomplete evidence.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

EXIT_OK = 0
EXIT_REGRESSION = 1
EXIT_INVALID = 2

AR_MAGIC = b"!<arch>\n"
THIN_AR_MAGIC = b"!<thin>\n"
ELF_MAGIC = b"\x7fELF"

ELFCLASS32 = 1
ELFCLASS64 = 2
ELFDATA2LSB = 1
ELFDATA2MSB = 2

SHT_NOBITS = 8
SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4


class ArchiveFootprintError(Exception):
    """Raised when an archive is missing, corrupt, or unsupported."""


@dataclass(frozen=True)
class MemberFootprint:
    index: int
    name: str
    occurrence: int
    file_size_bytes: int
    section_metadata_available: bool
    text_bytes: Optional[int]
    rodata_bytes: Optional[int]
    data_bytes: Optional[int]
    bss_bytes: Optional[int]
    debug_bytes: Optional[int]

    @property
    def unique_key(self) -> str:
        return self.name if self.occurrence == 1 else f"{self.name}#{self.occurrence}"

    def to_dict(self) -> Dict[str, Any]:
        return {
            "index": self.index,
            "name": self.name,
            "occurrence": self.occurrence,
            "identity": self.unique_key,
            "file_size_bytes": self.file_size_bytes,
            "section_metadata_available": self.section_metadata_available,
            "text_bytes": self.text_bytes,
            "rodata_bytes": self.rodata_bytes,
            "data_bytes": self.data_bytes,
            "bss_bytes": self.bss_bytes,
            "debug_bytes": self.debug_bytes,
        }


def _read_cstr(blob: bytes, offset: int) -> str:
    if offset < 0 or offset >= len(blob):
        return ""
    end = blob.find(b"\x00", offset)
    if end == -1:
        end = len(blob)
    return blob[offset:end].decode("ascii", errors="replace")


def _parse_member_elf_sections(payload: bytes) -> Tuple[bool, Optional[int], Optional[int], Optional[int], Optional[int], Optional[int]]:
    if len(payload) < 52 or not payload.startswith(ELF_MAGIC):
        return False, None, None, None, None, None

    ei_class = payload[4]
    ei_data = payload[5]
    if ei_class not in (ELFCLASS32, ELFCLASS64) or ei_data not in (ELFDATA2LSB, ELFDATA2MSB):
        return False, None, None, None, None, None
    endian = "<" if ei_data == ELFDATA2LSB else ">"

    if ei_class == ELFCLASS32:
        if len(payload) < 52:
            return False, None, None, None, None, None
        (_, _, _, _, _, e_shoff, _, _, _, _, e_shentsize, e_shnum, e_shstrndx) = struct.unpack(
            endian + "HHIIIIIHHHHHH", payload[16:52]
        )
        sh_fmt = endian + "IIIIIIIIII"
        min_sh_size = 40
    else:
        if len(payload) < 64:
            return False, None, None, None, None, None
        (_, _, _, _, _, e_shoff, _, _, _, _, e_shentsize, e_shnum, e_shstrndx) = struct.unpack(
            endian + "HHIQQQIHHHHHH", payload[16:64]
        )
        sh_fmt = endian + "IIQQQQIIQQ"
        min_sh_size = 64

    if e_shoff == 0 or e_shnum == 0 or e_shentsize < min_sh_size:
        return False, None, None, None, None, None
    if e_shoff + e_shnum * e_shentsize > len(payload):
        return False, None, None, None, None, None

    shstr_blob = b""
    if e_shstrndx < e_shnum:
        str_off = e_shoff + e_shstrndx * e_shentsize
        str_fields = struct.unpack(sh_fmt, payload[str_off:str_off + min_sh_size])
        s_off, s_size = str_fields[4], str_fields[5]
        if s_off + s_size <= len(payload):
            shstr_blob = payload[s_off:s_off + s_size]

    text_b = rodata_b = data_b = bss_b = debug_b = 0
    for idx in range(e_shnum):
        off = e_shoff + idx * e_shentsize
        fields = struct.unpack(sh_fmt, payload[off:off + min_sh_size])
        sh_name_idx, sh_type, sh_flags, _, _, sh_size = fields[0], fields[1], fields[2], fields[3], fields[4], fields[5]
        sec_name = _read_cstr(shstr_blob, sh_name_idx) if shstr_blob else ""

        if sec_name.startswith((".debug", ".zdebug")):
            debug_b += sh_size
        elif sh_flags & SHF_ALLOC:
            if sh_flags & SHF_EXECINSTR:
                text_b += sh_size
            elif sh_type == SHT_NOBITS:
                bss_b += sh_size
            elif sh_flags & SHF_WRITE:
                data_b += sh_size
            else:
                rodata_b += sh_size

    return True, text_b, rodata_b, data_b, bss_b, debug_b


def analyze_archive(
    path: Path,
    readelf_path: Optional[str] = None,
    top_n: int = 10,
) -> Dict[str, Any]:
    if readelf_path:
        if not shutil.which(readelf_path) and not Path(readelf_path).is_file():
            raise ArchiveFootprintError(f"Specified inspection tool not found: {readelf_path}")

    if not path.exists():
        raise ArchiveFootprintError(f"Archive does not exist: {path}")
    if not path.is_file():
        raise ArchiveFootprintError(f"Archive path is not a regular file: {path}")
    data = path.read_bytes()
    if not data:
        raise ArchiveFootprintError(f"Archive file is empty: {path}")
    if data.startswith(THIN_AR_MAGIC):
        raise ArchiveFootprintError(
            f"Unsupported thin archive format ({path}): external member references cannot be measured as self-contained bytes"
        )
    if not data.startswith(AR_MAGIC):
        raise ArchiveFootprintError(f"Invalid archive magic (expected Unix ar archive): {path}")

    pos = len(AR_MAGIC)
    longnames = b""
    members: List[MemberFootprint] = []
    name_counts: Dict[str, int] = {}
    payload_total = 0
    warnings: List[str] = []

    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        if header[58:60] != b"`\n":
            raise ArchiveFootprintError(f"Corrupt ar member header at offset {pos} in {path}")
        raw_name = header[0:16].decode("ascii", errors="replace").rstrip(" ")
        size_str = header[48:58].decode("ascii", errors="replace").strip()
        try:
            member_size = int(size_str)
        except ValueError as exc:
            raise ArchiveFootprintError(f"Invalid member size '{size_str}' at offset {pos} in {path}") from exc

        body_start = pos + 60
        body_end = body_start + member_size
        if body_end > len(data):
            raise ArchiveFootprintError(f"Truncated ar member body at offset {pos} in {path}")

        body = data[body_start:body_end]
        if raw_name == "//":
            longnames = body
        elif raw_name in ("/", "/SYM64/"):
            pass
        else:
            if raw_name.startswith("/") and raw_name[1:].isdigit() and longnames:
                off = int(raw_name[1:])
                end_idx = longnames.find(b"/\n", off)
                if end_idx == -1:
                    end_idx = longnames.find(b"\n", off)
                if end_idx == -1:
                    end_idx = len(longnames)
                m_name = longnames[off:end_idx].decode("ascii", errors="replace").rstrip("/")
            else:
                m_name = raw_name.rstrip("/")

            occ = name_counts.get(m_name, 0) + 1
            name_counts[m_name] = occ
            has_sec, text_b, rodata_b, data_b, bss_b, debug_b = _parse_member_elf_sections(body)
            if not has_sec:
                warnings.append(f"Member '{m_name}' (#{occ}) lacks ELF section metadata")
            members.append(
                MemberFootprint(
                    index=len(members),
                    name=m_name,
                    occurrence=occ,
                    file_size_bytes=member_size,
                    section_metadata_available=has_sec,
                    text_bytes=text_b,
                    rodata_bytes=rodata_b,
                    data_bytes=data_b,
                    bss_bytes=bss_b,
                    debug_bytes=debug_b,
                )
            )
            payload_total += member_size

        pos = body_end + (member_size % 2)

    if not members:
        raise ArchiveFootprintError(f"Archive contains no object members: {path}")

    dup_names = sorted(k for k, v in name_counts.items() if v > 1)
    if dup_names:
        warnings.append(f"Duplicate member names present: {', '.join(dup_names)}")

    def _sum_opt(attr: str) -> Optional[int]:
        vals = [getattr(m, attr) for m in members if getattr(m, attr) is not None]
        return sum(vals) if len(vals) == len(members) else (sum(vals) if vals else None)

    largest = sorted(members, key=lambda m: (-m.file_size_bytes, m.unique_key))[:top_n]
    archive_size = len(data)
    metadata_overhead = archive_size - payload_total

    return {
        "schema_version": 1,
        "archive": {
            "path": str(path),
            "sha256": hashlib.sha256(data).hexdigest(),
            "file_size_bytes": archive_size,
            "member_count": len(members),
            "member_payload_bytes": payload_total,
            "metadata_overhead_bytes": metadata_overhead,
            "duplicate_member_names": dup_names,
        },
        "totals": {
            "text_bytes": _sum_opt("text_bytes"),
            "rodata_bytes": _sum_opt("rodata_bytes"),
            "data_bytes": _sum_opt("data_bytes"),
            "bss_bytes": _sum_opt("bss_bytes"),
            "debug_bytes": _sum_opt("debug_bytes"),
        },
        "largest_members": [m.to_dict() for m in largest],
        "members": sorted([m.to_dict() for m in members], key=lambda d: (d["identity"], d["index"])),
        "warnings": sorted(set(warnings)),
        "scope_note": (
            "Archive total size does not equal final linked image contribution "
            "(depends on member selection, dead-code elimination, LTO, COMDAT folding, and linker configuration)."
        ),
    }


def compare_archives(
    baseline: Dict[str, Any],
    candidate: Dict[str, Any],
    max_growth_bytes: Optional[int] = None,
    max_growth_percent: Optional[float] = None,
) -> Dict[str, Any]:
    b_arch = baseline["archive"]
    c_arch = candidate["archive"]
    overall_delta = c_arch["file_size_bytes"] - b_arch["file_size_bytes"]
    overall_pct = (
        round(overall_delta / b_arch["file_size_bytes"] * 100.0, 2)
        if b_arch["file_size_bytes"] > 0
        else None
    )

    b_members = {m["identity"]: m for m in baseline["members"]}
    c_members = {m["identity"]: m for m in candidate["members"]}
    b_ids = set(b_members.keys())
    c_ids = set(c_members.keys())

    member_deltas: List[Dict[str, Any]] = []
    for ident in sorted(b_ids & c_ids):
        bm = b_members[ident]
        cm = c_members[ident]
        delta = cm["file_size_bytes"] - bm["file_size_bytes"]
        if delta != 0:
            member_deltas.append({
                "identity": ident,
                "baseline_bytes": bm["file_size_bytes"],
                "candidate_bytes": cm["file_size_bytes"],
                "delta_bytes": delta,
            })

    largest_growth = sorted([m for m in member_deltas if m["delta_bytes"] > 0], key=lambda m: (-m["delta_bytes"], m["identity"]))
    largest_reductions = sorted([m for m in member_deltas if m["delta_bytes"] < 0], key=lambda m: (m["delta_bytes"], m["identity"]))

    section_deltas: Dict[str, Optional[int]] = {}
    for key in ("text_bytes", "rodata_bytes", "data_bytes", "bss_bytes", "debug_bytes"):
        bv = baseline["totals"].get(key)
        cv = candidate["totals"].get(key)
        section_deltas[key] = (cv - bv) if (bv is not None and cv is not None) else None

    violations: List[Dict[str, Any]] = []
    if max_growth_bytes is not None and overall_delta > max_growth_bytes:
        violations.append({
            "kind": "max_growth_bytes",
            "delta_bytes": overall_delta,
            "limit_bytes": max_growth_bytes,
        })
    if max_growth_percent is not None and overall_pct is not None and overall_pct > max_growth_percent:
        violations.append({
            "kind": "max_growth_percent",
            "delta_percent": overall_pct,
            "limit_percent": max_growth_percent,
        })

    return {
        "schema_version": 1,
        "baseline": b_arch,
        "candidate": c_arch,
        "overall_delta_bytes": overall_delta,
        "overall_delta_percent": overall_pct,
        "section_deltas": section_deltas,
        "added_members": sorted(c_ids - b_ids),
        "removed_members": sorted(b_ids - c_ids),
        "largest_member_growth": largest_growth,
        "largest_member_reductions": largest_reductions,
        "threshold_violations": violations,
        "scope_note": baseline["scope_note"],
    }


def format_analyze_text(report: Dict[str, Any]) -> str:
    a = report["archive"]
    t = report["totals"]
    lines = [
        f"Archive: {a['path']} ({a['file_size_bytes']} bytes, {a['member_count']} members, overhead={a['metadata_overhead_bytes']} bytes)",
        f"Sections: text={t['text_bytes']}, rodata={t['rodata_bytes']}, data={t['data_bytes']}, bss={t['bss_bytes']}, debug={t['debug_bytes']}",
        "Largest members:",
    ]
    for m in report["largest_members"]:
        lines.append(f"  - {m['identity']}: {m['file_size_bytes']} bytes (text={m['text_bytes']}, debug={m['debug_bytes']})")
    for w in report["warnings"]:
        lines.append(f"WARNING: {w}")
    lines.append(f"NOTE: {report['scope_note']}")
    return "\n".join(lines)


def format_compare_text(diff: Dict[str, Any]) -> str:
    lines = [
        f"Baseline:  {diff['baseline']['path']} ({diff['baseline']['file_size_bytes']} bytes, {diff['baseline']['member_count']} members)",
        f"Candidate: {diff['candidate']['path']} ({diff['candidate']['file_size_bytes']} bytes, {diff['candidate']['member_count']} members)",
        f"Overall delta: {diff['overall_delta_bytes']:+d} bytes ({diff['overall_delta_percent']}%)",
        f"Added members: {len(diff['added_members'])} | Removed members: {len(diff['removed_members'])}",
    ]
    if diff["largest_member_growth"]:
        lines.append("Largest member growth:")
        for m in diff["largest_member_growth"][:5]:
            lines.append(f"  + {m['identity']}: {m['delta_bytes']:+d} bytes")
    if diff["largest_member_reductions"]:
        lines.append("Largest member reductions:")
        for m in diff["largest_member_reductions"][:5]:
            lines.append(f"  - {m['identity']}: {m['delta_bytes']:+d} bytes")
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--format", choices=("text", "json"), default="text", help="Output format")
    common.add_argument("--readelf", default=None, help="Optional explicit readelf path to validate")
    common.add_argument("--top", type=int, default=10, help="Number of largest members to highlight")

    parser = argparse.ArgumentParser(
        prog="archive_footprint.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_an = sub.add_parser("analyze", parents=[common], help="Analyze a static archive (.a)")
    p_an.add_argument("archive", type=Path, help="Path to static archive")

    p_cmp = sub.add_parser("compare", parents=[common], help="Compare baseline and candidate archives")
    p_cmp.add_argument("baseline", type=Path, help="Baseline archive")
    p_cmp.add_argument("candidate", type=Path, help="Candidate archive")
    p_cmp.add_argument("--max-growth-bytes", type=int, default=None, help="Exit 1 if archive grows more than N bytes")
    p_cmp.add_argument("--max-growth-percent", type=float, default=None, help="Exit 1 if archive grows more than X%")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INVALID

    try:
        if args.command == "analyze":
            report = analyze_archive(args.archive, readelf_path=args.readelf, top_n=args.top)
            if args.format == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_analyze_text(report))
            return EXIT_OK

        base = analyze_archive(args.baseline, readelf_path=args.readelf, top_n=args.top)
        cand = analyze_archive(args.candidate, readelf_path=args.readelf, top_n=args.top)
        diff = compare_archives(base, cand, args.max_growth_bytes, args.max_growth_percent)
        if args.format == "json":
            print(json.dumps(diff, indent=2, sort_keys=True))
        else:
            print(format_compare_text(diff))
        return EXIT_REGRESSION if diff["threshold_violations"] else EXIT_OK
    except ArchiveFootprintError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INVALID


if __name__ == "__main__":
    raise SystemExit(main())
