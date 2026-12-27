import io
import json
import struct
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench.symbol_dependencies as sd  # noqa: E402


def _make_elf(
    *,
    elf_class: int = sd.ELFCLASS64,
    e_type: int = sd.ET_EXEC,
    e_machine: int = sd.EM_X86_64,
    has_symtab: bool = True,
    has_dynsym: bool = False,
    has_interp: bool = False,
    has_dynamic: bool = False,
) -> bytes:
    """Build a minimal synthetic ELF32/ELF64 image with program/section headers."""
    endian = "<"
    e_ident = bytearray(16)
    e_ident[0:4] = sd.ELF_MAGIC
    e_ident[4] = elf_class
    e_ident[5] = sd.ELFDATA2LSB
    e_ident[6] = 1

    ph_types = []
    if has_interp:
        ph_types.append(sd.PT_INTERP)
    if has_dynamic:
        ph_types.append(sd.PT_DYNAMIC)

    sh_types = [0]  # SHT_NULL
    if has_symtab:
        sh_types.append(sd.SHT_SYMTAB)
    if has_dynsym:
        sh_types.append(sd.SHT_DYNSYM)

    if elf_class == sd.ELFCLASS64:
        ehsize = 64
        phentsize = 56
        shentsize = 64
        phoff = ehsize if ph_types else 0
        shoff = ehsize + len(ph_types) * phentsize
        hdr = bytes(e_ident) + struct.pack(
            endian + "HHIQQQIHHHHHH",
            e_type, e_machine, 1, 0x400000, phoff, shoff, 0,
            ehsize, phentsize, len(ph_types), shentsize, len(sh_types), 0,
        )
        phdrs = b"".join(struct.pack(endian + "IIQQQQQQ", pt, 0, 0, 0, 0, 0, 0, 0) for pt in ph_types)
        shdrs = b"".join(struct.pack(endian + "IIQQQQIIQQ", 0, st, 0, 0, 0, 0, 0, 0, 0, 0) for st in sh_types)
    else:
        ehsize = 52
        phentsize = 32
        shentsize = 40
        phoff = ehsize if ph_types else 0
        shoff = ehsize + len(ph_types) * phentsize
        hdr = bytes(e_ident) + struct.pack(
            endian + "HHIIIIIHHHHHH",
            e_type, e_machine, 1, 0x10000, phoff, shoff, 0,
            ehsize, phentsize, len(ph_types), shentsize, len(sh_types), 0,
        )
        phdrs = b"".join(struct.pack(endian + "IIIIIIII", pt, 0, 0, 0, 0, 0, 0, 0) for pt in ph_types)
        shdrs = b"".join(struct.pack(endian + "IIIIIIIIII", 0, st, 0, 0, 0, 0, 0, 0, 0, 0) for st in sh_types)

    return hdr + phdrs + shdrs


def _make_ar(members: dict[str, bytes]) -> bytes:
    """Build a minimal Unix ar archive."""
    out = bytearray(sd.AR_MAGIC)
    for name, body in members.items():
        hdr = (
            f"{name + '/':<16}"
            f"{'0':<12}"
            f"{'0':<6}"
            f"{'0':<6}"
            f"{'100644':<8}"
            f"{len(body):<10}"
            "`\n"
        ).encode("ascii")
        out.extend(hdr)
        out.extend(body)
        if len(body) % 2:
            out.append(ord("\n"))
    return bytes(out)


class SymbolDependenciesTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _run_cli(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = sd.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_01_02_03_defined_strong_and_weak_undefined(self) -> None:
        nm_text = (
            "0000000000001000 T kernel_main\n"
            "0000000000002000 D g_boot_info\n"
            "                 U malloc\n"
            "                 w __deregister_frame_info\n"
        )
        entries, members = sd.parse_nm_output(nm_text)
        self.assertEqual(members, [])
        by_name = {e.name: e for e in entries}
        self.assertEqual(by_name["kernel_main"].kind, "defined")
        self.assertEqual(by_name["g_boot_info"].kind, "defined")
        self.assertEqual(by_name["malloc"].kind, "strong_undefined")
        self.assertEqual(by_name["__deregister_frame_info"].kind, "weak_undefined")

    def test_04_compiler_and_arm_eabi_classification(self) -> None:
        self.assertEqual(sd.classify_symbol("__udivdi3"), "compiler_arithmetic")
        self.assertEqual(sd.classify_symbol("__muldi3"), "compiler_arithmetic")
        self.assertEqual(sd.classify_symbol("__aeabi_uidiv"), "arm_eabi")
        self.assertEqual(sd.classify_symbol("__aeabi_memcpy"), "arm_eabi")

    def test_05_c_stdlib_and_memory_classification(self) -> None:
        self.assertEqual(sd.classify_symbol("printf"), "c_stdlib")
        self.assertEqual(sd.classify_symbol("strlen"), "c_stdlib")
        self.assertEqual(sd.classify_symbol("malloc"), "memory_allocation")
        self.assertEqual(sd.classify_symbol("free"), "memory_allocation")

    def test_06_atomic_classification(self) -> None:
        self.assertEqual(sd.classify_symbol("__atomic_load_8"), "atomic")
        self.assertEqual(sd.classify_symbol("__sync_fetch_and_add_4"), "atomic")

    def test_07_unknown_symbols_classification(self) -> None:
        self.assertEqual(sd.classify_symbol("custom_vendor_hook"), "unclassified_external")
        self.assertEqual(sd.classify_symbol("foo_bar_baz"), "unclassified_external")

    def test_08_static_archive_member_parsing(self) -> None:
        ar_path = self.tmp / "libsample.a"
        ar_path.write_bytes(_make_ar({"alpha.o": b"\x7fELF", "beta.o": b"\x7fELF"}))

        nm_out = (
            "alpha.o:\n"
            "00000000 T alpha_fn\n"
            "         U printf\n"
            "\n"
            "beta.o:\n"
            "00000000 T beta_fn\n"
            "         U __atomic_store_4\n"
        )
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_out):
            report = sd.analyze_artifact(ar_path, policy=sd.PolicyConfig())

        self.assertEqual(report["artifact"]["type"], "static_archive")
        self.assertEqual(report["artifact"]["archive_members"], ["alpha.o", "beta.o"])
        undef = {u["name"]: u for u in report["undefined_symbols"]}
        self.assertEqual(undef["printf"]["member"], "alpha.o")
        self.assertEqual(undef["__atomic_store_4"]["member"], "beta.o")

    def test_09_relocatable_object_not_blocked_by_strict_freestanding(self) -> None:
        obj = self.tmp / "sched.o"
        obj.write_bytes(_make_elf(e_type=sd.ET_REL, e_machine=sd.EM_RISCV, elf_class=sd.ELFCLASS32))
        nm_out = "         U hal_timer_read\n00000000 T sched_tick\n"
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_out):
            rc, stdout, _ = self._run_cli(["analyze", str(obj), "--strict-freestanding", "--format", "json"])
        self.assertEqual(rc, 0)
        data = json.loads(stdout)
        self.assertEqual(data["artifact"]["type"], "relocatable")
        self.assertEqual(data["artifact"]["architecture"], "riscv32")
        self.assertEqual(data["policy_violations"], [])
        self.assertTrue(any("strict_freestanding skipped" in n for n in data["limitations"]))

    def test_10_final_executable_strict_freestanding_policy(self) -> None:
        exe = self.tmp / "kernel.elf"
        exe.write_bytes(_make_elf(e_type=sd.ET_EXEC, e_machine=sd.EM_AARCH64, elf_class=sd.ELFCLASS64))
        nm_out = (
            "0000000000001000 T _start\n"
            "                 U unexpected_libc_call\n"
            "                 w optional_weak_hook\n"
        )
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_out):
            rc, stdout, _ = self._run_cli(["analyze", str(exe), "--strict-freestanding", "--format", "json"])
        self.assertEqual(rc, 1)
        data = json.loads(stdout)
        self.assertEqual(data["summary"]["policy_violation_count"], 1)
        self.assertEqual(data["policy_violations"][0]["symbol"], "unexpected_libc_call")

    def test_11_allow_and_deny_precedence(self) -> None:
        exe = self.tmp / "kernel.elf"
        exe.write_bytes(_make_elf(e_type=sd.ET_EXEC, e_machine=sd.EM_X86_64))
        nm_out = "                 U __aeabi_memcpy\n                 U printf\n"
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_out):
            rc, stdout, _ = self._run_cli([
                "analyze", str(exe),
                "--strict-freestanding",
                "--allow", "__aeabi_*",
                "--allow", "printf",
                "--deny", "printf",
                "--format", "json",
            ])
        self.assertEqual(rc, 1)
        data = json.loads(stdout)
        self.assertEqual([v["symbol"] for v in data["policy_violations"]], ["printf"])
        self.assertEqual(data["policy_violations"][0]["rule"], "printf")

    def test_12_compare_new_removed_strength_and_mismatch_warnings(self) -> None:
        base = self.tmp / "base.elf"
        cand = self.tmp / "cand.elf"
        base.write_bytes(_make_elf(e_type=sd.ET_EXEC, e_machine=sd.EM_X86_64))
        cand.write_bytes(_make_elf(e_type=sd.ET_EXEC, e_machine=sd.EM_AARCH64))

        base_nm = "                 U old_sym\n                 w shared_sym\n"
        cand_nm = "                 U new_sym\n                 U shared_sym\n"
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", side_effect=[base_nm, cand_nm]):
            rc, stdout, _ = self._run_cli([
                "compare", str(base), str(cand),
                "--fail-on-new-undefined",
                "--format", "json",
            ])
        self.assertEqual(rc, 1)
        diff = json.loads(stdout)
        self.assertEqual([s["name"] for s in diff["new_undefined"]], ["new_sym"])
        self.assertEqual([s["name"] for s in diff["removed_undefined"]], ["old_sym"])
        self.assertEqual(diff["strength_changes"][0]["from_kind"], "weak_undefined")
        self.assertEqual(diff["strength_changes"][0]["to_kind"], "strong_undefined")
        self.assertTrue(any("Architecture mismatch" in w for w in diff["warnings"]))

    def test_13_invalid_or_missing_artifacts(self) -> None:
        missing = self.tmp / "does_not_exist.elf"
        rc, _, err = self._run_cli(["analyze", str(missing)])
        self.assertEqual(rc, 2)
        self.assertIn("does not exist", err)

        bad = self.tmp / "bad.bin"
        bad.write_bytes(b"NOT_AN_ELF_FILE" * 10)
        rc, _, err = self._run_cli(["analyze", str(bad)])
        self.assertEqual(rc, 2)
        self.assertIn("Unsupported or invalid", err)

    def test_14_missing_inspection_tool(self) -> None:
        exe = self.tmp / "kernel.elf"
        exe.write_bytes(_make_elf())
        with mock.patch("shutil.which", return_value=None):
            rc, _, err = self._run_cli(["analyze", str(exe), "--nm", "nonexistent-nm-tool"])
        self.assertEqual(rc, 2)
        self.assertIn("not found", err)

    def test_15_inspection_tool_failure(self) -> None:
        exe = self.tmp / "kernel.elf"
        exe.write_bytes(_make_elf())
        fake_proc = subprocess.CompletedProcess(args=["nm"], returncode=1, stdout="", stderr="corrupt ELF")
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch("subprocess.run", return_value=fake_proc):
            rc, _, err = self._run_cli(["analyze", str(exe)])
        self.assertEqual(rc, 2)
        self.assertIn("corrupt ELF", err)

    def test_16_stripped_artifact_cannot_pass_cleanly(self) -> None:
        stripped_exe = self.tmp / "stripped.elf"
        stripped_exe.write_bytes(_make_elf(has_symtab=False, has_dynsym=False))
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"):
            rc, _, err = self._run_cli(["analyze", str(stripped_exe)])
        self.assertEqual(rc, 2)
        self.assertIn("stripped", err)

    def test_17_deterministic_json_output(self) -> None:
        exe = self.tmp / "kernel.elf"
        exe.write_bytes(_make_elf())
        nm_a = "                 U zeta\n                 U alpha\n                 w beta\n"
        nm_b = "                 w beta\n                 U alpha\n                 U zeta\n"
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_a):
            rc1, out1, _ = self._run_cli(["analyze", str(exe), "--format", "json"])
        with mock.patch.object(sd, "resolve_nm_tool", return_value="/usr/bin/nm"), \
             mock.patch.object(sd, "run_nm", return_value=nm_b):
            rc2, out2, _ = self._run_cli(["analyze", str(exe), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(rc2, 0)
        self.assertEqual(out1, out2)


if __name__ == "__main__":
    unittest.main()
