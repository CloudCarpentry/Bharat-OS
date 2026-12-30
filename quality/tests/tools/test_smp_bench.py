import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.run_smp_bench import (
    TARGETS, as_table, counting_instructions, join_tails, parse_output, parse_sizes, parse_tails, summarize, with_cpus)


class SmpBenchTest(unittest.TestCase):
    def test_reads_program_and_kernel_lines(self):
        result = parse_output("boot\nSMP_BENCH: program_on_cpu0.syscall.at_home 1 2 9\r\n"
                              "SMP_BENCH: kernel.yield 3 4 5\nSMP_BENCH: COMPLETE\n")
        self.assertEqual(result, {"program_on_cpu0.syscall.at_home": (1, 2, 9),
                                  "kernel.yield": (3, 4, 5)})

    def test_refuses_output_that_proves_nothing(self):
        line = "SMP_BENCH: kernel.yield 3 4 5\n"
        for output in ("", "SMP_BENCH: COMPLETE\n", line + line,
                       "SMP_BENCH: kernel.yield 5 4 3\n",
                       line + "SMP_BENCH: NOT_MEASURED kernel.cap_fetch.other_cpu\n",
                       line + "SMP_BENCH: INCOMPLETE\n",
                       line + "SCHED: CPU 1 does not answer\n"):
            with self.subTest(output=output), self.assertRaises(ValueError):
                parse_output(output)

    def test_refuses_programs_that_disturb_the_kernel_part(self):
        with self.assertRaises(ValueError):
            parse_output("SMP_BENCH: kernel.yield 3 4 5\n"
                         "SMP_BENCH: program_on_cpu0.syscall.away 1 2 3\n")

    def test_joins_boots(self):
        boots = [{"kernel.yield": (1, 5, 9)}, {"kernel.yield": (2, 3, 20)},
                 {"kernel.yield": (2, 4, 6)}]
        self.assertEqual(summarize(boots)["kernel.yield"],
                         {"min_ns": 1, "median_ns": 4, "median_of_boots_ns": [5, 3, 4],
                          "max_ns": 20})
        with self.assertRaises(ValueError):
            summarize([{"kernel.yield": (1, 2, 3)}, {"kernel.clock": (1, 2, 3)}])

    def test_table_marks_what_one_cpu_cannot_do(self):
        def result(cpus, names):
            return {"target": "t", "cpus": cpus,
                    "operations": summarize([{name: (1000, 2000, 3000)} for name in names])}
        table = as_table([result(1, ["a"]), {"target": "t", "cpus": 4, "operations":
                          summarize([{"a": (1000, 2000, 3000), "b": (1000, 2500, 3000)}])}])
        self.assertIn("| Operation (µs) | 1 CPU | 4 CPUs |", table)
        self.assertIn("| `b` | - | 2.5 (2.5 to 2.5) |", table)

    def test_reads_sizes(self):
        sizes = parse_sizes("SMP_BENCH_SIZE: kernel.thread.stack 16384\r\nSMP_BENCH: kernel.yield 1 2 3\n")
        self.assertEqual(sizes, {"kernel.thread.stack": 16384})
        table = as_table([{"target": "t", "cpus": 4, "sizes": sizes,
                           "operations": summarize([{"a": (1, 2, 3)}])}])
        self.assertIn("| `kernel.thread.stack` | 16384 |", table)

    def test_joins_the_times_of_single_operations(self):
        line = "SMP_BENCH_TAIL: kernel.yield 201 {} 5 9\nSMP_BENCH: kernel.yield 1 3 9\n"
        boots = [parse_tails(line.format(p50)) for p50 in (2, 4, 3)]
        self.assertEqual(boots[0], {"kernel.yield": (201, 2, 5, 9)})
        self.assertEqual(parse_output(line.format(2)), {"kernel.yield": (1, 3, 9)})
        tails = join_tails(boots)
        self.assertEqual(tails, {"kernel.yield": {"samples": 201, "p50_ns": 3, "p95_ns": 5,
                                                  "p99_ns": 9}})
        table = as_table([{"target": "t", "cpus": 4, "tails": tails,
                           "operations": summarize([{"kernel.yield": (1, 3, 9)}])}])
        self.assertIn("| `kernel.yield` | 201 | 0.0 | 0.0 | 0.0 | 0.0 |", table)

    def test_sets_the_number_of_cpus(self):
        self.assertEqual(with_cpus(["qemu", "-smp", "4", "-m", "1G"], 1),
                         ["qemu", "-smp", "1", "-m", "1G"])

    def test_counts_instructions_without_an_accelerator(self):
        self.assertEqual(counting_instructions(["qemu", "-accel", "tcg,thread=multi", "-m", "1G"]),
                         ["qemu", "-m", "1G", "-icount", "shift=0,sleep=off"])

    def test_targets_exist(self):
        for name in TARGETS:
            text = (REPO / "delivery/targets/qemu" / f"{name}.yaml").read_text()
            self.assertIn("BHARAT_SMP_BENCHMARK: ON", text)


if __name__ == "__main__":
    unittest.main()
