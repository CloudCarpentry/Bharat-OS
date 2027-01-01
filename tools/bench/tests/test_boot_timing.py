import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench.boot_timing as bt  # noqa: E402


def _make_boot_log(
    stages: list[tuple[str, str, int | None]],
    meta: str = "[BH-DIAG] BOOT_META arch=x86_64 target=x86_64_desktop_headless cpus=4",
) -> str:
    lines = [meta] if meta else []
    for stage, status, ts in stages:
        if ts is None:
            lines.append(f"[BH-DIAG] BOOT_STAGE stage={stage} status={status}")
        else:
            lines.append(f"[BH-DIAG] BOOT_STAGE stage={stage} status={status} timestamp_ns={ts}")
    return "\n".join(lines) + "\n"


COMPLETE_BASELINE = [
    ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
    ("BOOT_MEMORY_READY", "SUCCEEDED", 5_000_000),
    ("BOOT_SCHEDULER_READY", "SUCCEEDED", 10_000_000),
    ("BOOT_USERSPACE_REACHED", "SUCCEEDED", 20_000_000),
    ("BOOT_SERVICE_HANDOFF", "SUCCEEDED", 30_000_000),
    ("BOOT_COMPLETE", "SUCCEEDED", 41_000_000),
]


class BootTimingTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write(self, name: str, content: str) -> Path:
        p = self.tmp / name
        p.write_text(content, encoding="utf-8")
        return p

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = bt.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_valid_complete_boot_analysis(self) -> None:
        log = self._write("ok.log", _make_boot_log(COMPLETE_BASELINE))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 0)
        data = json.loads(out)
        self.assertTrue(data["evidence_valid"])
        self.assertTrue(data["boot_complete"])
        self.assertEqual(data["milestones_ms"]["time_to_memory_init"], 4.0)
        self.assertEqual(data["milestones_ms"]["time_to_scheduler_ready"], 9.0)
        self.assertEqual(data["milestones_ms"]["time_to_userspace_entry"], 19.0)
        self.assertEqual(data["milestones_ms"]["time_to_service_handoff"], 29.0)
        self.assertEqual(data["milestones_ms"]["total_boot"], 40.0)

    def test_incomplete_boot_returns_exit_2(self) -> None:
        log = self._write("inc.log", _make_boot_log(COMPLETE_BASELINE[:-1]))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertFalse(data["evidence_valid"])
        self.assertTrue(data["anomalies"]["incomplete_boot"])

    def test_missing_timestamps_not_fabricated(self) -> None:
        log = self._write("nots.log", _make_boot_log([
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", None),
            ("BOOT_COMPLETE", "SUCCEEDED", None),
        ]))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertIsNone(data["milestones_ms"]["total_boot"])
        self.assertEqual(data["anomalies"]["missing_timestamps"], ["BOOT_COMPLETE", "BOOT_KERNEL_ENTRY"])

    def test_unsuccessful_stage_rejected(self) -> None:
        log = self._write("fail.log", _make_boot_log([
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_MEMORY_READY", "FAILED", 5_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 10_000_000),
        ]))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertFalse(data["evidence_valid"])
        self.assertEqual(data["anomalies"]["unsuccessful_stages"][0]["stage"], "BOOT_MEMORY_READY")

    def test_duplicate_markers_detected(self) -> None:
        log = self._write("dup.log", _make_boot_log([
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_MEMORY_READY", "SUCCEEDED", 5_000_000),
            ("BOOT_MEMORY_READY", "SUCCEEDED", 6_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 10_000_000),
        ]))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertEqual(data["anomalies"]["duplicate_markers"], ["BOOT_MEMORY_READY"])

    def test_decreasing_timestamps_detected(self) -> None:
        log = self._write("dec.log", _make_boot_log([
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 10_000_000),
            ("BOOT_MEMORY_READY", "SUCCEEDED", 5_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 20_000_000),
        ]))
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertEqual(len(data["anomalies"]["decreasing_timestamps"]), 1)

    def test_incompatible_metadata_warns(self) -> None:
        base = self._write("b.log", _make_boot_log(COMPLETE_BASELINE, "[BH-DIAG] BOOT_META arch=x86_64 cpus=4"))
        cand = self._write("c.log", _make_boot_log(COMPLETE_BASELINE, "[BH-DIAG] BOOT_META arch=arm64 cpus=1"))
        rc, out, _ = self._run(["compare", str(base), str(cand), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        self.assertTrue(any("arch" in w for w in diff["warnings"]))
        self.assertTrue(any("cpus" in w for w in diff["warnings"]))

    def test_faster_and_slower_candidate_and_thresholds(self) -> None:
        base = self._write("base.log", _make_boot_log(COMPLETE_BASELINE))
        faster_stages = [
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_MEMORY_READY", "SUCCEEDED", 3_000_000),
            ("BOOT_SCHEDULER_READY", "SUCCEEDED", 6_000_000),
            ("BOOT_USERSPACE_REACHED", "SUCCEEDED", 12_000_000),
            ("BOOT_SERVICE_HANDOFF", "SUCCEEDED", 18_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 21_000_000),
        ]
        slower_stages = [
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_MEMORY_READY", "SUCCEEDED", 5_000_000),
            ("BOOT_SCHEDULER_READY", "SUCCEEDED", 25_000_000),
            ("BOOT_USERSPACE_REACHED", "SUCCEEDED", 35_000_000),
            ("BOOT_SERVICE_HANDOFF", "SUCCEEDED", 45_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 61_000_000),
        ]
        faster = self._write("fast.log", _make_boot_log(faster_stages))
        slower = self._write("slow.log", _make_boot_log(slower_stages))

        rc_fast, out_fast, _ = self._run(["compare", str(base), str(faster), "--max-boot-growth-ms", "5", "--format", "json"])
        self.assertEqual(rc_fast, 0)
        self.assertEqual(json.loads(out_fast)["milestones"]["total_boot"]["delta_ms"], -20.0)

        rc_slow_boot, out_slow, _ = self._run(["compare", str(base), str(slower), "--max-boot-growth-ms", "10", "--format", "json"])
        self.assertEqual(rc_slow_boot, 1)
        self.assertEqual(json.loads(out_slow)["milestones"]["total_boot"]["delta_ms"], 20.0)

        rc_slow_stage, _, _ = self._run(["compare", str(base), str(slower), "--max-stage-growth-ms", "5"])
        self.assertEqual(rc_slow_stage, 1)

    def test_zero_baseline_duration_handled_safely(self) -> None:
        zero_stages = [
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 1_000_000),
        ]
        cand_stages = [
            ("BOOT_KERNEL_ENTRY", "SUCCEEDED", 1_000_000),
            ("BOOT_COMPLETE", "SUCCEEDED", 5_000_000),
        ]
        base = self._write("z.log", _make_boot_log(zero_stages))
        cand = self._write("c.log", _make_boot_log(cand_stages))
        rc, out, _ = self._run(["compare", str(base), str(cand), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        self.assertEqual(diff["milestones"]["total_boot"]["delta_ms"], 4.0)
        self.assertIsNone(diff["milestones"]["total_boot"]["delta_percent"])

    def test_deterministic_json_output(self) -> None:
        log = self._write("ok.log", _make_boot_log(COMPLETE_BASELINE))
        rc1, out1, _ = self._run(["analyze", str(log), "--format", "json"])
        rc2, out2, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(rc2, 0)
        self.assertEqual(out1, out2)

    def test_fatal_panic_after_completion_invalidates_timing_evidence(self) -> None:
        log = self._write("panic_after.log", _make_boot_log(COMPLETE_BASELINE) +
                          "PANIC: Translation fault after boot\n")
        rc, out, _ = self._run(["analyze", str(log), "--format", "json"])
        self.assertEqual(rc, 2)
        data = json.loads(out)
        self.assertFalse(data["evidence_valid"])
        self.assertTrue(data["anomalies"]["fatal_evidence"])


if __name__ == "__main__":
    unittest.main()
