import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.run_arch_comparison import (
    ARCHS,
    CONFIG_BY_ID,
    CONFIG_IDS,
    build_actual_linux_qemu_cmd,
    format_markdown,
    parse_costs,
    parse_linux_bench,
    parse_memory_kib,
    select_configs,
)
from tools.bench.run_bench_diff import as_table, compare, judge

LOG = """LINUX_BENCH_COST: thread_start_and_join 2100 0 4200 21 2100 -1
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

    def test_old_logs_have_no_counts(self):
        text = "LINUX_BENCH: yield 2.00\n"
        self.assertEqual(parse_costs(text), {})
        self.assertIsNone(parse_memory_kib(text))

    def test_puts_the_three_systems_side_by_side(self):
        entry = {"status": "PASS", "metrics": parse_linux_bench(LOG), "costs": parse_costs(LOG),
                 "most_memory_kib": 17144}
        report = {"host": "x", "commit": "y",
                  "bharat_native": {"x86_64": {"status": "PASS", "operations": {
                      "program_on_cpu0.thread_start_and_join.same_cpu": {"median_ns": 130000}}}},
                  "bharat_linux_personality": {"x86_64": entry},
                  "actual_linux": {"x86_64": {"status": "PASS",
                                              "metrics": {"thread_start_and_join": 681.0}}}}
        text = format_markdown(report)
        self.assertIn("| `thread_start_and_join` | 130.00 | 138.60 | 681.00 | 0.0 / - | 2.0 / - |",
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

    def test_nothing_measured_is_no_loss(self):
        self.assertEqual(judge([0.0], [0.0], 1.3), "")


if __name__ == "__main__":
    unittest.main()
