import io
import json
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench.archive_footprint as af  # noqa: E402


def _make_elf_obj(
    *,
    text_size: int = 0,
    rodata_size: int = 0,
    data_size: int = 0,
    bss_size: int = 0,
    debug_size: int = 0,
    include_sections: bool = True,
) -> bytes:
    e_ident = bytearray(16)
    e_ident[0:4] = af.ELF_MAGIC
    e_ident[4] = af.ELFCLASS64
    e_ident[5] = af.ELFDATA2LSB
    e_ident[6] = 1

    if not include_sections:
        return bytes(e_ident) + struct.pack("<HHIQQQIHHHHHH", 1, 62, 1, 0, 0, 0, 0, 64, 56, 0, 64, 0, 0)

    shstr = bytearray(b"\x00")
    sections = [(0, 0, 0, 0, 0)]  # SHT_NULL

    def add_sec(name: str, stype: int, sflags: int, size: int) -> None:
        if size <= 0:
            return
        idx = len(shstr)
        shstr.extend(name.encode("ascii") + b"\x00")
        sections.append((idx, stype, sflags, 0, size))

    add_sec(".text", 1, af.SHF_ALLOC | af.SHF_EXECINSTR, text_size)
    add_sec(".rodata", 1, af.SHF_ALLOC, rodata_size)
    add_sec(".data", 1, af.SHF_ALLOC | af.SHF_WRITE, data_size)
    add_sec(".bss", af.SHT_NOBITS, af.SHF_ALLOC | af.SHF_WRITE, bss_size)
    add_sec(".debug_info", 1, 0, debug_size)

    shstr_idx_name = len(shstr)
    shstr.extend(b".shstrtab\x00")
    shstr_data_off = 64
    shstr_sh_index = len(sections)
    sections.append((shstr_idx_name, 3, 0, shstr_data_off, len(shstr)))

    payload_len = text_size + rodata_size + data_size + debug_size
    shoff = 64 + len(shstr) + payload_len
    hdr = bytes(e_ident) + struct.pack(
        "<HHIQQQIHHHHHH",
        1, 62, 1, 0, 0, shoff, 0, 64, 56, 0, 64, len(sections), shstr_sh_index,
    )
    shdrs = b"".join(
        struct.pack("<IIQQQQIIQQ", n_idx, st, fl, 0, off, sz, 0, 0, 1, 0)
        for n_idx, st, fl, off, sz in sections
    )
    return hdr + bytes(shstr) + (b"\x00" * payload_len) + shdrs


def _make_ar(members: list[tuple[str, bytes]]) -> bytes:
    out = bytearray(af.AR_MAGIC)
    for name, body in members:
        hdr = f"{name + '/':<16}{'0':<12}{'0':<6}{'0':<6}{'100644':<8}{len(body):<10}`\n".encode("ascii")
        out.extend(hdr)
        out.extend(body)
        if len(body) % 2:
            out.append(ord("\n"))
    return bytes(out)


class ArchiveFootprintTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = af.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_valid_multiple_duplicate_members_and_debug_overhead(self) -> None:
        m1 = _make_elf_obj(text_size=120, rodata_size=32, data_size=16, bss_size=64, debug_size=200)
        m2 = _make_elf_obj(text_size=40, debug_size=50)
        ar = self.tmp / "libtest.a"
        ar.write_bytes(_make_ar([("foo.o", m1), ("foo.o", m2)]))

        rc, out, _ = self._run(["analyze", str(ar), "--format", "json"])
        self.assertEqual(rc, 0)
        data = json.loads(out)
        self.assertEqual(data["archive"]["member_count"], 2)
        self.assertEqual(data["archive"]["duplicate_member_names"], ["foo.o"])
        self.assertEqual(data["totals"]["text_bytes"], 160)
        self.assertEqual(data["totals"]["rodata_bytes"], 32)
        self.assertEqual(data["totals"]["data_bytes"], 16)
        self.assertEqual(data["totals"]["bss_bytes"], 64)
        self.assertEqual(data["totals"]["debug_bytes"], 250)
        self.assertEqual([m["identity"] for m in data["members"]], ["foo.o", "foo.o#2"])

    def test_compare_added_removed_growth_reduction_and_thresholds(self) -> None:
        base = self.tmp / "base.a"
        cand = self.tmp / "cand.a"
        base.write_bytes(_make_ar([
            ("a.o", _make_elf_obj(text_size=100, debug_size=20)),
            ("removed.o", _make_elf_obj(text_size=50)),
        ]))
        cand.write_bytes(_make_ar([
            ("a.o", _make_elf_obj(text_size=200, debug_size=80)),
            ("added.o", _make_elf_obj(text_size=90)),
        ]))

        rc, out, _ = self._run(["compare", str(base), str(cand), "--max-growth-bytes", "10", "--format", "json"])
        self.assertEqual(rc, 1)
        diff = json.loads(out)
        self.assertEqual(diff["added_members"], ["added.o"])
        self.assertEqual(diff["removed_members"], ["removed.o"])
        self.assertEqual(diff["section_deltas"]["text_bytes"], 140)
        self.assertEqual(diff["section_deltas"]["debug_bytes"], 60)
        self.assertEqual(diff["threshold_violations"][0]["kind"], "max_growth_bytes")

    def test_missing_section_metadata_handled_explicitly(self) -> None:
        ar = self.tmp / "nosec.a"
        ar.write_bytes(_make_ar([("raw.o", _make_elf_obj(include_sections=False))]))
        rc, out, _ = self._run(["analyze", str(ar), "--format", "json"])
        self.assertEqual(rc, 0)
        data = json.loads(out)
        self.assertFalse(data["members"][0]["section_metadata_available"])
        self.assertIsNone(data["members"][0]["text_bytes"])
        self.assertTrue(any("lacks ELF section metadata" in w for w in data["warnings"]))

    def test_invalid_thin_archive_and_missing_tool_return_2(self) -> None:
        bad = self.tmp / "bad.a"
        bad.write_bytes(b"NOT_AN_ARCHIVE")
        rc_b, _, _ = self._run(["analyze", str(bad)])
        self.assertEqual(rc_b, 2)

        thin = self.tmp / "thin.a"
        thin.write_bytes(af.THIN_AR_MAGIC + b"foo.o/")
        rc_t, _, err_t = self._run(["analyze", str(thin)])
        self.assertEqual(rc_t, 2)
        self.assertIn("thin archive", err_t)

        ok = self.tmp / "ok.a"
        ok.write_bytes(_make_ar([("a.o", _make_elf_obj(text_size=10))]))
        rc_tool, _, _ = self._run(["analyze", str(ok), "--readelf", "nonexistent-readelf-bin"])
        self.assertEqual(rc_tool, 2)

    def test_deterministic_output(self) -> None:
        ar = self.tmp / "det.a"
        ar.write_bytes(_make_ar([("b.o", _make_elf_obj(text_size=20)), ("a.o", _make_elf_obj(text_size=10))]))
        rc1, out1, _ = self._run(["analyze", str(ar), "--format", "json"])
        rc2, out2, _ = self._run(["analyze", str(ar), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(out1, out2)


if __name__ == "__main__":
    unittest.main()
