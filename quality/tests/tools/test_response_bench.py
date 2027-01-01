import sys
import tempfile
import unittest
from pathlib import Path

import yaml

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.run_response_bench import (
    HOLDS, PHASES, REQUESTS, TAKEN, TARGETS, WITHOUT_PERIODS, as_table, join_holds, parse_response, place,
    with_changes)
from tools.bench.run_smp_bench import join_tails, summarize


def guest(periods=True, largest=900, longest=5000):
    """What one boot prints when all is well"""
    lines = ["RT_RUNTIME: STABLE", "RESPONSE_BENCH_LOAD: cpus 14"]
    for phase in PHASES:
        for wait in ("wake", "period") if periods else ("wake",):
            lines += [f"SMP_BENCH: program_on_cpu1.{wait}.{phase} 10 20 {largest}",
                      f"SMP_BENCH_TAIL: program_on_cpu1.{wait}.{phase} 1000 20 30 40"]
        if periods:
            lines.append(f"RESPONSE_BENCH_MISSED: {phase} 2")
    for request in REQUESTS:
        lines += [f"SMP_BENCH: program_on_cpu1.{request} 10 20 {largest}",
                  f"SMP_BENCH_TAIL: program_on_cpu1.{request} 200 20 30 40"]
    lines += [f"RESPONSE_BENCH_HOLD: {kind} 100 1 2 3 {longest} 1010" for kind in HOLDS]
    lines += [f"RESPONSE_BENCH_HOLD: {kind} 100 1 2 3 4000 0" for kind in TAKEN]
    return "\r\n".join([*lines, "RESPONSE_BENCH: COMPLETE", ""])


class ResponseBenchTest(unittest.TestCase):
    def test_reads_a_complete_boot(self):
        result = parse_response(guest(), periods=True)
        self.assertEqual(result["loaded_cpus"], [1, 2, 3])
        self.assertEqual(result["missed"], dict.fromkeys(PHASES, 2))
        self.assertEqual(result["tails"]["program_on_cpu1.period.loaded"], (1000, 20, 30, 40))
        self.assertEqual(result["holds"]["lock_held"]["where"], 0x1010)
        self.assertEqual(len(parse_response(guest(periods=False), periods=False)["tails"]),
                         len(PHASES) + len(REQUESTS))

    def test_refuses_a_boot_that_does_not_show_everything(self):
        whole = guest()
        broken = {
            "not finished": whole.replace("RESPONSE_BENCH: COMPLETE", ""),
            "failed": whole.replace("RESPONSE_BENCH: COMPLETE", "RESPONSE_BENCH: FAILED 105 0"),
            "a CPU stopped": whole + "SCHED: CPU 1 does not answer\n",
            "no load": whole.replace("cpus 14", "cpus 0"),
            "no load beside the measured program": whole.replace("cpus 14", "cpus 12"),
            "no result of a phase": whole.replace("SMP_BENCH_TAIL: program_on_cpu1.wake.loaded", "x"),
            "no request to a service": whole.replace("SMP_BENCH_TAIL: program_on_cpu1.request.same_cpu.middle", "x"),
            "no recorder": whole.replace("RESPONSE_BENCH_HOLD: lock_held", "x"),
            "nothing recorded": whole.replace("lock_held 100 1 2 3 5000", "lock_held 0 0 0 0 0"),
            "times out of order": whole.replace("lock_held 100 1 2 3 5000", "lock_held 100 1 9 3 5000"),
            "no tick recorded": whole.replace("tick 100 1 2 3 4000", "tick 0 0 0 0 0"),
            "nobody used up a budget": whole.replace("over_budget 100 1 2 3 4000", "over_budget 0 0 0 0 0"),
            "missed periods not counted": whole.replace("MISSED: quiet", "x"),
        }
        for reason, output in broken.items():
            with self.subTest(reason), self.assertRaises(ValueError):
                parse_response(output, periods=True)
        with self.assertRaises(ValueError):
            parse_response(guest(periods=False), periods=True)

    def test_no_device_and_no_budgets_are_no_failure(self):
        none = guest(periods=False).replace("device 100 1 2 3 4000", "device 0 0 0 0 0").replace(
            "over_budget 100 1 2 3 4000", "over_budget 0 0 0 0 0").replace(
            "event 100 1 2 3 4000", "event 0 0 0 0 0")
        self.assertEqual(parse_response(none, periods=False)["holds"]["over_budget"]["samples"], 0)

    def test_keeps_the_longest_of_all_boots_and_where_it_was(self):
        first = parse_response(guest(longest=7000).replace("7000 1010", "7000 1024"), periods=True)
        second = parse_response(guest(longest=6000), periods=True)
        joined = join_holds([first, second], [(0x1000, "take"), (0x1020, "give")])
        self.assertEqual(joined["lock_held"]["longest_ns"], 7000)
        self.assertEqual(joined["lock_held"]["longest_in"], "give")
        self.assertEqual(joined["lock_held"]["samples"], 200)

    def test_names_what_held_the_longest(self):
        symbols = [(0x1000, "take"), (0x1020, "__wrap_trap_handle")]
        self.assertEqual(place("lock_held", 0x101f, symbols), "take")
        self.assertEqual(place("lock_held", 0x10, symbols), "0x10")
        self.assertEqual(place("interrupts_off", 0x1030, symbols), "a whole visit to the kernel")
        self.assertEqual(place("in_kernel", 57, symbols), "system call 57")
        self.assertEqual(place("in_kernel", 0x1000, symbols), "an interrupt")
        self.assertEqual(place("in_kernel", 0x10012, symbols), "capability operation 18")

    def test_another_load_is_another_target(self):
        name = "arm64_rtos_response_bench"
        with tempfile.TemporaryDirectory() as output:
            path = with_changes(name, Path(output), ([1, 3], 16384))
            changed = yaml.safe_load(path.read_text(encoding="utf-8"))
            path = with_changes(name, Path(output), requests="urgent")
            urgent = yaml.safe_load(path.read_text(encoding="utf-8"))
            path = with_changes(name, Path(output), requests="caller_pays")
            pays = yaml.safe_load(path.read_text(encoding="utf-8"))
        original = yaml.safe_load(
            (REPO / f"delivery/targets/qemu/{name}.yaml").read_text(encoding="utf-8"))
        self.assertNotEqual(changed["name"], original["name"])  # and so another build directory
        switches = changed["build"]["cmake_defs"]
        self.assertEqual(switches.pop("BHARAT_RESPONSE_LOAD_CPUS"), "10")
        self.assertEqual(switches.pop("BHARAT_RESPONSE_LOAD_KIB"), "16384")
        self.assertEqual({**changed, "name": name}, original)
        self.assertNotIn(urgent["name"], (name, changed["name"]))
        self.assertEqual(urgent["build"]["cmake_defs"].pop("BHARAT_IPC_URGENT_REQUESTS"), "ON")
        self.assertEqual({**urgent, "name": name}, original)
        self.assertNotIn(pays["name"], (name, urgent["name"]))
        for option in ("BHARAT_IPC_URGENT_REQUESTS", "BHARAT_IPC_CALLER_PAYS"):
            self.assertEqual(pays["build"]["cmake_defs"].pop(option), "ON")
        self.assertEqual({**pays, "name": name}, original)

    def test_table_shows_every_profile_and_not_the_disturbed_times(self):
        results = []
        for name, profile in TARGETS.items():
            periods = name not in WITHOUT_PERIODS
            boot = parse_response(guest(periods), periods)
            results.append({
                "target": name, "profile": profile, "loaded_cpus": boot["loaded_cpus"],
                "operations": summarize([boot["operations"]]), "tails": join_tails([boot["tails"]]),
                "missed": boot["missed"], "holds": join_holds([boot], [])})
        table = as_table(results)
        for profile in TARGETS.values():
            self.assertIn(f"| {profile} | Woken by another CPU | on CPUs 1, 2, 3 |", table)
            self.assertIn(f"| {profile} | another CPU | nothing | 0.0 | 0.0 | 0.0 | 0.9 |", table)
        self.assertNotIn("recorded", table)
        self.assertNotIn("General purpose | Start of a period", table)
        self.assertIn("Real time: 2 alone, 2 beside other programs", table)

    def test_targets_are_four_cpu_benchmarks_of_the_three_profiles(self):
        profiles = []
        for name in TARGETS:
            text = (REPO / f"delivery/targets/qemu/{name}.yaml").read_text(encoding="utf-8")
            self.assertIn("BHARAT_RESPONSE_BENCHMARK: ON", text)
            self.assertIn("smp: 4", text)
            profiles += [line.split()[1] for line in text.splitlines()
                         if line.startswith("execution_profile:")]
        self.assertEqual(sorted(profiles), ["gp", "mix", "rt"])


if __name__ == "__main__":
    unittest.main()
