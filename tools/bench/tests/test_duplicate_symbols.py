import io
import json
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench.duplicate_symbols as ds  # noqa: E402
import bench.symbol_dependencies as sd  # noqa: E402


def _make_elf(e_type: int = sd.ET_REL, has_symtab: bool = True) -> bytes:
    e_ident = bytearray(16)
    e_ident[0:4] = sd.ELF_MAGIC
    e_ident[4] = sd.ELFCLASS64
    e_ident[5] = sd.ELFDATA2LSB
    e_ident[6] = 1
    sh_types = [0, sd.SHT_SYMTAB] if has_symtab else [0]
    hdr = bytes(e_ident) + struct.pack(
        "<HHIQQQIHHHHHH",
        e_type, sd.EM_X86_64, 1, 0, 0, 64, 0, 64, 56, 0, 64, len(sh_types), 0,
    )
    shdrs = b"".join(struct.pack("<IIQQQQIIQQ", 0, st, 0, 0, 0, 0, 0, 0, 0, 0) for st in sh_types)
    return hdr + shdrs


def _make_ar(members: dict[str, bytes]) -> bytes:
    out = bytearray(sd.AR_MAGIC)
    for name, body in members.items():
        hdr = f"{name + '/':<16}{'0':<12}{'0':<6}{'0':<6}{'100644':<8}{len(body):<10}`\n".encode("ascii")
        out.extend(hdr)
        out.extend(body)
        if len(body) % 2:
            out.append(ord("\n"))
    return bytes(out)


class DuplicateSymbolsTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = ds.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_strong_weak_local_common_undefined_and_policy(self) -> None:
        o1 = self.tmp / "a.o"
        o2 = self.tmp / "b.o"
        o1.write_bytes(_make_elf())
        o2.write_bytes(_make_elf())

        nm1 = (
            "00000000 00000010 T dup_strong\n"
            "00000000 00000010 T override_me\n"
            "00000000 00000008 W weak_pair\n"
            "00000000 00000004 t helper_fn\n"
            "00000000 00000004 C g_common\n"
            "                 U ext_ref\n"
        )
        nm2 = (
            "00000000 00000020 T dup_strong\n"
            "00000000 00000010 W override_me\n"
            "00000000 00000008 W weak_pair\n"
            "00000000 00000004 t helper_fn\n"
            "                 U ext_ref\n"
        )
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=[nm1, nm2]):
            rc, out, _ = self._run([
                "analyze", str(o1), str(o2), "--fail-on-strong-conflict", "--format", "json"
            ])
        self.assertEqual(rc, 1)
        data = json.loads(out)
        s = data["summary"]
        self.assertEqual(s["demonstrated_strong_conflicts"], 1)
        self.assertEqual(s["strong_weak_overlaps"], 1)
        self.assertEqual(s["weak_overlaps"], 1)
        self.assertEqual(s["local_same_name"], 1)
        self.assertEqual(s["common_symbols"], 1)
        self.assertEqual(data["demonstrated_strong_conflicts"][0]["symbol"], "dup_strong")

        # Allowlist suppresses violation unless denied
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=[nm1, nm2]):
            rc_allow, _, _ = self._run([
                "analyze", str(o1), str(o2), "--allow", "dup_strong", "--fail-on-strong-conflict"
            ])
        self.assertEqual(rc_allow, 0)

        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=[nm1, nm2]):
            rc_deny, _, _ = self._run([
                "analyze", str(o1), str(o2),
                "--allow", "dup_strong", "--deny", "dup_*",
                "--fail-on-strong-conflict",
            ])
        self.assertEqual(rc_deny, 1)

    def test_archive_member_ownership_and_separate_namespaces(self) -> None:
        a1 = self.tmp / "liba.a"
        e1 = self.tmp / "svc1.elf"
        e2 = self.tmp / "svc2.elf"
        a1.write_bytes(_make_ar({"m1.o": b"\x7fELF", "m2.o": b"\x7fELF"}))
        e1.write_bytes(_make_elf(e_type=sd.ET_EXEC))
        e2.write_bytes(_make_elf(e_type=sd.ET_EXEC))

        nm_ar = "m1.o:\n0000 0010 T arch_sym\nm2.o:\n0000 0010 T arch_sym\n"
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", return_value=nm_ar):
            rc, out, _ = self._run(["analyze", str(a1), "--format", "json"])
        self.assertEqual(rc, 0)
        ar_data = json.loads(out)
        self.assertEqual(ar_data["summary"]["potential_archive_conflicts"], 1)
        self.assertEqual(ar_data["summary"]["demonstrated_strong_conflicts"], 0)

        # Separate namespaces must NOT conflict with each other
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=["0000 0010 T main\n", "0000 0010 T main\n"]):
            rc_ns, out_ns, _ = self._run([
                "analyze",
                "--namespace", f"svc1={e1}",
                "--namespace", f"svc2={e2}",
                "--fail-on-strong-conflict",
                "--format", "json",
            ])
        self.assertEqual(rc_ns, 0)
        self.assertEqual(json.loads(out_ns)["summary"]["demonstrated_strong_conflicts"], 0)

    def test_missing_symtab_tool_and_invalid_artifacts_return_2(self) -> None:
        stripped = self.tmp / "stripped.o"
        stripped.write_bytes(_make_elf(has_symtab=False))
        rc_s, _, _ = self._run(["analyze", str(stripped)])
        self.assertEqual(rc_s, 2)

        bad = self.tmp / "bad.o"
        bad.write_bytes(b"INVALID")
        rc_b, _, _ = self._run(["analyze", str(bad)])
        self.assertEqual(rc_b, 2)

        valid = self.tmp / "ok.o"
        valid.write_bytes(_make_elf())
        with mock.patch("shutil.which", return_value=None):
            rc_t, _, _ = self._run(["analyze", str(valid), "--nm", "no-such-nm"])
        self.assertEqual(rc_t, 2)

    def test_compare_and_deterministic_json(self) -> None:
        o1 = self.tmp / "a.o"
        o2 = self.tmp / "b.o"
        o1.write_bytes(_make_elf())
        o2.write_bytes(_make_elf())
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=["0000 0010 T x\n", "0000 0010 T x\n"]):
            rc1, out1, _ = self._run(["analyze", str(o1), str(o2), "--format", "json"])
        with mock.patch.object(ds, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(ds, "run_nm_with_sizes", side_effect=["0000 0010 T x\n", "0000 0010 T x\n"]):
            rc2, out2, _ = self._run(["analyze", str(o1), str(o2), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(out1, out2)

        base_json = self.tmp / "base.json"
        cand_json = self.tmp / "cand.json"
        base_json.write_text(json.dumps({
            "demonstrated_strong_conflicts": [],
            "potential_archive_conflicts": [],
            "strong_weak_overlaps": [],
            "weak_overlaps": [],
        }))
        cand_json.write_text(out1)
        rc_cmp, out_cmp, _ = self._run(["compare", str(base_json), str(cand_json), "--fail-on-new-conflict", "--format", "json"])
        self.assertEqual(rc_cmp, 1)
        self.assertEqual(json.loads(out_cmp)["summary"]["new_conflicts"], 1)


if __name__ == "__main__":
    unittest.main()
