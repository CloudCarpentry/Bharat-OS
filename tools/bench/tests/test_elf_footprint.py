import contextlib
import hashlib
import io
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
TOOLS_DIR = REPO / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from bench.elf_footprint import (  # noqa: E402
    FootprintError,
    analyze_artifact,
    compare_artifacts,
    main,
)

SCRIPT = REPO / "tools" / "bench" / "elf_footprint.py"

SHT_NULL = 0
SHT_PROGBITS = 1
SHT_STRTAB = 3
SHT_NOBITS = 8
SHF_WRITE = 0x1
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
PT_LOAD = 1
PT_NOTE = 4


def _align(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def default_sections():
    return [
        {
            "name": ".text",
            "type": SHT_PROGBITS,
            "flags": SHF_ALLOC | SHF_EXECINSTR,
            "data": b"\x90" * 32,
            "align": 16,
        },
        {
            "name": ".rodata",
            "type": SHT_PROGBITS,
            "flags": SHF_ALLOC,
            "data": b"hello\x00",
            "align": 8,
        },
        {
            "name": ".data",
            "type": SHT_PROGBITS,
            "flags": SHF_ALLOC | SHF_WRITE,
            "data": b"\x01\x02\x03\x04",
            "align": 8,
        },
        {
            "name": ".bss",
            "type": SHT_NOBITS,
            "flags": SHF_ALLOC | SHF_WRITE,
            "size": 64,
            "align": 8,
        },
        {
            "name": ".debug_info",
            "type": SHT_PROGBITS,
            "flags": 0,
            "data": b"debug" * 4,
            "align": 1,
        },
    ]


def default_segments():
    return [
        {"section": ".text", "vaddr": 0x400000, "flags": 5},
        {"section": ".rodata", "vaddr": 0x401000, "flags": 4},
        {
            "section": ".data",
            "vaddr": 0x402000,
            "flags": 6,
            "memsz_extra": 64,
        },
    ]


def build_elf(
    elf_class=2,
    endian="little",
    machine=62,
    entry=0x400000,
    sections=None,
    segments=None,
    e_type=2,
    ident_version=1,
    ehdr_version=1,
    add_shstrtab=True,
):
    """Build a valid synthetic ELF fixture entirely in memory."""
    if sections is None:
        sections = default_sections()
    if segments is None:
        segments = default_segments()

    endian_ch = "<" if endian == "little" else ">"
    data_encoding = 1 if endian == "little" else 2
    ehdr_size = 52 if elf_class == 1 else 64
    phdr_size = 32 if elf_class == 1 else 56
    shdr_size = 40 if elf_class == 1 else 64
    phnum = len(segments)

    name_offsets = {}
    strtab = bytearray(b"\x00")
    for spec in sections:
        name_offsets[spec["name"]] = len(strtab)
        strtab += spec["name"].encode("ascii") + b"\x00"
    if add_shstrtab:
        shstrtab_name_offset = len(strtab)
        strtab += b".shstrtab\x00"
    else:
        shstrtab_name_offset = 0
    strtab_bytes = bytes(strtab)

    prepared = []
    for index, spec in enumerate(sections, start=1):
        section_type = spec.get("type", SHT_PROGBITS)
        if section_type == SHT_NOBITS:
            size = spec["size"]
        else:
            size = len(spec.get("data", b""))
        prepared.append((index, spec, section_type, size))

    cursor = _align(ehdr_size + phnum * phdr_size, 16)
    offsets = {}
    for index, spec, section_type, size in prepared:
        if section_type == SHT_NOBITS:
            offsets[index] = cursor
        else:
            alignment = spec.get("align", 1)
            cursor = _align(cursor, alignment)
            offsets[index] = cursor
            cursor += size

    if add_shstrtab:
        shstr_offset = cursor
        cursor += len(strtab_bytes)
    else:
        shstr_offset = 0

    shoff = _align(cursor, 8 if elf_class == 2 else 4)
    num_sections = 1 + len(sections) + (1 if add_shstrtab else 0)
    total_size = shoff + num_sections * shdr_size
    buffer = bytearray(total_size)

    for index, spec, section_type, size in prepared:
        if section_type != SHT_NOBITS:
            payload = spec.get("data", b"")
            if len(payload) != size:
                raise ValueError("section payload size mismatch")
            buffer[offsets[index]:offsets[index] + size] = payload
    if add_shstrtab:
        buffer[shstr_offset:shstr_offset + len(strtab_bytes)] = strtab_bytes

    by_name = {item[1]["name"]: item for item in prepared}
    for segment_index, segment in enumerate(segments):
        segment_type = segment.get("type", PT_LOAD)
        flags = segment.get("flags", 5)
        vaddr = segment.get("vaddr", 0x400000 + segment_index * 0x1000)
        paddr = segment.get("paddr", vaddr)
        align = segment.get("align", 0x1000)
        if "section" in segment:
            _index, _spec, section_type, section_size = by_name[segment["section"]]
            offset = segment.get("offset", offsets[_index])
            if section_type == SHT_NOBITS:
                default_filesz = 0
                base_memsz = section_size
            else:
                default_filesz = section_size
                base_memsz = section_size
            filesz = segment.get("filesz", default_filesz)
            memsz = segment.get(
                "memsz", base_memsz + segment.get("memsz_extra", 0)
            )
        else:
            offset = segment.get("offset", 0)
            filesz = segment.get("filesz", 0)
            memsz = segment.get(
                "memsz", filesz + segment.get("memsz_extra", 0)
            )

        if elf_class == 1:
            phdr = struct.pack(
                endian_ch + "IIIIIIII",
                segment_type,
                offset,
                vaddr,
                paddr,
                filesz,
                memsz,
                flags,
                align,
            )
        else:
            phdr = struct.pack(
                endian_ch + "IIQQQQQQ",
                segment_type,
                flags,
                offset,
                vaddr,
                paddr,
                filesz,
                memsz,
                align,
            )
        start = ehdr_size + segment_index * phdr_size
        buffer[start:start + phdr_size] = phdr

    def pack_shdr(section_index, values):
        if elf_class == 1:
            fmt = endian_ch + "IIIIIIIIII"
        else:
            fmt = endian_ch + "IIQQQQIIQQ"
        start = shoff + section_index * shdr_size
        buffer[start:start + shdr_size] = struct.pack(fmt, *values)

    # Section 0 is the reserved SHT_NULL entry.
    pack_shdr(0, (0,) * 10)

    for index, spec, section_type, size in prepared:
        sh_name = name_offsets[spec["name"]] if add_shstrtab else 0
        values = (
            sh_name,
            section_type,
            spec.get("flags", 0),
            spec.get("addr", 0),
            offsets[index],
            size,
            spec.get("link", 0),
            spec.get("info", 0),
            spec.get("align", 1),
            spec.get("entsize", 0),
        )
        pack_shdr(index, values)

    if add_shstrtab:
        pack_shdr(
            len(sections) + 1,
            (
                shstrtab_name_offset,
                SHT_STRTAB,
                0,
                0,
                shstr_offset,
                len(strtab_bytes),
                0,
                0,
                1,
                0,
            ),
        )

    e_phoff = ehdr_size if phnum > 0 else 0
    e_shstrndx = len(sections) + 1 if add_shstrtab else 0
    ident = (
        b"\x7fELF"
        + bytes([elf_class, data_encoding, ident_version, 0, 0])
        + b"\x00" * 7
    )
    buffer[:16] = ident
    if elf_class == 1:
        header = struct.pack(
            endian_ch + "HHIIIIIHHHHHH",
            e_type,
            machine,
            ehdr_version,
            entry,
            e_phoff,
            shoff,
            0,
            ehdr_size,
            phdr_size,
            phnum,
            shdr_size,
            num_sections,
            e_shstrndx,
        )
    else:
        header = struct.pack(
            endian_ch + "HHIQQQIHHHHHH",
            e_type,
            machine,
            ehdr_version,
            entry,
            e_phoff,
            shoff,
            0,
            ehdr_size,
            phdr_size,
            phnum,
            shdr_size,
            num_sections,
            e_shstrndx,
        )
    buffer[16:16 + len(header)] = header
    return bytes(buffer)


def _ehdr_field_offsets(elf_class):
    if elf_class == 1:
        return {"shoff": 32, "shnum": 48, "shstrndx": 50, "shentsize": 46}
    return {"shoff": 40, "shnum": 60, "shstrndx": 62, "shentsize": 58}


def strip_section_headers(data, elf_class=2, endian="little"):
    endian_ch = "<" if endian == "little" else ">"
    offsets = _ehdr_field_offsets(elf_class)
    buffer = bytearray(data)
    struct.pack_into(
        endian_ch + ("I" if elf_class == 1 else "Q"),
        buffer,
        offsets["shoff"],
        0,
    )
    struct.pack_into(endian_ch + "H", buffer, offsets["shnum"], 0)
    struct.pack_into(endian_ch + "H", buffer, offsets["shstrndx"], 0)
    return bytes(buffer)


def patch_shstrndx(data, value, elf_class=2, endian="little"):
    endian_ch = "<" if endian == "little" else ">"
    offsets = _ehdr_field_offsets(elf_class)
    buffer = bytearray(data)
    struct.pack_into(endian_ch + "H", buffer, offsets["shstrndx"], value)
    return bytes(buffer)


def patch_section_field(
    data, section_index, field, value, elf_class=2, endian="little"
):
    endian_ch = "<" if endian == "little" else ">"
    offsets = _ehdr_field_offsets(elf_class)
    shoff_fmt = endian_ch + ("I" if elf_class == 1 else "Q")
    shoff = struct.unpack_from(shoff_fmt, data, offsets["shoff"])[0]
    shentsize = struct.unpack_from(
        endian_ch + "H", data, offsets["shentsize"]
    )[0]
    if elf_class == 1:
        field_info = {"sh_name": (0, "I"), "sh_offset": (16, "I"), "sh_size": (20, "I")}
    else:
        field_info = {
            "sh_name": (0, "I"),
            "sh_offset": (24, "Q"),
            "sh_size": (32, "Q"),
        }
    relative, fmt = field_info[field]
    position = shoff + section_index * shentsize + relative
    buffer = bytearray(data)
    struct.pack_into(endian_ch + fmt, buffer, position, value)
    return bytes(buffer)


class ElfFootprintTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.dir_path = Path(self.temp_dir.name)

    def tearDown(self):
        self.temp_dir.cleanup()

    def write(self, name, data):
        path = self.dir_path / name
        path.write_bytes(data)
        return path

    def run_main(self, argv):
        stdout = io.StringIO()
        stderr = io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = main(argv)
        return code, stdout.getvalue(), stderr.getvalue()

    def section_by_name(self, result, name):
        matches = [s for s in result["sections"] if s["name"] == name]
        self.assertEqual(len(matches), 1, f"missing or duplicate section {name}")
        return matches[0]

    def test_valid_elf32_artifact(self):
        data = build_elf(elf_class=1, endian="little", machine=40, entry=0x8000)
        path = self.write("arm32.elf", data)
        result = analyze_artifact(path)

        self.assertEqual(result["architecture"], "arm32")
        self.assertEqual(result["elf_class"], 1)
        self.assertEqual(result["elf_class_name"], "ELF32")
        self.assertEqual(result["byte_order"], "little")
        self.assertEqual(result["machine"], 40)
        self.assertEqual(result["entry_point"], 0x8000)
        self.assertEqual(result["file_size_bytes"], len(data))
        self.assertEqual(result["sha256"], hashlib.sha256(data).hexdigest())
        self.assertTrue(result["section_info_present"])
        self.section_by_name(result, ".text")
        self.section_by_name(result, ".bss")

    def test_valid_elf64_artifact(self):
        data = build_elf(elf_class=2, endian="little", machine=62, entry=0x401234)
        path = self.write("x86_64.elf", data)
        result = analyze_artifact(path)

        self.assertEqual(result["architecture"], "x86_64")
        self.assertEqual(result["elf_class"], 2)
        self.assertEqual(result["elf_class_name"], "ELF64")
        self.assertEqual(result["byte_order"], "little")
        self.assertEqual(result["entry_point"], 0x401234)
        self.assertEqual(result["file_size_bytes"], len(data))
        self.assertEqual(result["sha256"], hashlib.sha256(data).hexdigest())
        self.assertEqual(result["metrics"]["text_bytes"], 32)

    def test_supported_byte_orderings(self):
        for elf_class, machine in ((1, 40), (2, 62)):
            for endian in ("little", "big"):
                with self.subTest(elf_class=elf_class, endian=endian):
                    data = build_elf(
                        elf_class=elf_class,
                        endian=endian,
                        machine=machine,
                    )
                    path = self.write(f"order-{elf_class}-{endian}.elf", data)
                    result = analyze_artifact(path)
                    self.assertEqual(result["byte_order"], endian)
                    self.assertEqual(result["metrics"]["text_bytes"], 32)
                    self.assertEqual(result["metrics"]["load_segment_file_bytes_raw"], 42)
                    self.section_by_name(result, ".rodata")

    def test_architecture_identification(self):
        cases = [
            (1, 40, "arm32"),
            (2, 183, "arm64"),
            (2, 62, "x86_64"),
            (1, 243, "riscv32"),
            (2, 243, "riscv64"),
        ]
        for elf_class, machine, expected in cases:
            with self.subTest(elf_class=elf_class, machine=machine):
                data = build_elf(
                    elf_class=elf_class,
                    machine=machine,
                    endian="big" if elf_class == 1 else "little",
                )
                result = analyze_artifact(self.write("arch.elf", data))
                self.assertEqual(result["architecture"], expected)
                self.assertEqual(result["elf_class"], elf_class)
                self.assertEqual(result["machine"], machine)

        for elf_class, machine in ((1, 62), (2, 40), (1, 183), (2, 3)):
            with self.subTest(invalid=(elf_class, machine)):
                data = build_elf(elf_class=elf_class, machine=machine)
                path = self.write("bad-arch.elf", data)
                with self.assertRaisesRegex(FootprintError, "Unsupported"):
                    analyze_artifact(path)

    def test_section_classification_and_nobits_handling(self):
        data = build_elf()
        path = self.write("sections.elf", data)
        result = analyze_artifact(path)

        text = self.section_by_name(result, ".text")
        self.assertEqual(text["type_name"], "SHT_PROGBITS")
        self.assertTrue(text["alloc"])
        self.assertTrue(text["executable"])
        self.assertFalse(text["nobits"])
        self.assertEqual(text["size"], 32)
        self.assertEqual(text["file_bytes"], 32)
        self.assertEqual(text["memory_bytes"], 32)

        rodata = self.section_by_name(result, ".rodata")
        self.assertTrue(rodata["alloc"])
        self.assertFalse(rodata["executable"])
        self.assertEqual(rodata["file_bytes"], 6)
        self.assertEqual(rodata["memory_bytes"], 6)

        data_section = self.section_by_name(result, ".data")
        self.assertTrue(data_section["writable"])
        self.assertEqual(data_section["file_bytes"], 4)
        self.assertEqual(data_section["memory_bytes"], 4)

        bss = self.section_by_name(result, ".bss")
        self.assertTrue(bss["nobits"])
        self.assertEqual(bss["type_name"], "SHT_NOBITS")
        self.assertTrue(bss["alloc"])
        self.assertEqual(bss["size"], 64)
        self.assertEqual(bss["file_bytes"], 0)
        self.assertEqual(bss["memory_bytes"], 64)

        debug = self.section_by_name(result, ".debug_info")
        self.assertFalse(debug["alloc"])
        self.assertTrue(debug["debug"])
        self.assertEqual(debug["file_bytes"], 20)
        self.assertEqual(debug["memory_bytes"], 0)
        self.assertEqual(debug["size"], 20)

        metrics = result["metrics"]
        self.assertEqual(metrics["text_bytes"], 32)
        self.assertEqual(metrics["rodata_bytes"], 6)
        self.assertEqual(metrics["data_bytes"], 4)
        self.assertEqual(metrics["bss_bytes"], 64)
        self.assertEqual(metrics["debug_section_file_bytes"], 20)
        self.assertEqual(metrics["debug_section_memory_bytes"], 0)
        # File-backed allocatable bytes exclude SHT_NOBITS .bss.
        self.assertEqual(metrics["alloc_section_file_bytes"], 32 + 6 + 4)
        self.assertEqual(metrics["alloc_section_memory_bytes"], 32 + 6 + 4 + 64)
        self.assertEqual(metrics["executable_code_file_bytes"], 32)
        self.assertEqual(metrics["executable_code_memory_bytes"], 32)
        self.assertEqual(result["file_size_bytes"], len(data))

    def test_loadable_segment_accounting_and_overlap_labeling(self):
        data = build_elf()
        result = analyze_artifact(self.write("segments.elf", data))

        self.assertEqual(len(result["load_segments"]), 3)
        self.assertFalse(result["overlapping_load_segments"])
        self.assertEqual(result["metrics"]["load_segment_file_bytes_raw"], 32 + 6 + 4)
        self.assertEqual(
            result["metrics"]["load_segment_memory_bytes_raw"], 32 + 6 + 4 + 64
        )
        self.assertIn("raw sums", result["load_segment_sum_note"])
        self.assertIn("not runtime RAM usage", result["measurement_scope"])

        overlap_data = build_elf(
            segments=[
                {"section": ".text", "vaddr": 0x400000, "flags": 5},
                {"section": ".text", "vaddr": 0x400010, "flags": 5},
                {"type": PT_NOTE, "offset": 0, "filesz": 0, "memsz": 0},
            ]
        )
        overlap = analyze_artifact(self.write("overlap.elf", overlap_data))
        self.assertTrue(overlap["overlapping_load_segments"])
        self.assertEqual(len(overlap["load_segments"]), 2)
        # Raw sums double count the overlap; they are not unique mapped bytes.
        self.assertEqual(overlap["metrics"]["load_segment_file_bytes_raw"], 64)
        self.assertEqual(overlap["metrics"]["load_segment_memory_bytes_raw"], 64)
        self.assertTrue(any("overlap" in w for w in overlap["warnings"]))

    def test_missing_or_stripped_section_information(self):
        data = build_elf()
        stripped = strip_section_headers(data, elf_class=2, endian="little")
        result = analyze_artifact(self.write("stripped.elf", stripped))

        self.assertFalse(result["section_info_present"])
        self.assertEqual(result["section_count"], 0)
        self.assertEqual(result["sections"], [])
        for key in (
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
        ):
            self.assertEqual(result["metrics"][key], 0, key)
        # Program header measurement still works without section headers.
        self.assertEqual(result["metrics"]["load_segment_file_bytes_raw"], 42)
        self.assertEqual(result["metrics"]["load_segment_memory_bytes_raw"], 106)
        self.assertTrue(
            any("section header table is absent" in w for w in result["warnings"])
        )

        unnamed_data = build_elf(add_shstrtab=False)
        unnamed = analyze_artifact(self.write("unnamed.elf", unnamed_data))
        self.assertTrue(unnamed["section_info_present"])
        self.assertTrue(unnamed["sections"])
        self.assertTrue(
            all(name.startswith("<unnamed-") for name in (
                section["name"] for section in unnamed["sections"]
            ))
        )
        self.assertTrue(
            any("section name string table is absent" in w for w in unnamed["warnings"])
        )
        self.assertEqual(unnamed["metrics"]["alloc_section_file_bytes"], 42)

    def test_binary_growth_and_reduction_comparison(self):
        baseline_sections = default_sections()
        baseline = self.write("baseline.elf", build_elf(sections=baseline_sections))

        candidate_sections = [
            {
                "name": ".text",
                "type": SHT_PROGBITS,
                "flags": SHF_ALLOC | SHF_EXECINSTR,
                "data": b"\x90" * 64,
                "align": 16,
            },
            {
                "name": ".rodata",
                "type": SHT_PROGBITS,
                "flags": SHF_ALLOC,
                "data": b"hello\x00",
                "align": 8,
            },
            {
                "name": ".data",
                "type": SHT_PROGBITS,
                "flags": SHF_ALLOC | SHF_WRITE,
                "data": b"\x01\x02",
                "align": 8,
            },
            {
                "name": ".bss",
                "type": SHT_NOBITS,
                "flags": SHF_ALLOC | SHF_WRITE,
                "size": 64,
                "align": 8,
            },
            {
                "name": ".extra",
                "type": SHT_PROGBITS,
                "flags": SHF_ALLOC,
                "data": b"x" * 12,
                "align": 1,
            },
        ]
        candidate = self.write("candidate.elf", build_elf(sections=candidate_sections))

        result = compare_artifacts(baseline, candidate)
        self.assertTrue(result["equivalent_comparison"])

        text = result["metrics"]["text_bytes"]
        self.assertEqual(text["baseline"], 32)
        self.assertEqual(text["candidate"], 64)
        self.assertEqual(text["delta_bytes"], 32)
        self.assertEqual(text["delta_percent"], 100.0)

        data_metric = result["metrics"]["data_bytes"]
        self.assertEqual(data_metric["delta_bytes"], -2)
        self.assertEqual(data_metric["delta_percent"], -50.0)

        self.assertEqual(
            [entry["name"] for entry in result["added_sections"]], [".extra"]
        )
        self.assertEqual(
            [entry["name"] for entry in result["removed_sections"]], [".debug_info"]
        )
        self.assertIsNone(result["added_sections"][0]["delta_percent"])

        growth = result["largest_section_growth"]
        self.assertIsNotNone(growth)
        self.assertEqual(growth["name"], ".text")
        self.assertEqual(growth["delta_bytes"], 32)

        reductions = result["largest_section_reductions"]
        self.assertTrue(reductions)
        self.assertEqual(reductions[0]["name"], ".debug_info")
        self.assertEqual(reductions[0]["delta_bytes"], -20)

    def test_zero_size_baseline_metric_handling(self):
        baseline_sections = [
            {
                "name": ".text",
                "type": SHT_PROGBITS,
                "flags": SHF_ALLOC | SHF_EXECINSTR,
                "data": b"\x90" * 16,
                "align": 16,
            }
        ]
        text_segments = [
            {"section": ".text", "vaddr": 0x400000, "flags": 5}
        ]
        baseline = self.write(
            "zero-base.elf",
            build_elf(sections=baseline_sections, segments=text_segments),
        )
        candidate_sections = baseline_sections + [
            {
                "name": ".bss",
                "type": SHT_NOBITS,
                "flags": SHF_ALLOC | SHF_WRITE,
                "size": 64,
                "align": 8,
            }
        ]
        candidate = self.write(
            "zero-cand.elf",
            build_elf(sections=candidate_sections, segments=text_segments),
        )

        result = compare_artifacts(baseline, candidate)
        bss = result["metrics"]["bss_bytes"]
        self.assertEqual(bss["baseline"], 0)
        self.assertEqual(bss["candidate"], 64)
        self.assertEqual(bss["delta_bytes"], 64)
        self.assertIsNone(bss["delta_percent"])
        self.assertTrue(bss["baseline_zero"])

        added_bss = [e for e in result["added_sections"] if e["name"] == ".bss"][0]
        self.assertEqual(added_bss["baseline_bytes"], 0)
        self.assertEqual(added_bss["candidate_bytes"], 64)
        self.assertIsNone(added_bss["delta_percent"])

        code, stdout, _stderr = self.run_main(
            ["compare", str(baseline), str(candidate), "--json"]
        )
        self.assertEqual(code, 0)
        parsed = json.loads(stdout)
        self.assertIsNone(parsed["metrics"]["bss_bytes"]["delta_percent"])

    def test_architecture_and_class_mismatch_warnings(self):
        x86 = self.write("x86.elf", build_elf(elf_class=2, machine=62))
        arm64 = self.write("arm64.elf", build_elf(elf_class=2, machine=183))
        arm32 = self.write("arm32.elf", build_elf(elf_class=1, machine=40))

        arch_result = compare_artifacts(x86, arm64)
        self.assertFalse(arch_result["architecture_match"])
        self.assertTrue(arch_result["elf_class_match"])
        self.assertFalse(arch_result["equivalent_comparison"])
        self.assertEqual(
            arch_result["comparison_scope"],
            "descriptive_only_not_equivalent_benchmark",
        )
        arch_warnings = "\n".join(arch_result["warnings"])
        self.assertIn("architecture mismatch", arch_warnings)
        self.assertIn("not an equivalent optimization benchmark", arch_warnings)

        class_result = compare_artifacts(x86, arm32)
        self.assertFalse(class_result["architecture_match"])
        self.assertFalse(class_result["elf_class_match"])
        self.assertFalse(class_result["equivalent_comparison"])
        class_warnings = "\n".join(class_result["warnings"])
        self.assertIn("architecture mismatch", class_warnings)
        self.assertIn("ELF class mismatch", class_warnings)

        code, stdout, _stderr = self.run_main(
            ["compare", str(x86), str(arm64), "--json"]
        )
        self.assertEqual(code, 0)
        parsed = json.loads(stdout)
        self.assertFalse(parsed["equivalent_comparison"])
        self.assertEqual(
            parsed["comparison_scope"],
            "descriptive_only_not_equivalent_benchmark",
        )

    def test_missing_file(self):
        missing = self.dir_path / "does-not-exist.elf"
        with self.assertRaisesRegex(FootprintError, "File not found"):
            analyze_artifact(missing)

        code, stdout, stderr = self.run_main(["analyze", str(missing)])
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("error:", stderr)
        self.assertIn("File not found", stderr)
        self.assertNotIn("Traceback", stderr)

    def test_invalid_elf_magic(self):
        bad = self.write("bad-magic.elf", b"NOT_ELF" + b"\x00" * 120)
        with self.assertRaisesRegex(FootprintError, "magic"):
            analyze_artifact(bad)

        code, stdout, stderr = self.run_main(["analyze", str(bad)])
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("magic", stderr)
        self.assertNotIn("Traceback", stderr)

    def test_truncated_elf(self):
        data = build_elf()
        header_truncated = self.write("trunc-header.elf", data[:40])
        with self.assertRaises(FootprintError):
            analyze_artifact(header_truncated)

        body_truncated = self.write("trunc-body.elf", data[:-10])
        with self.assertRaises(FootprintError):
            analyze_artifact(body_truncated)

        code, _stdout, stderr = self.run_main(
            ["analyze", str(body_truncated)]
        )
        self.assertEqual(code, 2)
        self.assertIn("error:", stderr)
        self.assertNotIn("Traceback", stderr)

    def test_invalid_section_and_segment_offsets(self):
        data = build_elf()

        bad_section_offset = patch_section_field(
            data, 1, "sh_offset", len(data) + 1000
        )
        with self.assertRaisesRegex(FootprintError, "offset"):
            analyze_artifact(self.write("bad-sec-offset.elf", bad_section_offset))

        bad_section_size = patch_section_field(
            data, 1, "sh_size", len(data) + 1000
        )
        with self.assertRaisesRegex(FootprintError, "exceeds file size"):
            analyze_artifact(self.write("bad-sec-size.elf", bad_section_size))

        bad_name_offset = patch_section_field(data, 1, "sh_name", 100000)
        with self.assertRaisesRegex(FootprintError, "name offset"):
            analyze_artifact(self.write("bad-sec-name.elf", bad_name_offset))

        bad_shstrndx = patch_shstrndx(data, 999)
        with self.assertRaisesRegex(FootprintError, "name table index"):
            analyze_artifact(self.write("bad-shstrndx.elf", bad_shstrndx))

        bad_segment_offset = build_elf(
            segments=[
                {
                    "type": PT_LOAD,
                    "offset": len(data) + 1000,
                    "filesz": 16,
                    "memsz": 16,
                    "vaddr": 0x400000,
                }
            ]
        )
        with self.assertRaisesRegex(FootprintError, "offset"):
            analyze_artifact(self.write("bad-seg-offset.elf", bad_segment_offset))

        bad_segment_size = build_elf(
            segments=[
                {
                    "type": PT_LOAD,
                    "offset": 0,
                    "filesz": len(data) + 1000,
                    "memsz": len(data) + 1000,
                    "vaddr": 0x400000,
                }
            ]
        )
        with self.assertRaisesRegex(FootprintError, "exceeds file size"):
            analyze_artifact(self.write("bad-seg-size.elf", bad_segment_size))

        bad_segment_memsz = build_elf(
            segments=[
                {
                    "type": PT_LOAD,
                    "offset": 0,
                    "filesz": 16,
                    "memsz": 8,
                    "vaddr": 0x400000,
                }
            ]
        )
        with self.assertRaisesRegex(FootprintError, "smaller than file size"):
            analyze_artifact(self.write("bad-seg-memsz.elf", bad_segment_memsz))

    def test_regression_threshold_behavior(self):
        baseline = self.write("threshold-base.elf", build_elf())
        grown_code = self.write(
            "threshold-code.elf",
            build_elf(
                sections=[
                    {
                        "name": ".text",
                        "type": SHT_PROGBITS,
                        "flags": SHF_ALLOC | SHF_EXECINSTR,
                        "data": b"\x90" * 64,
                        "align": 16,
                    },
                    *default_sections()[1:],
                ]
            ),
        )
        grown_load = self.write(
            "threshold-load.elf",
            build_elf(
                segments=[
                    {"section": ".text", "vaddr": 0x400000, "flags": 5},
                    {"section": ".rodata", "vaddr": 0x401000, "flags": 4},
                    {
                        "section": ".data",
                        "vaddr": 0x402000,
                        "flags": 6,
                        "memsz_extra": 100,
                    },
                ]
            ),
        )
        shrunk_code = self.write(
            "threshold-shrunk.elf",
            build_elf(
                sections=[
                    {
                        "name": ".text",
                        "type": SHT_PROGBITS,
                        "flags": SHF_ALLOC | SHF_EXECINSTR,
                        "data": b"\x90" * 16,
                        "align": 16,
                    },
                    *default_sections()[1:],
                ]
            ),
        )

        # Code grew by 32 bytes. A limit of 32 is satisfied; 31 is exceeded.
        code, stdout, _stderr = self.run_main(
            [
                "compare",
                str(baseline),
                str(grown_code),
                "--json",
                "--max-code-growth",
                "32",
            ]
        )
        self.assertEqual(code, 0)
        self.assertFalse(json.loads(stdout)["thresholds"]["exceeded"])

        code, stdout, _stderr = self.run_main(
            [
                "compare",
                str(baseline),
                str(grown_code),
                "--json",
                "--max-code-growth",
                "31",
            ]
        )
        self.assertEqual(code, 1)
        parsed = json.loads(stdout)
        self.assertTrue(parsed["thresholds"]["executable_code_exceeded"])
        self.assertTrue(parsed["thresholds"]["exceeded"])
        self.assertEqual(parsed["thresholds"]["executable_code_growth_bytes"], 32)

        # Load memory grew by 36 bytes through p_memsz only.
        code, stdout, _stderr = self.run_main(
            [
                "compare",
                str(baseline),
                str(grown_load),
                "--json",
                "--max-load-memory-growth",
                "35",
            ]
        )
        self.assertEqual(code, 1)
        parsed = json.loads(stdout)
        self.assertEqual(parsed["thresholds"]["executable_code_growth_bytes"], 0)
        self.assertEqual(parsed["thresholds"]["load_memory_growth_bytes"], 36)
        self.assertTrue(parsed["thresholds"]["load_memory_exceeded"])

        code, stdout, _stderr = self.run_main(
            [
                "compare",
                str(baseline),
                str(grown_load),
                "--max-load-memory-growth",
                "36",
            ]
        )
        self.assertEqual(code, 0)
        self.assertIn("observed growth=36 bytes, OK", stdout)

        # Reductions never exceed a non-negative growth limit.
        code, stdout, _stderr = self.run_main(
            [
                "compare",
                str(baseline),
                str(shrunk_code),
                "--json",
                "--max-code-growth",
                "0",
                "--max-load-memory-growth",
                "0",
            ]
        )
        self.assertEqual(code, 0)
        parsed = json.loads(stdout)
        self.assertLess(
            parsed["thresholds"]["executable_code_growth_bytes"], 0
        )
        self.assertFalse(parsed["thresholds"]["exceeded"])

    def test_deterministic_json_output(self):
        baseline = self.write("det-base.elf", build_elf())
        candidate_data = build_elf(
            sections=[
                {
                    "name": ".text",
                    "type": SHT_PROGBITS,
                    "flags": SHF_ALLOC | SHF_EXECINSTR,
                    "data": b"\x90" * 48,
                    "align": 16,
                },
                *default_sections()[1:],
            ]
        )
        candidate = self.write("det-cand.elf", candidate_data)

        first_analyze = self.run_main(["analyze", str(baseline), "--json"])
        second_analyze = self.run_main(["analyze", str(baseline), "--json"])
        self.assertEqual(first_analyze[0], 0)
        self.assertEqual(second_analyze[0], 0)
        self.assertEqual(first_analyze[1], second_analyze[1])
        parsed = json.loads(first_analyze[1])
        self.assertEqual(parsed["architecture"], "x86_64")
        self.assertNotIn("timestamp", parsed)

        first_compare = self.run_main(
            ["compare", str(baseline), str(candidate), "--json"]
        )
        second_compare = self.run_main(
            ["compare", str(baseline), str(candidate), "--json"]
        )
        self.assertEqual(first_compare[0], 0)
        self.assertEqual(second_compare[0], 0)
        self.assertEqual(first_compare[1], second_compare[1])
        parsed_compare = json.loads(first_compare[1])
        self.assertEqual(parsed_compare["metrics"]["text_bytes"]["delta_bytes"], 16)
        self.assertIn("section_deltas", parsed_compare)

    def test_cli_subprocess_and_help(self):
        path = self.write("cli.elf", build_elf())
        analyze = subprocess.run(
            [sys.executable, str(SCRIPT), "analyze", str(path), "--json"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(analyze.returncode, 0, analyze.stderr)
        parsed = json.loads(analyze.stdout)
        self.assertEqual(parsed["mode"], "analyze")
        self.assertEqual(parsed["architecture"], "x86_64")

        help_result = subprocess.run(
            [sys.executable, str(SCRIPT), "--help"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(help_result.returncode, 0, help_result.stderr)
        self.assertIn("analyze", help_result.stdout)
        self.assertIn("compare", help_result.stdout)
        self.assertIn("Exit codes: 0", help_result.stdout)

        compare_help = subprocess.run(
            [sys.executable, str(SCRIPT), "compare", "--help"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(compare_help.returncode, 0, compare_help.stderr)
        self.assertIn("--max-code-growth", compare_help.stdout)
        self.assertIn("--max-load-memory-growth", compare_help.stdout)

        compare_result = subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "compare",
                str(path),
                str(path),
                "--json",
            ],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(compare_result.returncode, 0, compare_result.stderr)
        self.assertTrue(json.loads(compare_result.stdout)["equivalent_comparison"])

    def test_human_readable_output(self):
        path = self.write("human.elf", build_elf())
        code, stdout, stderr = self.run_main(["analyze", str(path)])
        self.assertEqual(code, 0, stderr)
        self.assertIn("Architecture: x86_64", stdout)
        self.assertIn("File size:", stdout)
        self.assertIn("SHA-256:", stdout)
        self.assertIn(".bss", stdout)
        self.assertIn("not runtime RAM usage", stdout)
        self.assertIn("raw sum", stdout)

        code, stdout, stderr = self.run_main(
            ["compare", str(path), str(path)]
        )
        self.assertEqual(code, 0, stderr)
        self.assertIn("ELF Footprint Comparison", stdout)
        self.assertIn("equivalent_same_architecture", stdout)
        self.assertIn("not configured", stdout)


if __name__ == "__main__":
    unittest.main()
