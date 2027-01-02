# SPDX-License-Identifier: MIT
"""Focused offline tests for BH-OBS-007A fault diagnostics.

Fixtures under quality/fixtures are repository fixtures (real retained sample
shape). Other logs are synthetic negative/positive cases created in temp dirs
and are labelled synthetic in each test name.
"""

import csv
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.testing import fault_diagnostics as fd

FULL_STAGES = """# SPDX-License-Identifier: MIT
[BH-DIAG] BOOT_STAGE stage=BOOT_KERNEL_ENTRY status=SUCCEEDED timestamp_ns=1
[BH-DIAG] BOOT_STAGE stage=BOOT_PLATFORM_READY status=SUCCEEDED timestamp_ns=2
[BH-DIAG] BOOT_STAGE stage=BOOT_MEMORY_READY status=SUCCEEDED timestamp_ns=3
[BH-DIAG] BOOT_STAGE stage=BOOT_SCHEDULER_READY status=SUCCEEDED timestamp_ns=4
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_MODULE_FOUND status=SUCCEEDED timestamp_ns=5
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_ELF_VALIDATED status=SUCCEEDED timestamp_ns=6
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_SEGMENTS_MAPPED status=SUCCEEDED timestamp_ns=7
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_STACK_READY status=SUCCEEDED timestamp_ns=8
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_THREAD_CREATED status=SUCCEEDED timestamp_ns=9
[BH-DIAG] BOOT_STAGE stage=BOOT_INIT_THREAD_ENQUEUED status=SUCCEEDED timestamp_ns=10
[BH-DIAG] BOOT_STAGE stage=BOOT_USER_ENTRY_PREPARED status=SUCCEEDED timestamp_ns=11
[BH-DIAG] BOOT_STAGE stage=BOOT_USER_ENTRY_ATTEMPTED status=SUCCEEDED timestamp_ns=12
[BH-DIAG] BOOT_STAGE stage=BOOT_USERSPACE_REACHED status=SUCCEEDED timestamp_ns=13
[BH-DIAG] BOOT_STAGE stage=BOOT_SERVICE_HANDOFF status=SUCCEEDED timestamp_ns=14
[BH-DIAG] BOOT_STAGE stage=BOOT_COMPLETE status=SUCCEEDED timestamp_ns=15
"""

HEALTHY_PLAIN = """Bharat-OS
[BOOT] BOOT_HANDOFF: NORMALIZED
[BOOT] BOOT_HANDOFF: VALIDATED
BOOT: pmm initialized
BOOT: vmm initialized
USER_INIT: ENTERED
NAMESVC_READY
PROCESS_MANAGER_READY
USER_INIT: SERVICE_GRAPH_COMPLETE
BOOT_RUNTIME: STABLE
"""

X86_PANIC = """================ KERNEL PANIC ================
message      : Kernel exception
cause        : unhandled_kernel_trap
cause_code   : 0x000000000000000e
core         : 0x0000000000000001
thread       : 0x0000000000000007
process      : 0x0000000000000003
aspace       : 0x0000000000000003
last_syscall : 0x000000000000002a
fault_va     : 0x0000000000200000
ip           : 0x0000000000400120
sp           : 0x00000000003ffff8
==============================================
--- x86_64 Trap Frame Dump ---
vector: 0x000000000000000e
error_code: 0x0000000000000002
rip: 0x0000000000400120
rsp: 0x00000000003ffff8
cr2: 0x0000000000200000
pid: 0x0000000000000003
tid: 0x0000000000000007
cpu: 0x0000000000000001
--- Breadcrumbs ---
last_syscall : 0x000000000000002a
last_fault_va: 0x0000000000200000
last_trap    : 0x000000000000000e
-------------------
"""

ARM64_PANIC = """================ KERNEL PANIC ================
message      : Kernel exception
cause        : unhandled_kernel_trap
cause_code   : 0x0000000096000004
core         : 0x0000000000000002
thread       : 0x0000000000000008
process      : 0x0000000000000004
aspace       : 0x0000000000000004
last_syscall : 0x0000000000000000
fault_va     : 0x0000000000000000
ip           : 0x0000000000000000
sp           : 0x0000000000000000
==============================================
--- ARM64 Trap Frame Dump ---
CAUSE (ESR): 0x0000000096000004
PC:          0x0000000040080010
SP:          0x00000000400fffe0
--- ARM64 CPU State Dump ---
FAR_EL1: 0x0000000000001000
ELR_EL1: 0x0000000040080010
"""

RISCV64_PANIC = """================ KERNEL PANIC ================
message      : Kernel exception
cause        : unhandled_kernel_trap
cause_code   : 0x000000000000000d
core         : 0x0000000000000003
thread       : 0x0000000000000009
process      : 0x0000000000000005
aspace       : 0x0000000000000005
last_syscall : 0x0000000000000000
fault_va     : 0x0000000000000000
ip           : 0x0000000000000000
sp           : 0x0000000000000000
==============================================
--- RISC-V Trap Frame Dump ---
SCAUSE: 0x000000000000000d
SEPC:   0x0000000080200010
SP:     0x00000000801fffd0
--- RISC-V CPU State Dump ---
STVAL: 0x0000000000002000
"""

RISCV32_PANIC = """================ KERNEL PANIC ================
message      : Kernel exception
cause        : unhandled_kernel_trap
cause_code   : 0x0000000000000002
core         : 0x0000000000000001
==============================================
--- RISC-V 32 Trap Frame Dump ---
SCAUSE: 0x0000000000000002
SEPC:   0x80200010
SP:     0x801fffd0
"""


def write_log(tmp: Path, name: str, content: str) -> Path:
    path = tmp / name
    path.write_text(content, encoding="utf-8")
    return path


def analyze(tmp: Path, name: str, content: str, **kwargs) -> dict:
    return fd.analyze_log(write_log(tmp, name, content), **kwargs)


class BootEvidenceHardeningTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_healthy_completed_structured_boot(self):
        report = analyze(self.tmp, "ok.log", FULL_STAGES, target="x86_64_desktop_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertEqual(report["boot_outcome"], "succeeded")
        self.assertEqual(report["runtime_outcome"], "healthy")
        self.assertEqual(report["failure_category"], "NONE")

    def test_healthy_completed_plain_boot(self):
        report = analyze(self.tmp, "plain.log", HEALTHY_PLAIN, target="x86_64_desktop_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertEqual(report["boot_outcome"], "succeeded")

    def test_panic_after_completed_boot_is_runtime_failure(self):
        report = analyze(self.tmp, "panic.log", FULL_STAGES + "PANIC: boom after boot\n",
                         target="x86_64_desktop_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)
        self.assertEqual(report["boot_outcome"], "succeeded")
        self.assertEqual(report["runtime_outcome"], "failed")

    def test_structured_panic_after_completed_boot(self):
        report = analyze(self.tmp, "panic2.log", HEALTHY_PLAIN + X86_PANIC,
                         target="x86_64_desktop_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)
        self.assertEqual(report["boot_outcome"], "succeeded")
        self.assertEqual(report["runtime_outcome"], "failed")

    def test_failed_stage_followed_by_complete(self):
        broken = FULL_STAGES.replace(
            "stage=BOOT_SCHEDULER_READY status=SUCCEEDED",
            "stage=BOOT_SCHEDULER_READY status=FAILED",
        )
        report = analyze(self.tmp, "failed-stage.log", broken, arch="x86_64")
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)
        self.assertEqual(report["boot_outcome"], "failed")
        self.assertEqual(report["boot_evidence"]["first_failed_stage"], "BOOT_SCHEDULER_READY")

    def test_missing_mandatory_stages_is_incomplete(self):
        broken = "\n".join(l for l in FULL_STAGES.splitlines() if "BOOT_MEMORY_READY" not in l) + "\n"
        report = analyze(self.tmp, "missing.log", broken, arch="x86_64")
        self.assertEqual(report["state"], fd.INCOMPLETE_EVIDENCE)
        self.assertIn("BOOT_MEMORY_READY", report["boot_evidence"]["missing_mandatory_stages"])
        self.assertEqual(report["failure_category"], "INSUFFICIENT_EVIDENCE")

    def test_truncated_evidence_is_incomplete(self):
        report = analyze(self.tmp, "tiny.log", FULL_STAGES, arch="x86_64", max_bytes=120)
        self.assertEqual(report["state"], fd.INCOMPLETE_EVIDENCE)
        self.assertTrue(report["input"]["truncated"])

    def test_malformed_marker_is_malformed_evidence(self):
        report = analyze(self.tmp, "bad.log", "[BH-DIAG] BOOT_STAGE stage=BOOT_KERNEL_ENTRY status=GOOD\n",
                         arch="x86_64")
        self.assertEqual(report["state"], fd.MALFORMED_EVIDENCE)

    def test_contradictory_out_of_order_markers(self):
        lines = FULL_STAGES.splitlines()
        lines[3], lines[4] = lines[4], lines[3]
        report = analyze(self.tmp, "order.log", "\n".join(lines) + "\n", arch="x86_64")
        self.assertEqual(report["state"], fd.MALFORMED_EVIDENCE)

    def test_missing_log_file(self):
        report = fd.analyze_log(self.tmp / "absent.log", target="x86_64_desktop_headless")
        self.assertEqual(report["state"], fd.INCOMPLETE_EVIDENCE)
        self.assertEqual(report["failure_category"], "MISSING_BOOT_ARTIFACT")

    def test_empty_log_is_incomplete(self):
        report = analyze(self.tmp, "empty.log", "")
        self.assertEqual(report["state"], fd.INCOMPLETE_EVIDENCE)

    def test_binary_log_is_unsupported_format(self):
        path = self.tmp / "binary.log"
        path.write_bytes(b"\x00\x01\x02\x03not text")
        report = fd.analyze_log(path)
        self.assertEqual(report["state"], fd.UNSUPPORTED_FORMAT)

    def test_oversized_line_is_bounded(self):
        report = analyze(self.tmp, "long.log", "A" * 10000 + "\n", max_line=200)
        self.assertEqual(report["state"], fd.MALFORMED_EVIDENCE)
        self.assertTrue(any("exceeded 200" in w["warning"] for w in report["warnings"]))

    def test_contract_check_accepts_complete_required_markers(self):
        contract = REPO_ROOT / "quality/contracts/boot/headless_boot_contract.yaml"
        # Synthetic log built from the current target contract requirements.
        text = HEALTHY_PLAIN + "\n".join([
            "BOOT_HANDOFF: NORMALIZED", "BOOT_HANDOFF: VALIDATED",
            "BOOT_MEMORY: MODULES_RESERVED", "INIT_MODULE: services/init FOUND",
            "INIT_ELF: VALIDATED", "INIT_ASPACE: READY", "INIT_THREAD: SCHEDULED",
            "USER_INIT: ENTERED", "USER_INIT: STARTUP_ABI_OK", "NAMESVC_USER_ENTRY",
            "NAMESVC_MAIN_ENTER", "NAMESVC_READY", "PROCESS_MANAGER_LAUNCH",
            "PROCESS_MANAGER_READY", "VM_MANAGER_READY", "USER_INIT: VM_CLIENT_OK",
            "USER_INIT: OWN_SPACE_OK", "USER_INIT: LENT_SPACE_ENDED_OK",
            "USER_INIT: SHARED_MEMORY_OK", "USER_INIT: MEMORY_LIMIT_OK",
            "USER_INIT: PRIVATE_MEMORY_OK", "USER_INIT: THREADS_OK",
            "USER_INIT: LIBC_OK", "USER_INIT: SERVICE_IDENTITY_OK", "USER_INIT: EXECUTABLES_OK",
            "BOOT_CLASS_CORE_READY", "USER_INIT: SERVICE_GRAPH_COMPLETE",
            "BOOT_RUNTIME: STABLE",
        ]) + "\n"
        report = analyze(self.tmp, "contract.log", text,
                         target="x86_64_desktop_headless",
                         contract_path=str(contract))
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertTrue(report["boot_evidence"]["contract"]["succeeded"])

    def test_repository_fixture_boot_panic_fails(self):
        report = fd.analyze_log(
            REPO_ROOT / "quality/fixtures/boot/fail_panic.txt",
            target="x86_64_desktop_headless",
            contract_path=str(REPO_ROOT / "quality/contracts/boot/headless_boot_contract.yaml"),
        )
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)


class PanicParserTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_x86_structured_panic_fields(self):
        report = analyze(self.tmp, "x86.log", X86_PANIC, arch="x86_64")
        panic = report["panics"][0]
        self.assertEqual(panic["message"], "Kernel exception")
        self.assertEqual(panic["cpu_id"], 1)
        self.assertEqual(panic["thread_id"], 7)
        self.assertEqual(panic["process_id"], 3)
        self.assertEqual(panic["aspace_id"], 3)
        self.assertEqual(panic["instruction_pointer"], 0x400120)
        self.assertEqual(panic["stack_pointer"], 0x3FFFF8)
        self.assertEqual(panic["fault_address"], 0x200000)
        self.assertEqual(panic["cause_code"], 14)
        self.assertEqual(panic["last_syscall"], 42)
        self.assertEqual(panic["category"], "MEMORY_PROTECTION_FAILURE")

    def test_x86_breadcrumbs_are_parsed(self):
        report = analyze(self.tmp, "crumbs.log", X86_PANIC, arch="x86_64")
        crumbs = report["panics"][0]["breadcrumbs"]
        self.assertEqual(crumbs["last_syscall"], 42)
        self.assertEqual(crumbs["last_fault_va"], 0x200000)
        self.assertEqual(crumbs["last_trap"], 14)

    def test_arm64_structured_panic_fields(self):
        report = analyze(self.tmp, "arm64.log", ARM64_PANIC, arch="aarch64")
        panic = report["panics"][0]
        self.assertEqual(panic["architecture"], "aarch64")
        self.assertEqual(panic["instruction_pointer"], 0x40080010)
        self.assertEqual(panic["fault_address"], 0x1000)
        self.assertEqual(panic["cause_code"], 0x96000004)
        self.assertIn("data abort", panic["cause_description"])

    def test_riscv64_structured_panic_fields(self):
        report = analyze(self.tmp, "rv64.log", RISCV64_PANIC, arch="riscv64")
        panic = report["panics"][0]
        self.assertEqual(panic["instruction_pointer"], 0x80200010)
        self.assertEqual(panic["fault_address"], 0x2000)
        self.assertEqual(panic["cause_code"], 0x0D)
        self.assertIn("load page fault", panic["cause_description"])

    def test_riscv32_panic_variant(self):
        report = analyze(self.tmp, "rv32.log", RISCV32_PANIC, arch="riscv32")
        panic = report["panics"][0]
        self.assertEqual(panic["cause_code"], 2)
        self.assertIn("illegal instruction", panic["cause_description"])
        self.assertEqual(panic["category"], "ILLEGAL_INSTRUCTION")

    def test_missing_fields_remain_unknown_not_invented(self):
        log = "================ KERNEL PANIC ================\nmessage : only message\n"
        report = analyze(self.tmp, "partial.log", log, arch="x86_64")
        panic = report["panics"][0]
        self.assertEqual(panic["message"], "only message")
        self.assertIsNone(panic["cpu_id"])
        self.assertIsNone(panic["instruction_pointer"])
        self.assertIsNone(panic["fault_address"])
        self.assertIn("cpu_id", panic["missing_fields"])

    def test_invalid_hex_value_is_unknown_with_warning(self):
        log = ("================ KERNEL PANIC ================\n"
               "message : bad register\nip : 0xZZZZ\ncause_code : 0xQWER\n")
        report = analyze(self.tmp, "badhex.log", log, arch="x86_64")
        panic = report["panics"][0]
        self.assertIsNone(panic["instruction_pointer"])
        self.assertIsNone(panic["cause_code"])
        self.assertTrue(any("invalid hexadecimal" in w["warning"] for w in report["warnings"]))

    def test_multiple_cpu_panic_records(self):
        log = X86_PANIC + "\n" + X86_PANIC.replace("core         : 0x0000000000000001",
                                                   "core         : 0x0000000000000002")
        report = analyze(self.tmp, "multi.log", log, arch="x86_64")
        self.assertEqual(report["panic_count"], 2)
        self.assertEqual({p["cpu_id"] for p in report["panics"]}, {1, 2})

    def test_duplicate_crash_records_are_flagged(self):
        report = analyze(self.tmp, "dup.log", X86_PANIC + "\n" + X86_PANIC, arch="x86_64")
        records = report["crash_records"]
        self.assertEqual(len(records), 2)
        self.assertTrue(records[1]["duplicate_record"])
        groups = fd.group_crashes([report])["exact"]
        self.assertEqual(groups[0]["unique_occurrences"], 1)

    def test_unknown_fault_panic_stays_kernel_panic(self):
        log = "PANIC: unexpected state\n"
        report = analyze(self.tmp, "unknown.log", log, arch="x86_64")
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)
        self.assertEqual(report["failure_category"], "KERNEL_PANIC")


class ClassificationTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def _classify(self, line: str, **kwargs) -> dict:
        return analyze(self.tmp, "case.log", HEALTHY_PLAIN + line + "\n", **kwargs)

    def test_allocation_failure(self):
        report = self._classify("PANIC: PMM initialization failed", arch="x86_64")
        self.assertEqual(report["failure_category"], "MEMORY_ALLOCATION_FAILURE")

    def test_illegal_instruction_line(self):
        report = self._classify("Unhandled: illegal instruction at pc", arch="x86_64")
        self.assertEqual(report["failure_category"], "ILLEGAL_INSTRUCTION")

    def test_mpu_protection_failure(self):
        report = self._classify("MPU violation: region access denied", arch="arm32")
        self.assertEqual(report["failure_category"], "MEMORY_PROTECTION_FAILURE")

    def test_smp_startup_failure(self):
        report = self._classify("PANIC: secondary core boot failed", arch="x86_64")
        self.assertEqual(report["failure_category"], "SMP_STARTUP_FAILURE")

    def test_scheduler_timeout_failure(self):
        report = self._classify("PANIC: lock timeout waiting for CPU 2", arch="x86_64")
        self.assertEqual(report["failure_category"], "SCHEDULER_OR_TIMEOUT")

    def test_ipc_or_service_init_failure(self):
        report = self._classify("[BOOT] trap gate initialization failed", arch="x86_64")
        self.assertEqual(report["failure_category"], "IPC_OR_SERVICE_INIT_FAILURE")

    def test_watchdog_or_reset_failure(self):
        report = self._classify("PANIC: watchdog expired during boot", arch="x86_64")
        self.assertEqual(report["failure_category"], "WATCHDOG_OR_RESET")

    def test_rt_deadline_budget_failure(self):
        report = self._classify("RT_SUPERVISOR_ERROR: TIME_BUDGET_EXHAUSTED", arch="arm64")
        self.assertEqual(report["failure_category"], "RT_DEADLINE_OR_BUDGET")

    def test_missing_boot_artifact(self):
        report = self._classify("BOOT_FAIL: INIT_MODULE_MISSING", arch="x86_64")
        self.assertEqual(report["failure_category"], "MISSING_BOOT_ARTIFACT")

    def test_emulator_infrastructure_failure(self):
        report = self._classify("QEMU TIMEOUT after 45 seconds", arch="x86_64")
        self.assertEqual(report["failure_category"], "EMULATOR_OR_INFRASTRUCTURE")

    def test_unknown_positive_failure(self):
        report = self._classify("FATAL: unexpected state reached", arch="x86_64")
        self.assertEqual(report["failure_category"], "UNKNOWN_FAILURE")

    def test_missing_markers_never_cause_specific_fault_diagnosis(self):
        report = analyze(self.tmp, "short.log", "Bharat-OS\nBOOT: pmm initialized\n", arch="x86_64")
        self.assertEqual(report["state"], fd.INCOMPLETE_EVIDENCE)
        self.assertEqual(report["failure_category"], "INSUFFICIENT_EVIDENCE")

    def test_expected_smp_fault_injection_markers(self):
        log = HEALTHY_PLAIN + "SMP_STOP: CPU_STOPPED\nSMP_STOP: OTHERS_CONTINUE\nSMP_STOP: RECOVERED\n"
        report = analyze(self.tmp, "smpfault.log", log,
                         target="x86_64_desktop_smp_fault_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertTrue(report["expected_events"])
        self.assertTrue(all(e["expected"] for e in report["expected_events"]))
        self.assertFalse(report["failure_events"])

    def test_expected_watchdog_fault_injection_markers(self):
        log = (HEALTHY_PLAIN + "[WATCHDOG] TEST: the kernel hangs now.\n"
               "[WATCHDOG] It restarted the machine.\nRT_WATCHDOG: RESTARTED_THE_MACHINE\n")
        report = analyze(self.tmp, "wdfault.log", log,
                         target="arm64_rtos_mmu_lite_watchdog_headless", arch="aarch64")
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertTrue(report["expected_events"])
        self.assertEqual(report["runtime_outcome"], "expected_failure_injection")

    def test_expected_user_isolation_marker(self):
        log = (HEALTHY_PLAIN + "USER_EXCEPTION: program stopped, pid=11 code=0x5 "
               "ip=0x802813cc address=0x8027fffc\nRT_PROGRAMS: ISOLATED\n")
        report = analyze(self.tmp, "isolated.log", log, target="riscv32_rtos_mpu_3m_headless", arch="riscv32")
        self.assertEqual(report["state"], fd.NO_FAILURE_OBSERVED)
        self.assertTrue(report["expected_events"])

    def test_expected_marker_does_not_hide_unrelated_panic(self):
        log = HEALTHY_PLAIN + "SMP_STOP: CPU_STOPPED\nPANIC: allocator corrupted\n"
        report = analyze(self.tmp, "mixed.log", log,
                         target="x86_64_desktop_smp_fault_headless", arch="x86_64")
        self.assertEqual(report["state"], fd.FAILURE_OBSERVED)
        self.assertEqual(report["failure_category"], "KERNEL_PANIC")


class TimelineAndFingerprintTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_timeline_contains_stage_failure_evidence_and_lines(self):
        log = (FULL_STAGES + "================ KERNEL PANIC ================\n"
               "message : after boot\ncause_code : 0x000000000000000e\nip : 0x401000\n")
        report = analyze(self.tmp, "timeline.log", log, arch="x86_64")
        session = report["timeline"]["sessions"][0]
        timeline = session["timeline"]
        self.assertEqual(session["boot_outcome"], "succeeded")
        self.assertEqual(session["runtime_outcome"], "failed")
        self.assertIsNotNone(timeline["last_successful_boot_stage"])
        self.assertIsNotNone(timeline["last_observed_service_ready_marker"])
        self.assertIsNotNone(timeline["first_observed_failure"])
        self.assertTrue(timeline["relevant_preceding_evidence"])
        self.assertTrue(all(item["line"] > 0 and item["source_file"] == "timeline.log"
                            for item in timeline["relevant_preceding_evidence"]))

    def test_post_failure_reset_evidence(self):
        log = HEALTHY_PLAIN + "PANIC: boom\nRebooting system...\n"
        report = analyze(self.tmp, "reset.log", log, arch="x86_64")
        session = report["timeline"]["sessions"][0]["timeline"]
        self.assertTrue(session["subsequent_reset_or_reboot"])
        self.assertGreater(session["subsequent_reset_or_reboot"][0]["line"],
                           session["first_observed_failure"]["line"])

    def test_multiple_boot_sessions_do_not_correlate_old_crash_with_new_boot(self):
        first = (HEALTHY_PLAIN + "PANIC: first boot crash\nRebooting system...\n")
        second = HEALTHY_PLAIN
        report = analyze(self.tmp, "twoboots.log", first + second, arch="x86_64")
        timeline = report["timeline"]
        self.assertEqual(timeline["session_count"], 2)
        first_session, second_session = timeline["sessions"]
        self.assertEqual(first_session["session_id"], 0)
        self.assertEqual(second_session["session_id"], 1)
        self.assertEqual(first_session["panic_count"], 1)
        self.assertEqual(second_session["panic_count"], 0)
        self.assertEqual(second_session["boot_outcome"], "succeeded")
        self.assertFalse(first_session["timeline"]["boot_boundary_ambiguous"])

    def test_crash_after_reset_without_new_boot_start_is_ambiguous(self):
        log = HEALTHY_PLAIN + "PANIC: first\nRebooting system...\nPANIC: second without boot boundary\n"
        report = analyze(self.tmp, "ambiguous.log", log, arch="x86_64")
        timeline = report["timeline"]["sessions"][0]["timeline"]
        self.assertTrue(timeline["boot_boundary_ambiguous"])
        self.assertIn("without a reliable new boot start", " ".join(timeline["boundary_warnings"]))

    def test_fingerprint_is_deterministic(self):
        report1 = analyze(self.tmp, "a.log", X86_PANIC, arch="x86_64")
        report2 = analyze(self.tmp, "b.log", X86_PANIC, arch="x86_64")
        self.assertEqual(report1["crash_records"][0]["fingerprint"],
                         report2["crash_records"][0]["fingerprint"])
        self.assertEqual(
            fd.crash_fingerprint(category="KERNEL_PANIC", cause_code=14,
                                 cause_description="page fault", message="Kernel exception",
                                 architecture="x86_64"),
            fd.crash_fingerprint(category="KERNEL_PANIC", cause_code=14,
                                 cause_description="page fault", message="Kernel exception",
                                 architecture="x86_64"),
        )

    def test_raw_instruction_addresses_do_not_change_fingerprint(self):
        changed = X86_PANIC.replace("0x0000000000400120", "0x00000000deadbeef")
        base = analyze(self.tmp, "base.log", X86_PANIC, arch="x86_64")
        other = analyze(self.tmp, "other.log", changed, arch="x86_64")
        self.assertNotEqual(base["panics"][0]["instruction_pointer"],
                            other["panics"][0]["instruction_pointer"])
        self.assertEqual(base["crash_records"][0]["fingerprint"],
                         other["crash_records"][0]["fingerprint"])

    def test_grouping_across_commits_targets_profiles_and_ci_runs(self):
        first = analyze(self.tmp, "one.log", X86_PANIC, arch="x86_64",
                        target="x86_64_desktop_headless", profile="desktop",
                        commit="1111111", ci_run="run-a")
        second = analyze(self.tmp, "two.log", X86_PANIC, arch="x86_64",
                         target="x86_64_desktop_smp_headless", profile="smp",
                         commit="2222222", ci_run="run-b")
        groups = fd.group_crashes([first, second])
        exact = groups["exact"][0]
        self.assertEqual(exact["log_count"], 2)
        self.assertEqual(exact["commits"], ["1111111", "2222222"])
        self.assertEqual(exact["targets"], ["x86_64_desktop_headless", "x86_64_desktop_smp_headless"])
        self.assertEqual(exact["profiles"], ["desktop", "smp"])
        self.assertEqual(exact["ci_runs"], ["run-a", "run-b"])

    def test_heuristic_grouping_separate_from_exact_across_architectures(self):
        x86 = analyze(self.tmp, "x86.log", X86_PANIC, arch="x86_64", commit="aaa")
        arm = analyze(self.tmp, "arm.log", ARM64_PANIC, arch="aarch64", commit="bbb")
        groups = fd.group_crashes([x86, arm])
        self.assertEqual(len(groups["exact"]), 2)
        self.assertTrue(groups["heuristic"])
        heuristic = groups["heuristic"][0]
        self.assertTrue(heuristic["occurs_in_multiple_architectures"])
        self.assertEqual(len(heuristic["exact_fingerprints"]), len(groups["exact"]))
        self.assertNotIn("exact", heuristic)


class CliAndReportTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def _run(self, argv):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = fd.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_cli_generates_json_markdown_csv_and_exit_zero(self):
        log = write_log(self.tmp, "ok.log", HEALTHY_PLAIN)
        out = self.tmp / "out"
        code, _, err = self._run([
            "--log", str(log), "--target", "x86_64_desktop_headless",
            "--arch", "x86_64", "--output", str(out),
        ])
        self.assertEqual(code, 0)
        for name in ("fault_report.json", "fault_report.md", "fault_summary.csv"):
            self.assertTrue((out / name).is_file(), name)
        payload = json.loads((out / "fault_report.json").read_text(encoding="utf-8"))
        self.assertEqual(payload["state"], fd.NO_FAILURE_OBSERVED)
        self.assertIn("Investigation Hints (Hypotheses", (out / "fault_report.md").read_text(encoding="utf-8"))
        rows = list(csv.DictReader((out / "fault_summary.csv").read_text(encoding="utf-8").splitlines()))
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["state"], fd.NO_FAILURE_OBSERVED)

    def test_cli_exit_status_failure(self):
        log = write_log(self.tmp, "panic.log", HEALTHY_PLAIN + X86_PANIC)
        code, _, _ = self._run(["--log", str(log), "--output", str(self.tmp / "out")])
        self.assertEqual(code, 1)

    def test_cli_exit_status_incomplete_malformed_unsupported(self):
        incomplete = write_log(self.tmp, "inc.log", "Bharat-OS\nBOOT: pmm initialized\n")
        malformed = write_log(self.tmp, "bad.log", "[BH-DIAG] BOOT_STAGE stage=BOOT_KERNEL_ENTRY status=NOPE\n")
        binary = self.tmp / "bin.log"
        binary.write_bytes(b"\x00binary")
        self.assertEqual(self._run(["--log", str(incomplete)])[0], 2)
        self.assertEqual(self._run(["--log", str(malformed)])[0], 3)
        self.assertEqual(self._run(["--log", str(binary)])[0], 4)

    def test_multiple_logs_and_csv_rows(self):
        good = write_log(self.tmp, "good.log", HEALTHY_PLAIN)
        bad = write_log(self.tmp, "bad.log", HEALTHY_PLAIN + X86_PANIC)
        out = self.tmp / "multi"
        code, _, _ = self._run(["--log", str(good), "--log", str(bad), "--output", str(out),
                                "--commit", "abc123", "--ci-run", "77"])
        self.assertEqual(code, 1)
        payload = json.loads((out / "fault_report.json").read_text(encoding="utf-8"))
        self.assertEqual(len(payload["logs"]), 2)
        rows = list(csv.DictReader((out / "fault_summary.csv").read_text(encoding="utf-8").splitlines()))
        self.assertEqual(len(rows), 2)
        self.assertEqual({r["log"] for r in rows}, {"good.log", "bad.log"})

    def test_cli_missing_metadata_is_reported_not_invented(self):
        log = write_log(self.tmp, "nometa.log", X86_PANIC)
        out = self.tmp / "nometa"
        code, _, _ = self._run(["--log", str(log), "--output", str(out)])
        self.assertEqual(code, 1)
        payload = json.loads((out / "fault_report.json").read_text(encoding="utf-8"))
        self.assertEqual(payload["metadata"]["target"], "unknown")
        self.assertIn("target", payload["missing_metadata"])
        self.assertEqual(payload["panics"][0]["architecture"], "x86_64")

    def test_markdown_escapes_pipes_and_control_text(self):
        log = write_log(self.tmp, "pipe.log", "PANIC: bad | pipe\ncontrol\x01char\n")
        report = fd.analyze_log(log)
        payload = fd.build_report_payload([report], inputs=[str(log)])
        markdown = fd.format_markdown(payload)
        self.assertIn("\\|", markdown)
        self.assertNotIn("\x01", markdown)

    def test_report_does_not_include_full_raw_log_lines(self):
        secret = "SECRET_VALUE_SHOULD_NOT_APPEAR" + "x" * 500
        log = write_log(self.tmp, "long.log", HEALTHY_PLAIN + f"FATAL: {secret}\n")
        out = self.tmp / "redacted"
        self._run(["--log", str(log), "--output", str(out)])
        combined = ((out / "fault_report.json").read_text(encoding="utf-8") +
                    (out / "fault_report.md").read_text(encoding="utf-8") +
                    (out / "fault_summary.csv").read_text(encoding="utf-8"))
        self.assertNotIn(secret, combined)

    def test_reports_are_deterministic(self):
        log = write_log(self.tmp, "det.log", FULL_STAGES)
        out1, out2 = self.tmp / "d1", self.tmp / "d2"
        self._run(["--log", str(log), "--arch", "x86_64", "--output", str(out1)])
        self._run(["--log", str(log), "--arch", "x86_64", "--output", str(out2)])
        for name in ("fault_report.json", "fault_report.md", "fault_summary.csv"):
            self.assertEqual((out1 / name).read_text(encoding="utf-8"),
                             (out2 / name).read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
