import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.run_arch_comparison import (ARCHS, format_markdown, parse_costs, parse_linux_bench,
                                             parse_memory_kib)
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
