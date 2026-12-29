#!/usr/bin/env python3
"""Measure static ELF file and section footprint, and compare two artifacts.

The analyzer is read-only and never executes an inspected binary. It parses
ELF32/ELF64 artifacts with the Python standard library and reuses the base ELF
identification in ``tools/verify/kernel_verifier.py``.

All measurements are static file layout measurements. They are not runtime RAM
usage. PT_LOAD segment sums are raw sums over segment entries and are not
deduplicated for overlapping segments.
"""

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TOOLS_DIR.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

# Reuse the existing ELF header identification without modifying the verifier.
try:
    from tools.verify.kernel_verifier import ELFError, check_elf
except ImportError:
    if str(TOOLS_DIR) not in sys.path:
        sys.path.insert(0, str(TOOLS_DIR))
    from verify.kernel_verifier import ELFError, check_elf


MEASUREMENT_SCOPE = (
    "static ELF file layout and section/segment sizes; not runtime RAM usage"
)
LOAD_SEGMENT_NOTE = (
    "PT_LOAD file and memory values are raw sums over PT_LOAD entries; "
    "overlapping segments are not deduplicated into unique mapped bytes"
)

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFCLASS64 = 2
ELFDATA2LSB = 1
ELFDATA2MSB = 2

SHT_NULL = 0
SHT_PROGBITS = 1
SHT_STRTAB = 3
SHT_NOBITS = 8

SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4

PT_LOAD = 1

EM_ARM = 40
EM_X86_64 = 62
EM_AARCH64 = 183
EM_RISCV = 243

ARCHITECTURE_BY_CLASS_MACHINE = {
    (ELFCLASS64, EM_X86_64): "x86_64",
    (ELFCLASS64, EM_AARCH64): "arm64",
    (ELFCLASS32, EM_ARM): "arm32",
    (ELFCLASS64, EM_RISCV): "riscv64",
    (ELFCLASS32, EM_RISCV): "riscv32",
}

SECTION_TYPE_NAMES = {
    0: "SHT_NULL",
    1: "SHT_PROGBITS",
    2: "SHT_SYMTAB",
    3: "SHT_STRTAB",
    4: "SHT_RELA",
    5: "SHT_HASH",
    6: "SHT_DYNAMIC",
    7: "SHT_NOTE",
    8: "SHT_NOBITS",
    9: "SHT_REL",
    10: "SHT_SHLIB",
    11: "SHT_DYNSYM",
    14: "SHT_INIT_ARRAY",
    15: "SHT_FINI_ARRAY",
    16: "SHT_PREINIT_ARRAY",
    17: "SHT_GROUP",
    18: "SHT_SYMTAB_SHNDX",
    0x70000000: "SHT_ARM_EXIDX",
    0x70000001: "SHT_ARM_PREEMPTMAP",
    0x70000003: "SHT_ARM_ATTRIBUTES",
}

DEBUG_SECTION_PREFIXES = (
    ".debug",
    ".zdebug",
    ".gdb_index",
    ".stab",
    ".stabstr",
    ".line",
    ".gnu_debuglink",
    ".gnu_debugaltlink",
)

METRIC_KEYS = (
    "file_size_bytes",
    "text_bytes",
    "rodata_bytes",
    "data_bytes",
    "bss_bytes",
    "debug_section_file_bytes",
    "debug_section_memory_bytes",
    "alloc_section_file_bytes",
    "alloc_section_memory_bytes",
    "executable_code_file_bytes",
    "executable_code_memory_bytes",
    "load_segment_file_bytes_raw",
    "load_segment_memory_bytes_raw",
)


class FootprintError(Exception):
    """Controlled error for an invalid ELF artifact."""


def _unpack_ehdr(data, endian, elf_class):
    if elf_class == ELFCLASS32:
        required = 52
        fmt = endian + "HHIIIIIHHHHHH"
    else:
        required = 64
        fmt = endian + "HHIQQQIHHHHHH"
    if len(data) < required:
        raise FootprintError(
            f"Truncated ELF{32 if elf_class == ELFCLASS32 else 64} header"
        )
    fields = struct.unpack_from(fmt, data, 16)
    return {
        "e_type": fields[0],
        "e_machine": fields[1],
        "e_version": fields[2],
        "e_entry": fields[3],
        "e_phoff": fields[4],
        "e_shoff": fields[5],
        "e_flags": fields[6],
        "e_ehsize": fields[7],
        "e_phentsize": fields[8],
        "e_phnum": fields[9],
        "e_shentsize": fields[10],
        "e_shnum": fields[11],
        "e_shstrndx": fields[12],
    }


def _unpack_phdr(data, offset, endian, elf_class):
    if elf_class == ELFCLASS32:
        fmt = endian + "IIIIIIII"
        fields = struct.unpack_from(fmt, data, offset)
        return {
            "p_type": fields[0],
            "p_offset": fields[1],
            "p_vaddr": fields[2],
            "p_paddr": fields[3],
            "p_filesz": fields[4],
            "p_memsz": fields[5],
            "p_flags": fields[6],
            "p_align": fields[7],
        }
    fmt = endian + "IIQQQQQQ"
    fields = struct.unpack_from(fmt, data, offset)
    return {
        "p_type": fields[0],
        "p_flags": fields[1],
        "p_offset": fields[2],
        "p_vaddr": fields[3],
        "p_paddr": fields[4],
        "p_filesz": fields[5],
        "p_memsz": fields[6],
        "p_align": fields[7],
    }


def _unpack_shdr(data, offset, endian, elf_class):
    if elf_class == ELFCLASS32:
        fmt = endian + "IIIIIIIIII"
    else:
        fmt = endian + "IIQQQQIIQQ"
    fields = struct.unpack_from(fmt, data, offset)
    return {
        "sh_name": fields[0],
        "sh_type": fields[1],
        "sh_flags": fields[2],
        "sh_addr": fields[3],
        "sh_offset": fields[4],
        "sh_size": fields[5],
        "sh_link": fields[6],
        "sh_info": fields[7],
        "sh_addralign": fields[8],
        "sh_entsize": fields[9],
    }


def _is_debug_section(name):
    return name.startswith(DEBUG_SECTION_PREFIXES)


def analyze_artifact(path):
    """Parse one ELF file and return its static footprint as a dictionary."""
    path = Path(path)

    try:
        info = check_elf(path)
    except ELFError as exc:
        raise FootprintError(str(exc)) from exc

    try:
        data = path.read_bytes()
    except OSError as exc:
        raise FootprintError(f"Cannot read ELF file {path}: {exc}") from exc

    file_size = len(data)
    if file_size < 16:
        raise FootprintError("Truncated ELF identification")

    if data[6] != 1:
        raise FootprintError(f"Unsupported ELF ident version: {data[6]}")

    elf_class = info["class"]
    ei_data = data[5]
    if ei_data == ELFDATA2LSB:
        endian = "<"
        byte_order = "little"
    elif ei_data == ELFDATA2MSB:
        endian = ">"
        byte_order = "big"
    else:
        raise FootprintError(f"Invalid ELF data encoding: {ei_data}")

    ehdr_size = 52 if elf_class == ELFCLASS32 else 64
    phdr_size = 32 if elf_class == ELFCLASS32 else 56
    shdr_size = 40 if elf_class == ELFCLASS32 else 64
    ehdr = _unpack_ehdr(data, endian, elf_class)

    if ehdr["e_version"] != 1:
        raise FootprintError(f"Unsupported ELF header version: {ehdr['e_version']}")
    if ehdr["e_ehsize"] < ehdr_size or ehdr["e_ehsize"] > file_size:
        raise FootprintError(
            f"Invalid ELF header size {ehdr['e_ehsize']} for file size {file_size}"
        )
    if ehdr["e_machine"] != info["machine"]:
        raise FootprintError("ELF machine value is inconsistent")

    arch_key = (elf_class, ehdr["e_machine"])
    architecture = ARCHITECTURE_BY_CLASS_MACHINE.get(arch_key)
    if architecture is None:
        raise FootprintError(
            "Unsupported ELF architecture/class: ELF class "
            f"{elf_class}, machine {ehdr['e_machine']}"
        )

    # Validate and resolve the section header table, including extended numbering.
    sec0 = None
    if ehdr["e_shoff"] == 0:
        if ehdr["e_shnum"] != 0:
            raise FootprintError(
                "Section header count is non-zero but the section header table is absent"
            )
        if ehdr["e_shstrndx"] != 0:
            raise FootprintError(
                "Section name table index is non-zero but the section header table is absent"
            )
        shnum = 0
        shstrndx = 0
    else:
        if ehdr["e_shentsize"] < shdr_size:
            raise FootprintError(
                f"Invalid section header entry size: {ehdr['e_shentsize']}"
            )
        if (
            ehdr["e_shoff"] > file_size
            or shdr_size > file_size - ehdr["e_shoff"]
        ):
            raise FootprintError(
                f"Section header table offset {ehdr['e_shoff']} is outside the file"
            )
        sec0 = _unpack_shdr(data, ehdr["e_shoff"], endian, elf_class)
        if ehdr["e_shnum"] == 0:
            shnum = sec0["sh_size"]
            if shnum == 0:
                raise FootprintError("Extended section header count is zero")
        else:
            shnum = ehdr["e_shnum"]
        if ehdr["e_shstrndx"] == 0xFFFF:
            shstrndx = sec0["sh_link"]
        else:
            shstrndx = ehdr["e_shstrndx"]
        if shnum > (file_size - ehdr["e_shoff"]) // ehdr["e_shentsize"]:
            raise FootprintError(
                f"Section header table with {shnum} entries exceeds the file size"
            )
        if shnum > 0 and shstrndx >= shnum:
            raise FootprintError(
                f"Section name table index {shstrndx} is out of range for {shnum} sections"
            )

    # Validate and resolve the program header table.
    phnum = ehdr["e_phnum"]
    if phnum == 0xFFFF:
        if sec0 is None:
            raise FootprintError(
                "Extended program header count requires a section header table"
            )
        phnum = sec0["sh_info"]
    if ehdr["e_phoff"] == 0:
        if phnum != 0:
            raise FootprintError(
                "Program header count is non-zero but the program header table is absent"
            )
    elif phnum > 0:
        if ehdr["e_phentsize"] < phdr_size:
            raise FootprintError(
                f"Invalid program header entry size: {ehdr['e_phentsize']}"
            )
        if (
            ehdr["e_phoff"] > file_size
            or phnum > (file_size - ehdr["e_phoff"]) // ehdr["e_phentsize"]
        ):
            raise FootprintError(
                f"Program header table with {phnum} entries exceeds the file size"
            )

    load_segments = []
    for index in range(phnum):
        offset = ehdr["e_phoff"] + index * ehdr["e_phentsize"]
        phdr = _unpack_phdr(data, offset, endian, elf_class)
        p_offset = phdr["p_offset"]
        p_filesz = phdr["p_filesz"]
        p_memsz = phdr["p_memsz"]
        if p_offset > file_size:
            raise FootprintError(
                f"Program header {index} offset {p_offset} is outside file size {file_size}"
            )
        if p_filesz > file_size - p_offset:
            raise FootprintError(
                f"Program header {index} file range {p_offset}+{p_filesz} exceeds file size {file_size}"
            )
        if p_memsz < p_filesz:
            raise FootprintError(
                f"Program header {index} memory size {p_memsz} is smaller than file size {p_filesz}"
            )
        if phdr["p_type"] == PT_LOAD:
            load_segments.append(
                {
                    "index": index,
                    "type": PT_LOAD,
                    "type_name": "PT_LOAD",
                    "offset": p_offset,
                    "vaddr": phdr["p_vaddr"],
                    "paddr": phdr["p_paddr"],
                    "file_bytes": p_filesz,
                    "memory_bytes": p_memsz,
                    "flags": phdr["p_flags"],
                    "align": phdr["p_align"],
                }
            )

    overlapping_load_segments = False
    max_end = None
    for segment in sorted(
        (s for s in load_segments if s["memory_bytes"] > 0),
        key=lambda item: (item["vaddr"], item["memory_bytes"]),
    ):
        start = segment["vaddr"]
        end = start + segment["memory_bytes"]
        if max_end is not None and start < max_end:
            overlapping_load_segments = True
        max_end = end if max_end is None else max(max_end, end)

    # Parse and validate all section headers.
    raw_sections = []
    for index in range(shnum):
        offset = ehdr["e_shoff"] + index * ehdr["e_shentsize"]
        shdr = _unpack_shdr(data, offset, endian, elf_class)
        sh_offset = shdr["sh_offset"]
        sh_size = shdr["sh_size"]
        if sh_offset > file_size:
            raise FootprintError(
                f"Section {index} offset {sh_offset} is outside file size {file_size}"
            )
        if shdr["sh_type"] != SHT_NOBITS:
            if sh_size > file_size - sh_offset:
                raise FootprintError(
                    f"Section {index} file range {sh_offset}+{sh_size} exceeds file size {file_size}"
                )
        raw_sections.append(shdr)

    name_table = None
    if shnum > 0 and shstrndx != 0:
        shstr = raw_sections[shstrndx]
        if shstr["sh_type"] != SHT_STRTAB:
            raise FootprintError(
                f"Section name table at index {shstrndx} is not SHT_STRTAB"
            )
        start = shstr["sh_offset"]
        name_table = data[start:start + shstr["sh_size"]]

    sections = []
    for index in range(1, shnum):
        shdr = raw_sections[index]
        if shstrndx == 0:
            name = f"<unnamed-{index}>"
        else:
            name_offset = shdr["sh_name"]
            if (
                name_offset >= len(name_table)
                and not (name_offset == 0 and len(name_table) == 0)
            ):
                raise FootprintError(
                    f"Section {index} name offset {name_offset} is outside the section name table"
                )
            if len(name_table) == 0:
                name = ""
            else:
                end = name_table.find(b"\x00", name_offset)
                if end < 0:
                    raise FootprintError(
                        f"Section {index} name is not NUL-terminated"
                    )
                name = name_table[name_offset:end].decode("utf-8", errors="replace")

        sh_type = shdr["sh_type"]
        sh_flags = shdr["sh_flags"]
        sh_size = shdr["sh_size"]
        is_nobits = sh_type == SHT_NOBITS
        is_alloc = bool(sh_flags & SHF_ALLOC)
        is_exec = bool(sh_flags & SHF_EXECINSTR)
        file_bytes = 0 if is_nobits else sh_size
        memory_bytes = sh_size if is_alloc else 0
        sections.append(
            {
                "index": index,
                "name": name,
                "type": sh_type,
                "type_name": SECTION_TYPE_NAMES.get(sh_type, f"SHT_{sh_type:#x}"),
                "flags": sh_flags,
                "addr": shdr["sh_addr"],
                "offset": shdr["sh_offset"],
                "size": sh_size,
                "file_bytes": file_bytes,
                "memory_bytes": memory_bytes,
                "alloc": is_alloc,
                "executable": is_exec,
                "writable": bool(sh_flags & SHF_WRITE),
                "nobits": is_nobits,
                "debug": _is_debug_section(name),
            }
        )

    metrics = {
        "file_size_bytes": file_size,
        "text_bytes": 0,
        "rodata_bytes": 0,
        "data_bytes": 0,
        "bss_bytes": 0,
        "debug_section_file_bytes": 0,
        "debug_section_memory_bytes": 0,
        "alloc_section_file_bytes": 0,
        "alloc_section_memory_bytes": 0,
        "executable_code_file_bytes": 0,
        "executable_code_memory_bytes": 0,
        "load_segment_file_bytes_raw": sum(s["file_bytes"] for s in load_segments),
        "load_segment_memory_bytes_raw": sum(s["memory_bytes"] for s in load_segments),
    }

    for section in sections:
        name = section["name"]
        if name == ".text":
            metrics["text_bytes"] += section["size"]
        elif name == ".rodata":
            metrics["rodata_bytes"] += section["size"]
        elif name == ".data":
            metrics["data_bytes"] += section["size"]
        elif name == ".bss":
            metrics["bss_bytes"] += section["size"]

        if section["alloc"]:
            metrics["alloc_section_file_bytes"] += section["file_bytes"]
            metrics["alloc_section_memory_bytes"] += section["memory_bytes"]
        if section["alloc"] and section["executable"]:
            metrics["executable_code_file_bytes"] += section["file_bytes"]
            metrics["executable_code_memory_bytes"] += section["memory_bytes"]
        if section["debug"]:
            metrics["debug_section_file_bytes"] += section["file_bytes"]
            metrics["debug_section_memory_bytes"] += section["memory_bytes"]

    warnings = []
    if shnum == 0:
        warnings.append(
            "section header table is absent; section-level metrics are reported as zero"
        )
    elif shstrndx == 0 and len(sections) > 0:
        warnings.append(
            "section name string table is absent; section names are unavailable"
        )
    if overlapping_load_segments:
        warnings.append(
            "PT_LOAD segments overlap; load segment sums are raw sums and may overcount unique mapped bytes"
        )
    if not load_segments:
        warnings.append("no PT_LOAD segments present; load segment metrics are zero")

    return {
        "tool": "elf_footprint",
        "mode": "analyze",
        "artifact": str(path),
        "architecture": architecture,
        "machine": ehdr["e_machine"],
        "elf_class": elf_class,
        "elf_class_name": "ELF32" if elf_class == ELFCLASS32 else "ELF64",
        "byte_order": byte_order,
        "type": ehdr["e_type"],
        "entry_point": ehdr["e_entry"],
        "file_size_bytes": file_size,
        "sha256": hashlib.sha256(data).hexdigest(),
        "section_info_present": shnum > 0,
        "section_count": len(sections),
        "sections": sections,
        "load_segments": load_segments,
        "overlapping_load_segments": overlapping_load_segments,
        "metrics": metrics,
        "warnings": warnings,
        "measurement_scope": MEASUREMENT_SCOPE,
        "load_segment_sum_note": LOAD_SEGMENT_NOTE,
    }


def _aggregate_sections(analysis):
    totals = {}
    for section in analysis["sections"]:
        name = section["name"]
        totals[name] = totals.get(name, 0) + section["size"]
    return totals


def _delta_entry(name, baseline_bytes, candidate_bytes):
    delta = candidate_bytes - baseline_bytes
    percent = None
    if baseline_bytes != 0:
        percent = round(delta * 100.0 / baseline_bytes, 4)
    return {
        "name": name,
        "baseline_bytes": baseline_bytes,
        "candidate_bytes": candidate_bytes,
        "delta_bytes": delta,
        "delta_percent": percent,
    }


def compare_artifacts(
    baseline_path,
    candidate_path,
    max_code_growth=None,
    max_load_memory_growth=None,
):
    """Compare two ELF files and return a deterministic dictionary."""
    baseline = analyze_artifact(baseline_path)
    candidate = analyze_artifact(candidate_path)

    arch_match = baseline["architecture"] == candidate["architecture"]
    class_match = baseline["elf_class"] == candidate["elf_class"]
    byte_order_match = baseline["byte_order"] == candidate["byte_order"]
    equivalent = arch_match and class_match and byte_order_match

    warnings = []
    for warning in baseline["warnings"]:
        warnings.append(f"baseline: {warning}")
    for warning in candidate["warnings"]:
        warnings.append(f"candidate: {warning}")
    if not arch_match:
        warnings.append(
            "architecture mismatch: baseline "
            f"{baseline['architecture']} and candidate {candidate['architecture']}; "
            "this comparison is descriptive only and is not an equivalent optimization benchmark"
        )
    if not class_match:
        warnings.append(
            "ELF class mismatch: baseline "
            f"{baseline['elf_class_name']} and candidate {candidate['elf_class_name']}; "
            "this comparison is descriptive only and is not an equivalent optimization benchmark"
        )
    if not byte_order_match:
        warnings.append(
            "ELF byte order mismatch: baseline "
            f"{baseline['byte_order']}-endian and candidate "
            f"{candidate['byte_order']}-endian; "
            "this comparison is descriptive only and is not an equivalent optimization benchmark"
        )

    metric_comparison = {}
    for key in METRIC_KEYS:
        base_value = baseline["metrics"][key]
        cand_value = candidate["metrics"][key]
        delta = cand_value - base_value
        percent = None
        if base_value != 0:
            percent = round(delta * 100.0 / base_value, 4)
        metric_comparison[key] = {
            "baseline": base_value,
            "candidate": cand_value,
            "delta_bytes": delta,
            "delta_percent": percent,
            "baseline_zero": base_value == 0,
        }

    baseline_sections = _aggregate_sections(baseline)
    candidate_sections = _aggregate_sections(candidate)
    all_names = sorted(set(baseline_sections) | set(candidate_sections))

    added = []
    removed = []
    section_deltas = []
    for name in all_names:
        base_bytes = baseline_sections.get(name, 0)
        cand_bytes = candidate_sections.get(name, 0)
        entry = _delta_entry(name, base_bytes, cand_bytes)
        if name not in baseline_sections:
            added.append(entry)
        elif name not in candidate_sections:
            removed.append(entry)
        if entry["delta_bytes"] != 0:
            section_deltas.append(entry)

    positive = [entry for entry in section_deltas if entry["delta_bytes"] > 0]
    largest_growth = None
    if positive:
        largest_growth = min(
            positive, key=lambda item: (-item["delta_bytes"], item["name"])
        )

    reductions = sorted(
        (entry for entry in section_deltas if entry["delta_bytes"] < 0),
        key=lambda item: (item["delta_bytes"], item["name"]),
    )[:5]

    code_growth = metric_comparison["executable_code_file_bytes"]["delta_bytes"]
    load_growth = metric_comparison["load_segment_memory_bytes_raw"]["delta_bytes"]
    code_exceeded = (
        max_code_growth is not None and code_growth > max_code_growth
    )
    load_exceeded = (
        max_load_memory_growth is not None
        and load_growth > max_load_memory_growth
    )

    return {
        "tool": "elf_footprint",
        "mode": "compare",
        "baseline": baseline,
        "candidate": candidate,
        "architecture_match": arch_match,
        "elf_class_match": class_match,
        "byte_order_match": byte_order_match,
        "equivalent_comparison": equivalent,
        "comparison_scope": (
            "equivalent_same_architecture"
            if equivalent
            else "descriptive_only_not_equivalent_benchmark"
        ),
        "warnings": warnings,
        "metrics": metric_comparison,
        "section_deltas": sorted(section_deltas, key=lambda item: item["name"]),
        "added_sections": added,
        "removed_sections": removed,
        "largest_section_growth": largest_growth,
        "largest_section_reductions": reductions,
        "thresholds": {
            "max_code_growth_bytes": max_code_growth,
            "max_load_memory_growth_bytes": max_load_memory_growth,
            "executable_code_growth_bytes": code_growth,
            "load_memory_growth_bytes": load_growth,
            "executable_code_exceeded": code_exceeded,
            "load_memory_exceeded": load_exceeded,
            "exceeded": code_exceeded or load_exceeded,
        },
        "measurement_scope": MEASUREMENT_SCOPE,
        "load_segment_sum_note": LOAD_SEGMENT_NOTE,
    }


def _format_percent(value):
    if value is None:
        return "n/a (baseline is zero)"
    return f"{value:.2f}%"


def format_analysis_text(result):
    lines = [
        "ELF Footprint Analysis",
        f"Artifact: {result['artifact']}",
        f"Architecture: {result['architecture']}",
        f"ELF class: {result['elf_class_name']} (class {result['elf_class']})",
        f"Byte order: {result['byte_order']}-endian",
        f"Machine: {result['machine']}",
        f"Entry point: 0x{result['entry_point']:x}",
        f"File size: {result['file_size_bytes']} bytes",
        f"SHA-256: {result['sha256']}",
        f"Section info present: {'yes' if result['section_info_present'] else 'no'}",
        "",
        "Sections:",
    ]
    if result["sections"]:
        name_width = max(
            len("Name"), max(len(section["name"]) for section in result["sections"])
        )
        lines.append(
            f"{'Name'.ljust(name_width)}  {'Type':<16}  {'Alloc':<5}  "
            f"{'Declared':>10}  {'File':>10}  {'Memory':>10}"
        )
        for section in result["sections"]:
            alloc = "yes" if section["alloc"] else "no"
            lines.append(
                f"{section['name'].ljust(name_width)}  "
                f"{section['type_name']:<16}  {alloc:<5}  "
                f"{section['size']:>10}  {section['file_bytes']:>10}  "
                f"{section['memory_bytes']:>10}"
            )
    else:
        lines.append("  (none reported)")

    metrics = result["metrics"]
    lines += [
        "",
        "Static layout metrics:",
        f"  .text bytes: {metrics['text_bytes']}",
        f"  .rodata bytes: {metrics['rodata_bytes']}",
        f"  .data bytes: {metrics['data_bytes']}",
        f"  .bss bytes (static memory, SHT_NOBITS is not file-backed): {metrics['bss_bytes']}",
        f"  Debug section footprint (file bytes): {metrics['debug_section_file_bytes']}",
        f"  Debug section footprint (memory bytes): {metrics['debug_section_memory_bytes']}",
        f"  Allocatable section file bytes: {metrics['alloc_section_file_bytes']}",
        f"  Allocatable section memory bytes (includes SHT_NOBITS): {metrics['alloc_section_memory_bytes']}",
        f"  Executable code file bytes: {metrics['executable_code_file_bytes']}",
        f"  Executable code memory bytes: {metrics['executable_code_memory_bytes']}",
        f"  PT_LOAD file bytes (raw sum): {metrics['load_segment_file_bytes_raw']}",
        f"  PT_LOAD memory bytes (raw sum): {metrics['load_segment_memory_bytes_raw']}",
        "",
        f"Load segments (PT_LOAD, count={len(result['load_segments'])}):",
    ]
    if result["load_segments"]:
        for segment in result["load_segments"]:
            lines.append(
                f"  [{segment['index']}] offset=0x{segment['offset']:x} "
                f"vaddr=0x{segment['vaddr']:x} file_bytes={segment['file_bytes']} "
                f"memory_bytes={segment['memory_bytes']} flags=0x{segment['flags']:x}"
            )
    else:
        lines.append("  (none)")

    if result["warnings"]:
        lines.append("")
        lines.append("Warnings:")
        for warning in result["warnings"]:
            lines.append(f"  - {warning}")

    lines += [
        "",
        f"Scope: {result['measurement_scope']}",
        f"Load segment note: {result['load_segment_sum_note']}",
    ]
    return "\n".join(lines)


def format_comparison_text(result):
    baseline = result["baseline"]
    candidate = result["candidate"]
    lines = [
        "ELF Footprint Comparison",
        f"Baseline: {baseline['artifact']} "
        f"({baseline['architecture']}, {baseline['elf_class_name']}, {baseline['byte_order']}-endian)",
        f"Candidate: {candidate['artifact']} "
        f"({candidate['architecture']}, {candidate['elf_class_name']}, {candidate['byte_order']}-endian)",
        f"Comparison scope: {result['comparison_scope']}",
    ]
    if not result["equivalent_comparison"]:
        lines.append(
            "WARNING: Cross-architecture or cross-ELF-class comparison. "
            "Measurements are descriptive only and are not an equivalent optimization benchmark."
        )

    lines += [
        "",
        "Metrics:",
        f"{'Metric':<42}  {'Baseline':>12}  {'Candidate':>12}  {'Delta':>12}  {'Delta %':>16}",
    ]
    for key in METRIC_KEYS:
        metric = result["metrics"][key]
        lines.append(
            f"{key:<42}  {metric['baseline']:>12}  {metric['candidate']:>12}  "
            f"{metric['delta_bytes']:>12}  {_format_percent(metric['delta_percent']):>16}"
        )

    lines.append("")
    lines.append("Added sections:")
    if result["added_sections"]:
        for entry in result["added_sections"]:
            lines.append(
                f"  + {entry['name']}: {entry['candidate_bytes']} bytes"
            )
    else:
        lines.append("  (none)")

    lines.append("Removed sections:")
    if result["removed_sections"]:
        for entry in result["removed_sections"]:
            lines.append(
                f"  - {entry['name']}: {entry['baseline_bytes']} bytes"
            )
    else:
        lines.append("  (none)")

    growth = result["largest_section_growth"]
    lines.append("Largest section growth:")
    if growth is None:
        lines.append("  (none)")
    else:
        lines.append(
            f"  {growth['name']}: baseline={growth['baseline_bytes']} "
            f"candidate={growth['candidate_bytes']} delta=+{growth['delta_bytes']} bytes "
            f"({_format_percent(growth['delta_percent'])})"
        )

    lines.append("Largest section reductions:")
    if result["largest_section_reductions"]:
        for entry in result["largest_section_reductions"]:
            lines.append(
                f"  {entry['name']}: baseline={entry['baseline_bytes']} "
                f"candidate={entry['candidate_bytes']} delta={entry['delta_bytes']} bytes "
                f"({_format_percent(entry['delta_percent'])})"
            )
    else:
        lines.append("  (none)")

    thresholds = result["thresholds"]
    lines.append("")
    lines.append("Thresholds:")
    if thresholds["max_code_growth_bytes"] is None:
        lines.append("  Executable code growth limit: not configured")
    else:
        status = "EXCEEDED" if thresholds["executable_code_exceeded"] else "OK"
        lines.append(
            f"  Executable code growth limit: {thresholds['max_code_growth_bytes']} bytes, "
            f"observed growth={thresholds['executable_code_growth_bytes']} bytes, {status}"
        )
    if thresholds["max_load_memory_growth_bytes"] is None:
        lines.append("  Load memory growth limit: not configured")
    else:
        status = "EXCEEDED" if thresholds["load_memory_exceeded"] else "OK"
        lines.append(
            f"  Load memory growth limit: {thresholds['max_load_memory_growth_bytes']} bytes, "
            f"observed growth={thresholds['load_memory_growth_bytes']} bytes, {status}"
        )
    if thresholds["exceeded"]:
        lines.append("  RESULT: regression threshold exceeded")

    if result["warnings"]:
        lines.append("")
        lines.append("Warnings:")
        for warning in result["warnings"]:
            lines.append(f"  - {warning}")

    lines += [
        "",
        f"Scope: {result['measurement_scope']}",
        f"Load segment note: {result['load_segment_sum_note']}",
    ]
    return "\n".join(lines)


def _non_negative_int(value):
    try:
        number = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"not an integer: {value}") from exc
    if number < 0:
        raise argparse.ArgumentTypeError("must be zero or greater")
    return number


def build_parser():
    parser = argparse.ArgumentParser(
        prog="elf_footprint.py",
        description=(
            "Measure and compare static ELF binary footprint for ELF32/ELF64 artifacts. "
            "Read-only: inspected binaries are never executed."
        ),
        epilog=(
            "Exit codes: 0 = success and limits satisfied; "
            "1 = configured regression threshold exceeded; "
            "2 = invalid artifact or execution error."
        ),
    )
    subparsers = parser.add_subparsers(dest="command", required=True)

    analyze = subparsers.add_parser(
        "analyze",
        help="measure one ELF artifact",
        description="Measure one ELF artifact and report its static footprint.",
    )
    analyze.add_argument("artifact", type=Path, help="ELF file to analyze")
    analyze.add_argument(
        "--json",
        action="store_true",
        dest="json_output",
        help="write deterministic machine-readable JSON instead of text",
    )

    compare = subparsers.add_parser(
        "compare",
        help="compare a baseline ELF artifact with a candidate",
        description=(
            "Compare two ELF artifacts. Differences are descriptive when the "
            "architectures or ELF classes differ."
        ),
    )
    compare.add_argument("baseline", type=Path, help="baseline ELF file")
    compare.add_argument("candidate", type=Path, help="candidate ELF file")
    compare.add_argument(
        "--json",
        action="store_true",
        dest="json_output",
        help="write deterministic machine-readable JSON instead of text",
    )
    compare.add_argument(
        "--max-code-growth",
        "--max-executable-growth",
        "--max-code-growth-bytes",
        dest="max_code_growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help=(
            "exit with code 1 when executable code file bytes grow by more "
            "than BYTES (default: no limit)"
        ),
    )
    compare.add_argument(
        "--max-load-memory-growth",
        "--max-load-memory-growth-bytes",
        dest="max_load_memory_growth",
        type=_non_negative_int,
        default=None,
        metavar="BYTES",
        help=(
            "exit with code 1 when raw PT_LOAD memory bytes grow by more "
            "than BYTES (default: no limit)"
        ),
    )
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "analyze":
            result = analyze_artifact(args.artifact)
            text = format_analysis_text(result)
            exceeded = False
        else:
            result = compare_artifacts(
                args.baseline,
                args.candidate,
                max_code_growth=args.max_code_growth,
                max_load_memory_growth=args.max_load_memory_growth,
            )
            text = format_comparison_text(result)
            exceeded = result["thresholds"]["exceeded"]
    except FootprintError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.json_output:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        print(text)
    return 1 if exceeded else 0


if __name__ == "__main__":
    raise SystemExit(main())
