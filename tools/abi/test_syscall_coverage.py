#!/usr/bin/env python3
"""Regression tests for BH-SC-COV-001 syscall coverage engine."""

from __future__ import annotations

import copy
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
TOOL_DIR = REPO_ROOT / "tools/abi"
if str(TOOL_DIR) not in sys.path:
    sys.path.insert(0, str(TOOL_DIR))

import syscall_coverage as sc  # noqa: E402


LINUX_HEADER_X86 = """\
#define LINUX_X86_64_SYS_READ 0
#define LINUX_X86_64_SYS_WRITE 42
#define LINUX_X86_64_SYS_UNUSED 77
"""

LINUX_HEADER_GENERIC = """\
#define LINUX_GENERIC_SYS_READ 63
#define LINUX_GENERIC_SYS_WRITE 64
#define LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE 259
#define LINUX_GENERIC_SYS_NESTED ((1 << 5) | 3)
#define LINUX_GENERIC_SYS_UNUSED 100
"""

LINUX_HEADER_ARM32 = """\
#define LINUX_ARM32_SYS_READ 3
#define LINUX_ARM32_SYS_WRITE 4
#define LINUX_ARM32_PRIVATE_SET_TLS 0xF0005
#define LINUX_ARM32_ENTRY_SET_TLS 450
"""

LINUX_SOURCE = """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#define TEST_FEATURE (1 << 1)
#if defined(__arm__)
static const bh_syscall_meta_t linux_syscall_table_arm32[] = {
    [LINUX_ARM32_SYS_READ] = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .handler = linux_sys_read },
    [LINUX_ARM32_SYS_WRITE] = { .nr = LINUX_ARM32_SYS_WRITE, .name = "write", .handler = linux_sys_write },
    [LINUX_ARM32_ENTRY_SET_TLS] = { .nr = LINUX_ARM32_ENTRY_SET_TLS, .name = "set_tls", .handler = linux_sys_set_tls },
};
static uintptr_t linux_arm32_entry_of(uintptr_t number) {
    if (number == LINUX_ARM32_PRIVATE_SET_TLS) return LINUX_ARM32_ENTRY_SET_TLS;
    return number;
}
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = linux_syscall_table_arm32 };
#elif defined(BHARAT_ARCH_ARM) || defined(BHARAT_ARCH_RISCV) || defined(__aarch64__) || defined(__riscv)
static const bh_syscall_meta_t linux_syscall_table_generic[350] = {
    [LINUX_GENERIC_SYS_READ] = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .handler = linux_sys_read },
    [LINUX_GENERIC_SYS_WRITE] = { .nr = LINUX_GENERIC_SYS_WRITE, .name = "write", .handler = linux_sys_write },
#if defined(__riscv)
    [LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE] = { .nr = LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE, .name = "riscv_flush_icache", .handler = linux_sys_code_is_published },
#endif
#if defined(__aarch64__)
#if TEST_FEATURE
    [LINUX_GENERIC_SYS_NESTED] = { .nr = LINUX_GENERIC_SYS_NESTED, .name = "nested", .handler = linux_sys_nested },
#endif
#endif
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = linux_syscall_table_generic };
#else
static const bh_syscall_meta_t linux_syscall_table_x86_64[] = {
    [LINUX_X86_64_SYS_READ] = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .handler = linux_sys_read },
    [LINUX_X86_64_SYS_WRITE] = { .nr = LINUX_X86_64_SYS_WRITE, .name = "write", .handler = linux_sys_write },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = linux_syscall_table_x86_64 };
#endif
"""

NATIVE_FILES = {
    "interface/contracts/abi/native_syscalls.json": json.dumps({
        "version": 1,
        "syscalls": [{
            "number": 0, "symbol": "BH_SYS_NOP", "name": "nop", "status": "stable",
            "class": "system", "handler": "bh_sys_nop", "arguments": [],
            "capability": None, "traits": ["fast"],
        }],
    }),
    "core/kernel/src/personality/native/native_syscall_handlers.c": (
        "bh_operation_result_t bh_sys_nop(bh_syscall_ctx_t *ctx) {\n"
        "    return bh_op_result_kstatus(K_OK);\n}\n"
    ),
    "core/personalities/native/native_syscall.c": (
        "#include <personalities/native/native_syscall_table.inc>\n"
    ),
}

WINDOWS_FILES = {
    "core/personalities/compat/windows/windows_internal.h": '#include "nt_syscall_numbers.h"\n',
    "core/personalities/abi/windows/include/nt_syscall_numbers.h": (
        "#define WIN_SYS_NT_UNSUPPORTED 0U\n"
        "#define WIN_SYS_NT_CLOSE 1U\n"
        "#define WIN_SYS_TABLE_COUNT 2U\n"
    ),
    "core/personalities/compat/windows/windows_syscall.c": """\
#include "windows_internal.h"
#define WIN_SYS_ENTRY(id, sym, cls, nargs, flg, fn) \\
    [id] = { .nr = (id), .name = (sym), .handler = (fn) }
static bh_operation_result_t win_sys_unsupported(bh_syscall_ctx_t *ctx);
static const bh_syscall_meta_t windows_syscall_table[WIN_SYS_TABLE_COUNT] = {
    WIN_SYS_ENTRY(WIN_SYS_NT_UNSUPPORTED, "NtUnsupported", 0U, 0U, 0U, win_sys_unsupported),
    WIN_SYS_ENTRY(WIN_SYS_NT_CLOSE, "NtClose", 1U, 1U, 0U, win_sys_nt_close),
};
const bh_personality_syscall_table_t windows_personality_table = { .table = windows_syscall_table };
""",
}

ANDROID_FILES = {
    "core/personalities/compat/android/android_syscall.c": (
        "const bh_personality_syscall_table_t *personality_android_get_table(void) {\n"
        "    return personality_linux_get_table();\n}\n"
    ),
    "core/personalities/compat/linux/linux_compat.c": (
        "const bh_personality_syscall_table_t *personality_linux_get_table(void) {\n"
        "    return &bh_linux_syscall_table;\n}\n"
    ),
}

POSIX_FILES = {
    "core/lib/bharatlibc/contracts/posix_subset_v1.yaml": """\
posix_subset:
  version: 1
  kind: source_api_portability_layer
  raw_kernel_syscall_namespace: false
  translation_path:
  - BharatLibC/libposix
  - Bharat native API
  implemented:
  - read
  functions:
  - read
  - open
  stages:
  - stage: 1
    name: hmem_demo
    functions:
    - read
  - stage: 2
    name: after_ramfs
    functions:
    - open
  - stage: 4
    name: sockets
    prerequisite: stable_network_service_abi
    functions: []
""",
    "core/lib/bharatlibc/src/posix/phase_a.c": (
        "ssize_t read(int descriptor, void *buffer, size_t capacity) {\n"
        "    return 0;\n}\n"
    ),
    "core/lib/bharatlibc/tests/contracts/test_posix_subset_contract.py": "# synthetic\n",
}


def _base_files() -> dict[str, str]:
    files: dict[str, str] = {
        sc.DEFAULT_NATIVE_MANIFEST: NATIVE_FILES[sc.DEFAULT_NATIVE_MANIFEST],
        "core/kernel/src/personality/native/native_syscall_handlers.c":
            NATIVE_FILES["core/kernel/src/personality/native/native_syscall_handlers.c"],
        "core/personalities/native/native_syscall.c":
            NATIVE_FILES["core/personalities/native/native_syscall.c"],
        sc.LINUX_SYSCALL_SOURCE: LINUX_SOURCE,
        f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_x86_64.h": LINUX_HEADER_X86,
        f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_generic.h": LINUX_HEADER_GENERIC,
        f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_arm32.h": LINUX_HEADER_ARM32,
        sc.ANDROID_SYSCALL_SOURCE: ANDROID_FILES[sc.ANDROID_SYSCALL_SOURCE],
        sc.ANDROID_LINUX_TABLE_SOURCE: ANDROID_FILES[sc.ANDROID_LINUX_TABLE_SOURCE],
        sc.POSIX_CONTRACT: POSIX_FILES[sc.POSIX_CONTRACT],
        "core/lib/bharatlibc/src/posix/phase_a.c":
            POSIX_FILES["core/lib/bharatlibc/src/posix/phase_a.c"],
        "core/lib/bharatlibc/tests/contracts/test_posix_subset_contract.py": "# synthetic\n",
        sc.MATURITY_MANIFEST: json.dumps({
            "schema_version": 1,
            "implementations": [{
                "id": "personality.android_compat", "maturity": "PARTIAL",
                "sources": [], "evidence": "synthetic fixture",
            }],
        }),
    }
    files.update(WINDOWS_FILES)
    return files


def _write_repo(root: Path, files: dict[str, str]) -> None:
    for rel, content in files.items():
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")


def _linux_records(result: dict, arch: str, status: str | None = None) -> list[dict]:
    recs = [r for r in result["records"] if r["architecture"] == arch]
    if status is not None:
        recs = [r for r in recs if r["registration_status"] == status]
    return recs


class SyscallCoverageUnitTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        _write_repo(self.root, _base_files())

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _rewrite(self, rel: str, content: str) -> None:
        _write_repo(self.root, {rel: content})

    def test_01_native_manifest_discovery_and_extraction(self) -> None:
        result = sc.extract_native(self.root)
        self.assertEqual(len(result["records"]), 1)
        rec = result["records"][0]
        self.assertEqual(rec["symbol"], "BH_SYS_NOP")
        self.assertEqual(rec["handler"], "bh_sys_nop")
        self.assertEqual(rec["manifest_abi_status"], "stable")
        self.assertEqual(rec["source_evidence"], "PRESENT")
        self.assertEqual(rec["execution_evidence"], "NOT_RUN")
        self.assertEqual(result["summary"]["manifest"], sc.DEFAULT_NATIVE_MANIFEST)

    def test_02_native_manifest_alias_discovery(self) -> None:
        alias_root = Path(self._tmp.name) / "alias"
        alias_root.mkdir()
        _write_repo(alias_root, {
            "contracts/abi/native_syscalls.json": NATIVE_FILES[sc.DEFAULT_NATIVE_MANIFEST],
            "core/kernel/src/personality/native/native_syscall_handlers.c":
                NATIVE_FILES["core/kernel/src/personality/native/native_syscall_handlers.c"],
            "core/personalities/native/native_syscall.c":
                NATIVE_FILES["core/personalities/native/native_syscall.c"],
        })
        result = sc.extract_native(alias_root)
        self.assertEqual(result["summary"]["manifest"], "contracts/abi/native_syscalls.json")
        self.assertEqual(len(result["records"]), 1)

    def test_03_linux_x86_64_extraction(self) -> None:
        result = sc.extract_linux(self.root)
        x86 = _linux_records(result, "x86_64", "REGISTERED")
        self.assertEqual({r["name"]: r["handler"] for r in x86},
                         {"read": "linux_sys_read", "write": "linux_sys_write"})
        self.assertEqual({r["syscall_number"] for r in x86}, {0, 42})

    def test_04_linux_arm64_extraction(self) -> None:
        result = sc.extract_linux(self.root)
        arm64 = _linux_records(result, "arm64", "REGISTERED")
        self.assertIn(("read", 63), {(r["name"], r["syscall_number"]) for r in arm64})
        self.assertNotIn("riscv_flush_icache", {r["name"] for r in arm64})
        self.assertIn("nested", {r["name"] for r in arm64})

    def test_05_linux_riscv64_extraction_includes_riscv_only_call(self) -> None:
        result = sc.extract_linux(self.root)
        riscv = _linux_records(result, "riscv64", "REGISTERED")
        by_name = {r["name"]: r for r in riscv}
        self.assertIn("riscv_flush_icache", by_name)
        self.assertEqual(by_name["riscv_flush_icache"]["handler"], "linux_sys_code_is_published")
        self.assertIn("defined(__riscv)", by_name["riscv_flush_icache"]["architecture_condition"])
        self.assertNotIn("nested", by_name)

    def test_06_linux_arm32_extraction_and_private_number_alias(self) -> None:
        result = sc.extract_linux(self.root)
        arm32 = _linux_records(result, "arm32", "REGISTERED")
        by_name = {r["name"]: r for r in arm32}
        self.assertEqual(by_name["read"]["syscall_number"], 3)
        self.assertEqual(by_name["set_tls"]["syscall_number"], 450)
        self.assertEqual(by_name["set_tls"]["guest_number_aliases"],
                         [{"guest_number": 0xF0005, "guest_symbol": "LINUX_ARM32_PRIVATE_SET_TLS"}])
        self.assertEqual(len(result["private_syscall_aliases"]), 1)
        alias = result["private_syscall_aliases"][0]
        self.assertEqual(alias["entry_number"], 450)
        self.assertEqual(alias["guest_number"], 0xF0005)

    def test_07_architecture_conditional_branches_select_own_tables(self) -> None:
        result = sc.extract_linux(self.root)
        statuses = {s["architecture"]: s for s in result["architecture_status"]
                    if s["status"] == "SUPPORTED"}
        self.assertEqual(statuses["x86_64"]["table"], "linux_syscall_table_x86_64")
        self.assertEqual(statuses["arm64"]["table"], "linux_syscall_table_generic")
        self.assertEqual(statuses["riscv64"]["table"], "linux_syscall_table_generic")
        self.assertEqual(statuses["arm32"]["table"], "linux_syscall_table_arm32")
        x86_names = {r["name"] for r in _linux_records(result, "x86_64", "REGISTERED")}
        arm32_names = {r["name"] for r in _linux_records(result, "arm32", "REGISTERED")}
        self.assertNotIn("set_tls", x86_names)
        self.assertIn("set_tls", arm32_names)

    def test_08_nested_supported_preprocessor_conditions(self) -> None:
        result = sc.extract_linux(self.root)
        nested = [r for r in _linux_records(result, "arm64", "REGISTERED") if r["name"] == "nested"]
        self.assertEqual(len(nested), 1)
        cond = nested[0]["architecture_condition"]
        self.assertIn("defined(__aarch64__)", cond)
        self.assertIn("TEST_FEATURE", cond)
        self.assertEqual(nested[0]["syscall_number"], (1 << 5) | 3)

    def test_09_macro_aliases_and_integer_expressions(self) -> None:
        self._rewrite(f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_x86_64.h", (
            "#define BASE_NUM 6\n"
            "#define LINUX_X86_64_SYS_READ 0\n"
            "#define LINUX_X86_64_SYS_ALIAS (BASE_NUM + 1)\n"
            "#define LINUX_X86_64_SYS_EXPR ((1 << 6) | 2)\n"
        ))
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if defined(__arm__)
static const bh_syscall_meta_t arm_table[] = {
    [LINUX_ARM32_SYS_READ] = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .handler = h },
};
static uintptr_t linux_arm32_entry_of(uintptr_t number) { return number; }
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = arm_table };
#elif defined(__aarch64__) || defined(__riscv)
static const bh_syscall_meta_t generic_table[10] = {
    [LINUX_GENERIC_SYS_READ] = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = generic_table };
#else
static const bh_syscall_meta_t x86_table[] = {
    [LINUX_X86_64_SYS_READ] = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .handler = h },
    [LINUX_X86_64_SYS_ALIAS] = { .nr = LINUX_X86_64_SYS_ALIAS, .name = "alias", .handler = h },
    [LINUX_X86_64_SYS_EXPR] = { .nr = LINUX_X86_64_SYS_EXPR, .name = "expr", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = x86_table };
#endif
""")
        result = sc.extract_linux(self.root)
        by_name = {r["name"]: r["syscall_number"]
                   for r in _linux_records(result, "x86_64", "REGISTERED")}
        self.assertEqual(by_name["alias"], 7)
        self.assertEqual(by_name["expr"], 66)

    def test_10_table_holes_are_reported_and_not_records(self) -> None:
        result = sc.extract_linux(self.root)
        arm64_status = next(s for s in result["architecture_status"]
                            if s["architecture"] == "arm64")
        self.assertEqual(arm64_status["table_length_effective"], 350)
        registered = _linux_records(result, "arm64", "REGISTERED")
        self.assertEqual(arm64_status["table_holes"]["count"], 350 - len(registered))
        hole_numbers = set()
        for start, end in arm64_status["table_holes"]["ranges"]:
            hole_numbers.update(range(start, end + 1))
        self.assertNotIn(1, {r["syscall_number"] for r in registered})
        self.assertIn(1, hole_numbers)
        self.assertEqual([r for r in _linux_records(result, "arm64")
                          if r["registration_status"] not in ("REGISTERED", "UNREGISTERED_CONSTANT")], [])

    def test_11_unregistered_constants_are_not_registrations(self) -> None:
        result = sc.extract_linux(self.root)
        x86_constants = _linux_records(result, "x86_64", "UNREGISTERED_CONSTANT")
        self.assertEqual([r["symbol"] for r in x86_constants], ["LINUX_X86_64_SYS_UNUSED"])
        self.assertEqual(x86_constants[0]["syscall_number"], 77)
        self.assertIsNone(x86_constants[0]["handler"])
        self.assertEqual(x86_constants[0]["semantic_status"], "NOT_REGISTERED_NO_HANDLER")
        status = next(s for s in result["architecture_status"] if s["architecture"] == "x86_64")
        self.assertEqual(status["registered_entries"], 2)
        self.assertEqual(status["unregistered_constants"], 1)

    def test_12_duplicate_active_registrations_are_reported(self) -> None:
        self._rewrite(f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_x86_64.h", (
            "#define LINUX_X86_64_SYS_READ 0\n"
            "#define LINUX_X86_64_SYS_READ_ALIAS 0\n"
        ))
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if defined(__arm__)
static const bh_syscall_meta_t arm_table[] = {
    [LINUX_ARM32_SYS_READ] = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .handler = h },
};
static uintptr_t linux_arm32_entry_of(uintptr_t number) { return number; }
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = arm_table };
#elif defined(__aarch64__) || defined(__riscv)
static const bh_syscall_meta_t generic_table[10] = {
    [LINUX_GENERIC_SYS_READ] = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = generic_table };
#else
static const bh_syscall_meta_t x86_table[] = {
    [LINUX_X86_64_SYS_READ] = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .handler = handler_a },
    [LINUX_X86_64_SYS_READ_ALIAS] = { .nr = LINUX_X86_64_SYS_READ_ALIAS, .name = "read_dup", .handler = handler_b },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = x86_table };
#endif
""")
        result = sc.extract_linux(self.root)
        dups = [d for d in result["duplicate_registrations"]
                if d["architecture"] == "x86_64" and d["syscall_number"] == 0]
        self.assertEqual(len(dups), 1)
        self.assertTrue(dups[0]["conflicting_handlers"])
        self.assertEqual({r["handler"] for r in dups[0]["registrations"]},
                         {"handler_a", "handler_b"})
        self.assertTrue(any(i["kind"] == "duplicate_registration"
                            for i in result["integrity_issues"]))

    def test_13_unresolved_macro_is_reported_and_never_guessed(self) -> None:
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if defined(__arm__)
static const bh_syscall_meta_t arm_table[] = {
    [LINUX_ARM32_SYS_READ] = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .handler = h },
};
static uintptr_t linux_arm32_entry_of(uintptr_t number) { return number; }
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = arm_table };
#elif defined(__aarch64__) || defined(__riscv)
static const bh_syscall_meta_t generic_table[10] = {
    [LINUX_GENERIC_SYS_READ] = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = generic_table };
#else
static const bh_syscall_meta_t x86_table[] = {
    [LINUX_X86_64_SYS_READ] = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .handler = h },
    [LINUX_X86_64_SYS_MISSING] = { .nr = LINUX_X86_64_SYS_MISSING, .name = "missing", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = x86_table };
#endif
""")
        result = sc.extract_linux(self.root)
        self.assertGreaterEqual(len(result["unresolved_macros"]), 1)
        self.assertTrue(all(d["symbol"] == "LINUX_X86_64_SYS_MISSING"
                            for d in result["unresolved_macros"]))
        self.assertNotIn("missing", {r["name"] for r in _linux_records(result, "x86_64")})
        self.assertEqual(len(_linux_records(result, "x86_64", "REGISTERED")), 1)

    def test_14_unresolved_conditional_is_reported_not_guessed(self) -> None:
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if UNKNOWN_BUILD_FLAG
#define X 1
#endif
#if defined(__arm__)
static const bh_syscall_meta_t arm_table[] = {
    [LINUX_ARM32_SYS_READ] = { .nr = LINUX_ARM32_SYS_READ, .name = "read", .handler = h },
};
static uintptr_t linux_arm32_entry_of(uintptr_t number) { return number; }
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = arm_table };
#elif defined(__aarch64__) || defined(__riscv)
static const bh_syscall_meta_t generic_table[10] = {
    [LINUX_GENERIC_SYS_READ] = { .nr = LINUX_GENERIC_SYS_READ, .name = "read", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = generic_table };
#else
static const bh_syscall_meta_t x86_table[] = {
    [LINUX_X86_64_SYS_READ] = { .nr = LINUX_X86_64_SYS_READ, .name = "read", .handler = h },
};
const bh_personality_syscall_table_t bh_linux_syscall_table = { .table = x86_table };
#endif
""")
        result = sc.extract_linux(self.root)
        self.assertGreaterEqual(len(result["unresolved_conditional_expressions"]), 1)
        diag = result["unresolved_conditional_expressions"][0]
        self.assertEqual(diag["expression"], "UNKNOWN_BUILD_FLAG")
        self.assertEqual(diag["symbol"], "UNKNOWN_BUILD_FLAG")

    def test_15_unsupported_conditional_expression_fails_clearly(self) -> None:
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if defined(__x86_64__) ? 1 : 0
#define NEVER 1
#endif
""")
        with self.assertRaises(sc.CoverageParseError) as ctx:
            sc.extract_linux(self.root)
        self.assertEqual(ctx.exception.kind, "unsupported_condition")
        self.assertEqual(ctx.exception.exit_code, 2)

    def test_16_unsupported_function_like_conditional_fails_clearly(self) -> None:
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, """\
#include "linux_syscall_numbers_x86_64.h"
#include "linux_syscall_numbers_generic.h"
#include "linux_syscall_numbers_arm32.h"
#if __has_include("x.h")
#define NEVER 1
#endif
""")
        with self.assertRaises(sc.CoverageParseError) as ctx:
            sc.extract_linux(self.root)
        self.assertEqual(ctx.exception.kind, "unsupported_condition")

    def test_17_windows_explicit_fallback_and_unsupported_handlers(self) -> None:
        windows_path = "core/personalities/compat/windows/windows_syscall.c"
        text = WINDOWS_FILES[windows_path].replace(
            'WIN_SYS_ENTRY(WIN_SYS_NT_CLOSE, "NtClose", 1U, 1U, 0U, win_sys_nt_close),',
            'WIN_SYS_ENTRY(WIN_SYS_NT_CLOSE, "NtClose", 1U, 1U, 0U, win_sys_unsupported),')
        self._rewrite(windows_path, text)
        result = sc.extract_windows(self.root)
        by_name = {r["name"]: r for r in result["records"]}
        fallback = by_name["NtUnsupported"]
        self.assertTrue(fallback["fallback_handler"])
        self.assertEqual(fallback["registration_status"], "EXPLICIT_FALLBACK_UNSUPPORTED")
        self.assertEqual(fallback["semantic_status"], "EXPLICIT_UNSUPPORTED_HANDLER")
        self.assertFalse(fallback["official_windows_syscall_number"])
        close = by_name["NtClose"]
        self.assertFalse(close["fallback_handler"])
        self.assertEqual(close["registration_status"], "EXPLICIT_UNSUPPORTED_HANDLER")
        self.assertEqual(result["summary"]["explicit_unsupported_or_fallback_entries"], 2)

    def test_18_windows_local_indices_are_not_official_microsoft_numbers(self) -> None:
        result = sc.extract_windows(self.root)
        self.assertEqual(result["summary"]["total_entries"], 2)
        self.assertEqual(result["summary"]["named_registered_entries"], 1)
        self.assertEqual(result["summary"]["explicit_unsupported_or_fallback_entries"], 1)
        for rec in result["records"]:
            self.assertEqual(rec["abi_namespace"], "bharat-local-nt-abi-v1-index")
            self.assertFalse(rec["official_windows_syscall_number"])
            self.assertEqual(rec["number_namespace"],
                             "bharat_local_nt_table_index_not_microsoft_syscall_number")

    def test_19_android_shared_dispatcher_reuses_linux_without_duplicates(self) -> None:
        result = sc.extract_android(self.root)
        self.assertEqual(result["records"], [])
        self.assertEqual(result["duplicate_registrations"], [])
        dispatcher = result["shared_dispatchers"][0]
        self.assertTrue(dispatcher["reuses_linux_registrations"])
        self.assertFalse(dispatcher["duplicate_linux_registrations_created"])
        self.assertEqual(dispatcher["delegates_to"], "personality_linux_get_table")
        self.assertEqual(result["summary"]["raw_syscall_registration_count"], 0)
        readiness = result["android_readiness"]
        self.assertEqual(readiness["android_runtime_readiness"]["status"], "PARTIAL")
        self.assertIn("binder_runtime_readiness", readiness)
        self.assertNotIn("records", readiness["binder_runtime_readiness"])

    def test_20_android_non_shared_dispatcher_fails_clearly(self) -> None:
        self._rewrite(sc.ANDROID_SYSCALL_SOURCE,
                      "const bh_personality_syscall_table_t *personality_android_get_table(void) {\n"
                      "    return &some_other_table;\n}\n")
        with self.assertRaises(sc.CoverageParseError) as ctx:
            sc.extract_android(self.root)
        self.assertEqual(ctx.exception.kind, "unsupported_android_dispatcher")

    def test_21_posix_source_api_extraction_distinguishes_contract_and_backend(self) -> None:
        result = sc.extract_posix(self.root)
        by_api = {r["source_api"]: r for r in result["records"]}
        self.assertEqual(by_api["read"]["registration_status"], "CONTRACT_IMPLEMENTED_CLAIM")
        self.assertEqual(by_api["open"]["registration_status"], "CONTRACT_PLANNED")
        self.assertEqual(by_api["read"]["backend_source_evidence"], "PRESENT")
        self.assertEqual(by_api["open"]["backend_source_evidence"], "NOT_FOUND")
        self.assertEqual(by_api["read"]["semantic_evidence"], "UNKNOWN")
        self.assertFalse(by_api["read"]["is_raw_syscall"])
        self.assertEqual(by_api["read"]["syscall_number"], None)
        self.assertFalse(result["posix_summary"]["counted_as_raw_syscalls"])
        self.assertEqual(result["posix_summary"]["stages"][-1]["prerequisite"],
                         "stable_network_service_abi")
        self.assertEqual(result["summary"]["source_api_count"], 2)

    def test_22_missing_input_file_fails_clearly(self) -> None:
        (self.root / sc.LINUX_SYSCALL_SOURCE).unlink()
        with self.assertRaises(sc.CoverageError) as ctx:
            sc.extract_linux(self.root)
        self.assertEqual(ctx.exception.path, sc.LINUX_SYSCALL_SOURCE)
        self.assertEqual(ctx.exception.exit_code, 2)
        (self.root / sc.DEFAULT_NATIVE_MANIFEST).unlink()
        with self.assertRaises(sc.CoverageError) as ctx2:
            sc.extract_native(self.root)
        self.assertEqual(ctx2.exception.path, sc.DEFAULT_NATIVE_MANIFEST)

    def test_23_missing_number_header_fails_clearly(self) -> None:
        (self.root / f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_generic.h").unlink()
        with self.assertRaises(sc.CoverageError) as ctx:
            sc.extract_linux(self.root)
        self.assertIn("required syscall number header", str(ctx.exception))

    def test_24_build_inventory_on_synthetic_repo(self) -> None:
        report = sc.build_inventory(self.root)
        self.assertEqual(report["schema_version"], 1)
        self.assertEqual(report["upstream_linux_baseline"]["status"], "BLOCKED")
        statuses = {f"{s['interface']}:{s['architecture']}": s for s in report["architecture_status"]}
        self.assertEqual(statuses["linux:x86_64"]["registered_entries"], 2)
        self.assertEqual(statuses["linux:arm64"]["registered_entries"], 3)
        self.assertEqual(statuses["linux:riscv64"]["registered_entries"], 3)
        self.assertEqual(statuses["linux:arm32"]["registered_entries"], 3)
        self.assertEqual(statuses["linux:riscv32"]["status"], "UNSUPPORTED")
        self.assertEqual(statuses["windows:all"]["registered_entries"], 1)
        self.assertEqual(statuses["android:shared-linux-abi"]["status"],
                         "SHARED_LINUX_DISPATCH")
        self.assertEqual(statuses["posix:source"]["source_api_count"], 2)

    def test_25_check_passes_on_synthetic_clean_repo(self) -> None:
        result, code = sc.run_check(self.root)
        self.assertEqual(code, 0)
        self.assertEqual(result["status"], "PASS")
        self.assertEqual(result["native_abi_lock_check"]["status"], "SKIPPED")

    def test_26_check_fails_on_unresolved_macro(self) -> None:
        text = LINUX_SOURCE.replace(
            '[LINUX_X86_64_SYS_WRITE] = { .nr = LINUX_X86_64_SYS_WRITE, .name = "write", .handler = linux_sys_write },',
            '[LINUX_X86_64_SYS_MISSING] = { .nr = LINUX_X86_64_SYS_MISSING, .name = "x", .handler = h },')
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, text)
        result, code = sc.run_check(self.root)
        self.assertEqual(code, 1)
        self.assertEqual(result["status"], "FAIL")
        self.assertTrue(any("unresolved macro" in f for f in result["failures"]))

    def test_27_check_fails_on_duplicate_registration(self) -> None:
        self._rewrite(f"{sc.LINUX_INCLUDE_DIR}/linux_syscall_numbers_x86_64.h",
                      "#define LINUX_X86_64_SYS_READ 0\n#define LINUX_X86_64_SYS_DUP 0\n")
        text = LINUX_SOURCE.replace(
            '[LINUX_X86_64_SYS_WRITE] = { .nr = LINUX_X86_64_SYS_WRITE, .name = "write", .handler = linux_sys_write },',
            '[LINUX_X86_64_SYS_DUP] = { .nr = LINUX_X86_64_SYS_DUP, .name = "dup", .handler = other },')
        self._rewrite(sc.LINUX_SYSCALL_SOURCE, text)
        result, code = sc.run_check(self.root)
        self.assertEqual(code, 1)
        self.assertTrue(any("duplicate active registration" in f for f in result["failures"]))

    def test_28_hyper_short_circuit_does_not_report_unreachable_unknown_macro(self) -> None:
        # Existing Linux source has "defined(__riscv) && (__riscv_xlen == 64)".
        # For arm64, __riscv_xlen must not be reported as unresolved.
        result = sc.extract_linux(self.root)
        self.assertEqual(result["unresolved_conditional_expressions"], [])


class SyscallCoverageRepositoryIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.inventory = sc.build_inventory(REPO_ROOT)
        cls.records = cls.inventory["records"]

    def test_30_real_source_inventory_is_generated(self) -> None:
        statuses = {f"{s['interface']}:{s['architecture']}": s
                    for s in self.inventory["architecture_status"]}
        self.assertEqual(statuses["native:all"]["registered_entries"], 33)
        self.assertEqual(statuses["linux:x86_64"]["registered_entries"], 80)
        self.assertEqual(statuses["linux:arm64"]["registered_entries"], 63)
        self.assertEqual(statuses["linux:riscv64"]["registered_entries"], 64)
        self.assertEqual(statuses["linux:arm32"]["registered_entries"], 90)
        self.assertEqual(statuses["linux:riscv32"]["status"], "UNSUPPORTED")
        self.assertEqual(statuses["windows:all"]["total_entries"], 19)
        self.assertEqual(statuses["windows:all"]["registered_entries"], 18)
        self.assertEqual(statuses["windows:all"]["explicit_unsupported_or_fallback_entries"], 1)
        self.assertEqual(statuses["android:shared-linux-abi"]["status"],
                         "SHARED_LINUX_DISPATCH")
        self.assertEqual(statuses["posix:source"]["source_api_count"], 31)
        self.assertEqual(statuses["posix:source"]["contract_implemented_claim_count"], 12)
        self.assertEqual(statuses["posix:source"]["contract_planned_count"], 19)
        self.assertEqual(self.inventory["summary"]["duplicate_registration_count"], 0)
        self.assertEqual(self.inventory["summary"]["unresolved_macro_count"], 0)
        self.assertEqual(self.inventory["summary"]["unresolved_conditional_expression_count"], 0)
        self.assertEqual(self.inventory["summary"]["integrity_issue_count"], 0)
        self.assertEqual(self.inventory["upstream_linux_baseline"]["status"], "BLOCKED")

    def test_31_real_linux_architecture_differences(self) -> None:
        diff = self.inventory["architecture_differences"]["linux"]
        self.assertIn("riscv_flush_icache", diff["unique_to_architecture"]["riscv64"])
        self.assertIn("set_tls", diff["unique_to_architecture"]["arm32"])
        self.assertFalse(diff["all_architecture_name_sets_identical"])
        self.assertEqual(diff["registered_name_counts"],
                         {"x86_64": 80, "arm64": 63, "riscv64": 64, "arm32": 90})
        aliases = {a["guest_symbol"]: a for a in self.inventory["private_syscall_aliases"]}
        self.assertEqual(aliases["LINUX_ARM32_PRIVATE_SET_TLS"]["guest_number"], 0xF0005)
        self.assertEqual(aliases["LINUX_ARM32_PRIVATE_SET_TLS"]["entry_number"], 450)
        self.assertEqual(aliases["LINUX_ARM32_PRIVATE_CACHEFLUSH"]["guest_number"], 0xF0002)
        self.assertEqual(aliases["LINUX_ARM32_PRIVATE_CACHEFLUSH"]["entry_number"], 451)

    def test_32_real_unregistered_constants_excluded_from_registered_counts(self) -> None:
        constants = self.inventory["unregistered_constants"]
        self.assertGreater(len(constants), 0)
        x86_registered = [r for r in self.records
                          if r["interface"] == "linux" and r["architecture"] == "x86_64"
                          and r["registration_status"] == "REGISTERED"]
        self.assertEqual(len(x86_registered), 80)
        x86_constant_recs = [r for r in self.records
                             if r["interface"] == "linux" and r["architecture"] == "x86_64"
                             and r["registration_status"] == "UNREGISTERED_CONSTANT"]
        self.assertEqual(len(x86_constant_recs), 8)
        self.assertTrue(all(r["handler"] is None for r in x86_constant_recs))
        self.assertIn("LINUX_GENERIC_SYS_STATFS",
                      {c["symbol"] for c in constants if c["architecture"] == "arm64"})

    def test_33_real_windows_namespace_and_fallback(self) -> None:
        windows = [r for r in self.records if r["interface"] == "windows"]
        self.assertEqual(len(windows), 19)
        fallback = [r for r in windows if r["fallback_handler"]]
        self.assertEqual(len(fallback), 1)
        self.assertEqual(fallback[0]["name"], "NtUnsupported")
        self.assertEqual(fallback[0]["handler"], "win_sys_unsupported")
        self.assertEqual(fallback[0]["registration_status"], "EXPLICIT_FALLBACK_UNSUPPORTED")
        self.assertTrue(all(r["official_windows_syscall_number"] is False for r in windows))
        self.assertTrue(all("local" in r["abi_namespace"] for r in windows))

    def test_34_evidence_honesty_independent_fields(self) -> None:
        required_fields = {
            "source_evidence", "semantic_evidence", "build_evidence",
            "execution_evidence", "test_evidence", "guest_execution_evidence",
            "hardware_execution_evidence",
        }
        for record in self.records:
            self.assertTrue(required_fields.issubset(record.keys()), record.get("symbol"))
            self.assertIn(record["source_evidence"], {"PRESENT", "UNKNOWN", "NOT_RUN", "BLOCKED"})
            self.assertIn(record["semantic_evidence"], {"PRESENT", "UNKNOWN", "NOT_RUN", "BLOCKED",
                                                        "EXPLICIT_UNSUPPORTED_HANDLER",
                                                        "NOT_REGISTERED_NO_HANDLER"})
            self.assertEqual(record["build_evidence"], "NOT_RUN")
            self.assertEqual(record["execution_evidence"], "NOT_RUN")
            self.assertEqual(record["guest_execution_evidence"], "NOT_RUN")
            self.assertEqual(record["hardware_execution_evidence"], "NOT_RUN")
            self.assertEqual(record["test_evidence"], "NOT_RUN")
            self.assertTrue(record.get("source_revision"))
        # Coarse Linux/Android maturity must not be expanded into per-syscall support claims.
        linux_records = [r for r in self.records if r["interface"] == "linux"]
        self.assertTrue(all(r["semantic_evidence"] == "UNKNOWN" for r in linux_records))
        # POSIX source APIs are not raw syscalls.
        posix_records = [r for r in self.records if r["interface"] == "posix"]
        self.assertTrue(all(r["counted_as_raw_syscall"] is False for r in posix_records))
        self.assertTrue(all(r["syscall_number"] is None for r in posix_records))

    def test_35_posix_contract_and_backend_distinct_on_real_source(self) -> None:
        posix = {r["source_api"]: r for r in self.records if r["interface"] == "posix"}
        self.assertEqual(posix["read"]["registration_status"], "CONTRACT_IMPLEMENTED_CLAIM")
        self.assertEqual(posix["read"]["backend_source_evidence"], "PRESENT")
        self.assertEqual(posix["open"]["registration_status"], "CONTRACT_PLANNED")
        self.assertEqual(posix["open"]["backend_source_evidence"], "NOT_FOUND")
        self.assertEqual(posix["pthread_create"]["backend_source_evidence"], "NOT_FOUND")
        self.assertEqual(posix["pthread_create"]["contract_stage"], 3)
        self.assertEqual(self.inventory["posix_contract"]["stages"][-1]["prerequisite"],
                         "stable_network_service_abi")

    def test_36_real_android_readiness_separate_from_binder(self) -> None:
        readiness = self.inventory["android_readiness"]
        self.assertEqual(readiness["android_runtime_readiness"]["status"], "PARTIAL")
        self.assertEqual(readiness["binder_runtime_readiness"]["status"], "PARTIAL")
        self.assertEqual(readiness["binder_runtime_readiness"]["static_observation"],
                         "BINDER_WRITE_READ_IOCTL_HANDLER_PRESENT")
        self.assertEqual(self.inventory["shared_dispatchers"][0]["delegates_to"],
                         "personality_linux_get_table")
        android_records = [r for r in self.records if r["interface"] == "android"]
        self.assertEqual(android_records, [])

    def test_37_deterministic_json_output_two_runs(self) -> None:
        first = json.dumps(self.inventory, indent=2, sort_keys=True)
        second_inventory = sc.build_inventory(REPO_ROOT)
        second = json.dumps(second_inventory, indent=2, sort_keys=True)
        self.assertEqual(first, second)
        self.assertNotIn("timestamp", first.lower())
        self.assertNotIn("duration", first.lower())

    def test_38_deterministic_cli_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out1 = Path(tmp) / "one.json"
            out2 = Path(tmp) / "two.json"
            for out in (out1, out2):
                result = subprocess.run(
                    [sys.executable, str(TOOL_DIR / "syscall_coverage.py"),
                     "--repo-root", str(REPO_ROOT), "report", "--format", "json",
                     "--output", str(out)],
                    capture_output=True, text=True, check=False)
                self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(out1.read_bytes(), out2.read_bytes())

    def test_39_compare_detects_changed_numeric_assignment(self) -> None:
        after = copy.deepcopy(self.inventory)
        rec = next(r for r in after["records"]
                   if r["interface"] == "linux" and r["architecture"] == "x86_64"
                   and r["name"] == "read")
        old_number = rec["syscall_number"]
        rec["syscall_number"] = old_number + 1000
        comparison = sc.compare_inventories(self.inventory, after)
        self.assertFalse(comparison["comparison"]["identical"])
        changed = comparison["comparison"]["changed_numeric_assignments"]
        self.assertEqual(len(changed), 1)
        self.assertEqual(changed[0]["before_syscall_number"], old_number)
        self.assertEqual(changed[0]["after_syscall_number"], old_number + 1000)
        self.assertTrue(comparison["classification"]
                        ["differences_are_reported_not_automatically_abi_violations"])
        self.assertIn("syscall_abi.py --check",
                      comparison["classification"]["native_abi_lock_enforcement"])

    def test_40_compare_detects_changed_handler(self) -> None:
        after = copy.deepcopy(self.inventory)
        rec = next(r for r in after["records"]
                   if r["interface"] == "linux" and r["architecture"] == "arm32"
                   and r["name"] == "read")
        rec["handler"] = "different_handler"
        comparison = sc.compare_inventories(self.inventory, after)
        changed = comparison["comparison"]["changed_handlers"]
        self.assertEqual(len(changed), 1)
        self.assertEqual(changed[0]["after_handler"], "different_handler")

    def test_41_compare_detects_removed_registration(self) -> None:
        after = copy.deepcopy(self.inventory)
        removed = next(r for r in after["records"]
                       if r["interface"] == "linux" and r["architecture"] == "riscv64"
                       and r["name"] == "riscv_flush_icache")
        after["records"].remove(removed)
        comparison = sc.compare_inventories(self.inventory, after)
        removed_list = comparison["comparison"]["removed_registrations"]
        self.assertEqual(len(removed_list), 1)
        self.assertEqual(removed_list[0]["symbol"], "LINUX_GENERIC_SYS_RISCV_FLUSH_ICACHE")
        self.assertFalse(comparison["comparison"]["identical"])

    def test_42_compare_detects_added_registration(self) -> None:
        after = copy.deepcopy(self.inventory)
        added = copy.deepcopy(next(r for r in after["records"]
                                  if r["interface"] == "linux" and r["architecture"] == "x86_64"
                                  and r["registration_status"] == "REGISTERED"))
        added["symbol"] = "LINUX_X86_64_SYS_SYNTHETIC"
        added["name"] = "synthetic"
        added["syscall_number"] = 999
        after["records"].append(added)
        comparison = sc.compare_inventories(self.inventory, after)
        added_list = comparison["comparison"]["added_registrations"]
        self.assertEqual(len(added_list), 1)
        self.assertEqual(added_list[0]["symbol"], "LINUX_X86_64_SYS_SYNTHETIC")

    def test_43_compare_identical_and_cli_exit_codes(self) -> None:
        comparison = sc.compare_inventories(self.inventory, self.inventory)
        self.assertTrue(comparison["comparison"]["identical"])
        with tempfile.TemporaryDirectory() as tmp:
            before = Path(tmp) / "before.json"
            after_same = Path(tmp) / "after_same.json"
            after_diff = Path(tmp) / "after_diff.json"
            for path in (before, after_same):
                path.write_text(json.dumps(self.inventory), encoding="utf-8")
            diff = copy.deepcopy(self.inventory)
            diff["records"].pop()
            after_diff.write_text(json.dumps(diff), encoding="utf-8")
            cmd_base = [sys.executable, str(TOOL_DIR / "syscall_coverage.py"),
                        "--repo-root", str(REPO_ROOT), "compare"]
            same_run = subprocess.run(cmd_base + ["--before", str(before),
                                                  "--after", str(after_same)],
                                      capture_output=True, text=True, check=False)
            self.assertEqual(same_run.returncode, 0, same_run.stderr)
            diff_run = subprocess.run(cmd_base + ["--before", str(before),
                                                  "--after", str(after_diff)],
                                      capture_output=True, text=True, check=False)
            self.assertEqual(diff_run.returncode, 1, diff_run.stderr)
            payload = json.loads(diff_run.stdout)
            self.assertFalse(payload["comparison"]["identical"])

    def test_44_optional_linux_baseline_with_provenance(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            baseline = Path(tmp) / "baseline.json"
            baseline.write_text(json.dumps({
                "provenance": {"kind": "pinned-upstream-uapi", "source": "synthetic",
                               "revision": "v1"},
                "architectures": {"x86_64": {"0": "read", "1": "write",
                                               "2": "not_a_real_syscall"}},
            }), encoding="utf-8")
            report = sc.build_inventory(REPO_ROOT, linux_uapi_baseline=str(baseline))
            upstream = report["upstream_linux_baseline"]
            self.assertEqual(upstream["status"], "COMPARED_WITH_PINNED_UPSTREAM_BASELINE")
            self.assertTrue(upstream["trusted_upstream_denominator"])
            x86_cov = upstream["coverage"]["x86_64"]
            self.assertEqual(x86_cov["baseline_entries"], 3)
            self.assertEqual(x86_cov["covered_entries"], 2)
            self.assertEqual(x86_cov["missing_from_bharat"], ["not_a_real_syscall"])
            self.assertEqual(x86_cov["coverage_percent"], 66.67)
            self.assertEqual(upstream["coverage"]["arm64"]["status"], "BLOCKED")
            blocked = sc.build_inventory(REPO_ROOT)
            self.assertEqual(blocked["upstream_linux_baseline"]["status"], "BLOCKED")
            self.assertEqual(blocked["upstream_linux_baseline"]["coverage"], {})

    def test_45_baseline_without_provenance_is_blocked(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            baseline = Path(tmp) / "baseline.json"
            baseline.write_text(json.dumps({"architectures": {"x86_64": {"0": "read"}}}),
                                encoding="utf-8")
            report = sc.build_inventory(REPO_ROOT, linux_uapi_baseline=str(baseline))
            self.assertEqual(report["upstream_linux_baseline"]["status"], "BLOCKED")
            self.assertIn("provenance", report["upstream_linux_baseline"]["reason"])

    def test_46_check_cli_passes_actual_repository(self) -> None:
        result = subprocess.run(
            [sys.executable, str(TOOL_DIR / "syscall_coverage.py"),
             "--repo-root", str(REPO_ROOT), "check", "--format", "json"],
            capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)
        payload = json.loads(result.stdout)
        self.assertEqual(payload["status"], "PASS")
        self.assertEqual(payload["native_abi_lock_check"]["status"], "PASS")
        self.assertEqual(payload["summary"]["upstream_linux_baseline_status"], "BLOCKED")

    def test_47_markdown_report_is_deterministic_and_contains_sections(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out1 = Path(tmp) / "one.md"
            out2 = Path(tmp) / "two.md"
            for out in (out1, out2):
                result = subprocess.run(
                    [sys.executable, str(TOOL_DIR / "syscall_coverage.py"),
                     "--repo-root", str(REPO_ROOT), "report", "--format", "markdown",
                     "--output", str(out)],
                    capture_output=True, text=True, check=False)
                self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(out1.read_bytes(), out2.read_bytes())
            text = out1.read_text(encoding="utf-8")
            for heading in ("## Summary", "## Complete Registration Inventory",
                            "## Evidence Gaps", "## Upstream Linux Baseline"):
                self.assertIn(heading, text)
            self.assertIn("BLOCKED", text)
            self.assertIn("official Microsoft Windows syscall numbers", text)


if __name__ == "__main__":
    unittest.main()
