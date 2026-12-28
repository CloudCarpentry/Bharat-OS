import json
import sys
import tempfile
import unittest
from pathlib import Path

import yaml

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.run_arch_comparison import (
    ARCHS,
    CONFIG_BY_ID,
    CONFIG_IDS,
    build_actual_linux_qemu_cmd,
    build_rtos_qemu_cmd,
    find_rtos_image,
    format_markdown,
    merge_reports,
    parse_costs,
    parse_linux_bench,
    parse_memory_kib,
    parse_rtos_bench,
    parse_tails,
    select_configs,
    summarize_boot_metrics,
)
from tools.bench.run_bench_diff import NEEDS_SEVERAL_CPUS, as_table, compare, judge

LOG = """LINUX_BENCH_TAIL: thread_start_and_join 1000 130.00 180.50 260.00
LINUX_BENCH_COST: thread_start_and_join 2100 0 4200 21 2100 -1
LINUX_BENCH: thread_start_and_join 138.60
LINUX_BENCH_MEMORY: 17144
LINUX_BENCH: DONE
"""


class LinuxBenchCostTest(unittest.TestCase):
    def test_counts_are_for_one_operation(self):
        self.assertEqual(parse_costs(LOG), {"thread_start_and_join": {
            "faults": 0.0, "waits": 2.0, "preempts": 0.01, "moves": 1.0, "flushes": None}})
        self.assertEqual(parse_memory_kib(LOG), 17144)
        self.assertEqual(parse_linux_bench(LOG), {"thread_start_and_join": 138.6})
        self.assertEqual(parse_tails(LOG), {"thread_start_and_join": {
            "samples": 1000, "p50": 130.0, "p95": 180.5, "p99": 260.0}})

    def test_old_logs_have_no_counts(self):
        text = "LINUX_BENCH: yield 2.00\n"
        self.assertEqual(parse_costs(text), {})
        self.assertIsNone(parse_memory_kib(text))

    def test_puts_the_three_systems_side_by_side(self):
        entry = {"status": "PASS", "metrics": {**parse_linux_bench(LOG), "signal_to_itself": 37.5},
                 "costs": parse_costs(LOG), "tails": parse_tails(LOG), "most_memory_kib": 17144}
        report = {"host": "x", "commit": "y",
                  "bharat_native": {"x86_64": {"status": "PASS", "operations": {
                      "program_on_cpu0.thread_start_and_join.same_cpu": {"median_ns": 130000}},
                      "tails": {"program_on_cpu0.thread_start_and_join.same_cpu": {
                          "samples": 201, "p50_ns": 131000, "p95_ns": 140000, "p99_ns": 150000}}}},
                  "bharat_linux_personality": {"x86_64": entry},
                  "actual_linux": {"x86_64": {"status": "PASS",
                                              "metrics": {"thread_start_and_join": 681.0}}}}
        text = format_markdown(report)
        self.assertIn("| `thread_start_and_join` | 130.00 | 138.60 | 681.00 | 0.0 / - | 2.0 / - |",
                      text)
        self.assertIn("| `thread_start_and_join` | 131.0 / 140.0 / 150.0 | 130.0 / 180.5 / 260.0 | - |"
                      " 201 / 1000 / - |", text)
        # What the native interface cannot do is said, and nothing else is put in its place
        self.assertIn("| `signal_to_itself` | unsupported | 37.50 | - |", text)
        self.assertIn("- `signal_to_itself`: unsupported: the native interface has no notification",
                      text)
        self.assertEqual(text.count("### x86_64"), 1)
        for arch in ARCHS[1:]:
            self.assertNotIn(f"### {arch}\n", text)

    def test_matrix_covers_mmu_full_mmu_lite_and_mpu(self):
        self.assertEqual(
            CONFIG_IDS,
            [
                "x86_64-mmu-full",
                "arm64-mmu-full",
                "riscv64-mmu-full",
                "arm32-mmu-lite",
                "arm32-mpu",
                "riscv32-mmu-lite",
                "riscv32-mpu",
            ],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(archs=["arm32"])],
            ["arm32-mmu-lite", "arm32-mpu"],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(archs=["riscv32"])],
            ["riscv32-mmu-lite", "riscv32-mpu"],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(memory_models=["mpu"])],
            ["arm32-mpu", "riscv32-mpu"],
        )
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].cpus, 2)
        self.assertEqual(CONFIG_BY_ID["riscv32-mmu-lite"].cpus, 4)

    def test_qemu_command_uses_windows_and_linux_headless_flags(self):
        cfg = CONFIG_BY_ID["x86_64-mmu-full"]
        win_cmd = build_actual_linux_qemu_cmd(
            cfg, Path("vmlinuz-x86_64"), Path("initrd"), "qemu-system-x86_64", windows=True
        )
        linux_cmd = build_actual_linux_qemu_cmd(
            cfg, Path("vmlinuz-x86_64"), Path("initrd"), "qemu-system-x86_64", windows=False
        )
        self.assertIn("-display", win_cmd)
        self.assertIn("none", win_cmd)
        self.assertIn("-serial", win_cmd)
        self.assertNotIn("-nographic", win_cmd)
        self.assertIn("-nographic", linux_cmd)

    def test_format_markdown_supports_config_ids(self):
        report = {
            "host": "Windows AMD64",
            "commit": "abc123",
            "qemu": "QEMU emulator version 11.2.0",
            "bharat_native": {
                "arm32-mpu": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 2500}},
                },
                "riscv32-mmu-lite": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 3100}},
                },
            },
            "bharat_linux_personality": {
                "arm32-mpu": {"status": "UNSUPPORTED (no arm32 MPU Linux personality)"},
                "riscv32-mmu-lite": {"status": "UNSUPPORTED (no riscv32 Linux personality)"},
            },
            "actual_linux": {
                "arm32-mpu": {"status": "BLOCKED: missing Linux kernel"},
                "riscv32-mmu-lite": {"status": "BLOCKED: missing Linux kernel"},
            },
        }
        md = format_markdown(report)
        self.assertIn("| `arm32-mpu` | `arm32` | `mpu` | 2 | PASS |", md)
        self.assertIn("| `riscv32-mmu-lite` | `riscv32` | `mmu-lite` | 4 | PASS |", md)
        self.assertIn("| Kernel: yield | 2.50 | 3.10 |", md)

    def test_mpu_configs_use_rtos_comparison_peer(self):
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].comparison_os, "rtos")
        self.assertEqual(CONFIG_BY_ID["riscv32-mpu"].comparison_os, "rtos")
        for cid in ("x86_64-mmu-full", "arm64-mmu-full", "riscv64-mmu-full", "arm32-mmu-lite", "riscv32-mmu-lite"):
            self.assertEqual(CONFIG_BY_ID[cid].comparison_os, "linux")

    def test_rtos_parsing_command_and_markdown_table(self):
        rtos_log = "RTOS_BENCH: yield 1.40\nRTOS_BENCH: thread_run.same_cpu 120.50\nRTOS_BENCH: DONE\n"
        parsed = parse_rtos_bench(rtos_log)
        self.assertEqual(parsed, {"yield": 1.4, "thread_run.same_cpu": 120.5})
        with self.assertRaises(ValueError):
            parse_rtos_bench("RTOS_BENCH: FAILED timeout\n")

        cfg = CONFIG_BY_ID["arm32-mpu"]
        cmd = build_rtos_qemu_cmd(cfg, Path("zephyr-arm32-mpu.elf"), "qemu-system-arm", windows=False)
        self.assertIn("-kernel", cmd)
        self.assertNotIn("-initrd", cmd)
        self.assertIn("mps3-an536", cmd)
        self.assertIn("cortex-r52", cmd)

        with tempfile.TemporaryDirectory() as tmp:
            img = Path(tmp) / "zephyr-arm32-mpu.elf"
            img.write_bytes(b"\x7fELF")
            found = find_rtos_image(Path(tmp), cfg, rtos_kind="auto")
            self.assertEqual(found, ("zephyr", img))

        report = {
            "host": "Linux x86_64",
            "commit": "abc123",
            "qemu": "QEMU emulator version 10.0.0",
            "bharat_native": {
                "arm32-mpu": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 2000}},
                },
            },
            "bharat_linux_personality": {
                "arm32-mpu": {"status": "UNSUPPORTED (no arm32 MPU Linux personality)"},
            },
            "actual_linux": {
                "arm32-mpu": {"status": "UNSUPPORTED (MPU target: compare against RTOS (Zephyr / FreeRTOS / RTEMS))"},
            },
            "rtos_comparison": {
                "arm32-mpu": {
                    "status": "PASS",
                    "rtos_kind": "zephyr",
                    "metrics": {"yield": 4.0},
                },
            },
        }
        md = format_markdown(report)
        self.assertIn("## Lower-Hardware MPU Comparison (Bharat-OS Native vs. RTOS)", md)
        self.assertIn("| `yield` | 2.00 | 4.00 | 2.00× |", md)
        self.assertIn("RTOS Peer (QEMU)", md)

    def test_summarize_boot_metrics_and_merge_reports(self):
        medians, stats = summarize_boot_metrics([
            {"syscall.getpid": 1.0, "yield": 2.0},
            {"syscall.getpid": 1.5, "yield": 2.5},
            {"syscall.getpid": 2.0, "yield": 3.0},
        ])
        self.assertEqual(medians["syscall.getpid"], 1.5)
        self.assertEqual(stats["syscall.getpid"]["boots"], 3)
        self.assertEqual(stats["syscall.getpid"]["min"], 1.0)
        self.assertEqual(stats["syscall.getpid"]["max"], 2.0)
        self.assertGreaterEqual(stats["syscall.getpid"]["p95"], 1.5)

        with tempfile.TemporaryDirectory() as tmp:
            p1 = Path(tmp) / "a.json"
            p2 = Path(tmp) / "b.json"
            p1.write_text(json.dumps({
                "host": "Linux x86_64",
                "commit": "deadbeef",
                "qemu": "QEMU 10.0",
                "bharat_native": {"x86_64-mmu-full": {"status": "PASS"}},
                "kernel_manifest": {"x86_64": {"kernel_file": "vmlinuz-x86_64", "package": "linux-image", "version": "6.12", "status": "OK"}},
            }), encoding="utf-8")
            p2.write_text(json.dumps({
                "bharat_native": {"arm32-mpu": {"status": "PASS"}},
                "rtos_comparison": {"arm32-mpu": {"status": "BLOCKED: missing RTOS image"}},
            }), encoding="utf-8")
            merged = merge_reports([p1, p2])
            self.assertIn("x86_64-mmu-full", merged["bharat_native"])
            self.assertIn("arm32-mpu", merged["bharat_native"])
            self.assertIn("arm32-mpu", merged["rtos_comparison"])
            self.assertIn("x86_64", merged["kernel_manifest"])

    def test_manual_benchmark_ci_workflow_is_valid(self):
        wf_path = REPO / ".github/workflows/benchmark-comparison.yml"
        self.assertTrue(wf_path.is_file(), "missing manual benchmark CI workflow")
        wf = yaml.safe_load(wf_path.read_text(encoding="utf-8"))
        # YAML 1.1 loads bare `on:` as boolean True
        triggers = wf.get("on", wf.get(True, {}))
        self.assertIn("workflow_dispatch", triggers)
        self.assertNotIn("pull_request", triggers)
        self.assertNotIn("push", triggers)
        inputs = triggers["workflow_dispatch"]["inputs"]
        for key in ("phase", "profile", "boots", "timeout", "fetch_linux_kernels", "rtos_kind"):
            self.assertIn(key, inputs)
        for job in ("plan-matrix", "benchmark", "aggregate-report"):
            self.assertIn(job, wf["jobs"])


class BenchDiffTest(unittest.TestCase):
    def test_a_loss_is_larger_than_the_limit_in_every_boot(self):
        self.assertEqual(judge([125, 130, 128], [644, 671, 650], 1.3), "slower")
        self.assertEqual(judge([644, 671, 650], [125, 130, 128], 1.3), "faster")
        self.assertEqual(judge([100, 100, 100], [120, 121, 122], 1.3), "")
        # One boot of the new version was as fast as the old one
        self.assertEqual(judge([100, 101, 102], [101, 140, 150], 1.3), "")

    def test_compares_only_what_both_measured(self):
        result = compare([{"a": 1.0, "gone": 1.0}], [{"a": 2.0, "new": 1.0}], 1.3)
        self.assertEqual(list(result), ["a"])
        self.assertEqual(result["a"]["verdict"], "slower")
        self.assertIn("| `a` | 1.00 | 2.00 | 2.00 | slower |", as_table("x", result))

    def test_instructions_are_counted_where_one_cpu_is_enough(self):
        for name in ("yield", "syscall.getpid", "program_on_cpu1.ipc_round_trip.at_home",
                     "kernel.thread_run.same_cpu"):
            self.assertIsNone(NEEDS_SEVERAL_CPUS.search(name), name)
        for name in ("kernel.thread_run.other_cpu", "kernel.load.thread_move.cpus_4",
                     "program_on_cpu0.syscall.away", "compute_and_call.threads_4"):
            self.assertIsNotNone(NEEDS_SEVERAL_CPUS.search(name), name)

    def test_nothing_measured_is_no_loss(self):
        self.assertEqual(judge([0.0], [0.0], 1.3), "")


if __name__ == "__main__":
    unittest.main()
