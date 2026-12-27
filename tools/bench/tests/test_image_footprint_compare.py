import contextlib
import copy
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
TOOLS_DIR = REPO / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from bench.image_footprint_compare import (  # noqa: E402
    ImageReportError,
    compare_reports,
    format_comparison_text,
    main,
    validate_report,
)

SCRIPT = REPO / "tools" / "bench" / "image_footprint_compare.py"


def make_report(
    *,
    target="arm64_industrial_monitor_headless",
    pack="industrial/monitor",
    product="Industrial Monitor",
    architecture="arm64",
    board="qemu-virt-arm64",
    cpus=1,
    memory_model="MMU_LITE",
    pack_result_sha256="a" * 64,
    simulated_board=True,
    part_sizes=None,
    cpu_stacks_bytes=16384,
    programs=None,
    size_budget=None,
    problems=None,
    qualification="PASSED_IN_SIMULATION",
    validation=None,
    acceptance=None,
    simulation_status="PASSED",
    hardware_status="NOT_TESTED",
    safety_certification="NOT_ASSESSED",
    not_measured=None,
):
    if part_sizes is None:
        part_sizes = {
            "core_kernel": {"file_bytes": 120000, "ram_bytes": 200000},
            "linker": {"file_bytes": 4000, "ram_bytes": 8000},
            "serial_pl011": {"file_bytes": 6000, "ram_bytes": 7000},
        }
    if programs is None:
        programs = {
            "services/rt_init": {
                "file_bytes": 32000,
                "ram_bytes": 48000,
                "user_stack_bytes": 16384,
                "kernel_stack_bytes": 8192,
            },
            "services/rt_task": {
                "file_bytes": 24000,
                "ram_bytes": 32000,
                "user_stack_bytes": 16384,
                "kernel_stack_bytes": 8192,
            },
        }
    if size_budget is None:
        size_budget = {
            "kernel_file_kib": 512,
            "kernel_ram_kib": 2048,
            "ram_kib": 65536,
        }
    if problems is None:
        problems = []
    if validation is None:
        validation = {
            "boot": "PASS",
            "excluded_parts_absent": "PASS",
            "size_budget": "PASS",
        }
    if acceptance is None:
        acceptance = {
            "rt_task": {
                "lines": ["RT_PROGRAMS: RUNNING"],
                "result": "PASS",
            }
        }
    if not_measured is None:
        not_measured = {
            "dma": "drivers allocate it at run time, and the kernel does not report it yet",
            "allocated_while_running": "page tables, kernel objects and memory that programs create",
        }

    kernel_file_bytes = sum(v["file_bytes"] for v in part_sizes.values())
    kernel_ram_bytes = sum(v["ram_bytes"] for v in part_sizes.values())
    programs_started_once_bytes = sum(
        p["ram_bytes"] + p["user_stack_bytes"] + p["kernel_stack_bytes"]
        for p in programs.values()
    )
    least_ram_bytes = kernel_ram_bytes + programs_started_once_bytes

    return {
        "target": target,
        "pack": pack,
        "product": product,
        "machine": {
            "architecture": architecture,
            "board": board,
            "cpus": cpus,
            "memory_model": memory_model,
        },
        "pack_result_sha256": pack_result_sha256,
        "simulated_board": simulated_board,
        "inventory": {
            "boot_modules": sorted(programs),
            "drivers": ["serial_pl011"],
            "kernel_facilities": ["core_kernel"],
        },
        "parts_absent": ["subsys_windows"],
        "parts_off_by_switch_only": [],
        "sizes": {
            "kernel_file_bytes": kernel_file_bytes,
            "kernel_ram_bytes": kernel_ram_bytes,
        },
        "part_sizes": part_sizes,
        "memory": {
            "kernel_image_bytes": kernel_file_bytes,
            "kernel_ram_bytes": kernel_ram_bytes,
            "cpu_stacks_bytes": cpu_stacks_bytes,
            "programs": programs,
            "programs_started_once_bytes": programs_started_once_bytes,
            "least_ram_bytes": least_ram_bytes,
            "not_measured": not_measured,
        },
        "size_budget": size_budget,
        "problems": problems,
        "validation": validation,
        "acceptance": acceptance,
        "qualification": qualification,
        "simulation_status": simulation_status,
        "hardware_status": hardware_status,
        "safety_certification": safety_certification,
    }


class ImageFootprintCompareTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.temp_dir.name)

    def tearDown(self):
        self.temp_dir.cleanup()

    def write_json(self, filename, data):
        path = self.root / filename
        path.write_text(json.dumps(data, indent=2), encoding="utf-8")
        return path

    def run_cli(self, argv):
        stdout = io.StringIO()
        stderr = io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = main(argv)
        return code, stdout.getvalue(), stderr.getvalue()

    def compare_json(self, base_data, cand_data, extra_args=None):
        base_path = self.write_json("baseline.json", base_data)
        cand_path = self.write_json("candidate.json", cand_data)
        args = [str(base_path), str(cand_path), "--format", "json"]
        if extra_args:
            args.extend(extra_args)
        code, stdout, stderr = self.run_cli(args)
        self.assertIn(code, (0, 1), stderr)
        return code, json.loads(stdout), stderr

    # 1. Valid matching image reports (including different pack hash allowed)
    def test_valid_matching_image_reports(self):
        base = make_report(pack_result_sha256="a" * 64)
        cand = make_report(pack_result_sha256="b" * 64)
        code, result, stderr = self.compare_json(base, cand)
        self.assertEqual(code, 0, stderr)
        self.assertTrue(result["compatibility"]["equivalent_comparison"])
        self.assertFalse(result["compatibility"]["pack_hash_match"])
        self.assertTrue(result["accounting"]["all_consistent"])
        for key in (
            "kernel_image_bytes",
            "kernel_ram_bytes",
            "cpu_stacks_bytes",
            "programs_started_once_bytes",
            "least_ram_bytes",
        ):
            self.assertEqual(result["totals"][key]["delta_bytes"], 0)
        self.assertEqual(result["added_components"], [])
        self.assertEqual(result["removed_components"], [])
        self.assertEqual(result["changed_programs"], [])
        # Ensure core_kernel and linker categories are preserved.
        by_name = {c["name"]: c for c in result["components"]}
        self.assertEqual(by_name["core_kernel"]["category"], "core_kernel")
        self.assertEqual(by_name["linker"]["category"], "linker")
        self.assertEqual(by_name["serial_pl011"]["category"], "component")

    # 2. Kernel file growth
    def test_kernel_file_growth(self):
        base = make_report()
        cand_parts = copy.deepcopy(base["part_sizes"])
        cand_parts["core_kernel"]["file_bytes"] += 4096
        cand = make_report(part_sizes=cand_parts)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(result["totals"]["kernel_image_bytes"]["delta_bytes"], 4096)
        self.assertEqual(result["kernel_sizes"]["kernel_file_bytes"]["delta_bytes"], 4096)
        self.assertEqual(result["largest_file_increases"][0]["name"], "core_kernel")
        self.assertEqual(result["largest_file_increases"][0]["file_delta_bytes"], 4096)

    # 3. Kernel RAM reduction
    def test_kernel_ram_reduction(self):
        base = make_report()
        cand_parts = copy.deepcopy(base["part_sizes"])
        cand_parts["serial_pl011"]["ram_bytes"] -= 2000
        cand = make_report(part_sizes=cand_parts)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(result["totals"]["kernel_ram_bytes"]["delta_bytes"], -2000)
        self.assertEqual(result["totals"]["least_ram_bytes"]["delta_bytes"], -2000)
        self.assertEqual(result["largest_ram_reductions"][0]["name"], "serial_pl011")
        self.assertEqual(result["largest_ram_reductions"][0]["ram_delta_bytes"], -2000)

    # 4. Component addition
    def test_component_addition(self):
        base = make_report()
        cand_parts = copy.deepcopy(base["part_sizes"])
        cand_parts["watchdog_timer"] = {"file_bytes": 3500, "ram_bytes": 4000}
        cand = make_report(part_sizes=cand_parts)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(len(result["added_components"]), 1)
        added = result["added_components"][0]
        self.assertEqual(added["name"], "watchdog_timer")
        self.assertEqual(added["status"], "added")
        self.assertIsNone(added["baseline_file_bytes"])
        self.assertEqual(added["candidate_file_bytes"], 3500)
        self.assertEqual(added["file_delta_bytes"], 3500)
        self.assertEqual(added["ram_delta_bytes"], 4000)

    # 5. Component removal
    def test_component_removal(self):
        base = make_report()
        cand_parts = copy.deepcopy(base["part_sizes"])
        del cand_parts["serial_pl011"]
        cand = make_report(part_sizes=cand_parts)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(len(result["removed_components"]), 1)
        removed = result["removed_components"][0]
        self.assertEqual(removed["name"], "serial_pl011")
        self.assertEqual(removed["status"], "removed")
        self.assertIsNone(removed["candidate_file_bytes"])
        self.assertEqual(removed["file_delta_bytes"], -6000)
        self.assertEqual(removed["ram_delta_bytes"], -7000)
        self.assertEqual(removed["file_delta_percent"], -100.0)

    # 6. Program addition
    def test_program_addition(self):
        base = make_report()
        cand_progs = copy.deepcopy(base["memory"]["programs"])
        cand_progs["services/sensor_mgr"] = {
            "file_bytes": 18000,
            "ram_bytes": 24000,
            "user_stack_bytes": 8192,
            "kernel_stack_bytes": 4096,
        }
        cand = make_report(programs=cand_progs)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(len(result["added_programs"]), 1)
        added = result["added_programs"][0]
        self.assertEqual(added["name"], "services/sensor_mgr")
        expected_prog_ram = 24000 + 8192 + 4096
        self.assertEqual(
            added["metrics"]["started_once_ram_bytes"]["candidate"],
            expected_prog_ram,
        )
        self.assertEqual(
            result["totals"]["programs_started_once_bytes"]["delta_bytes"],
            expected_prog_ram,
        )
        self.assertEqual(
            result["totals"]["least_ram_bytes"]["delta_bytes"],
            expected_prog_ram,
        )
        # Kernel RAM must stay unchanged when only a program is added.
        self.assertEqual(result["totals"]["kernel_ram_bytes"]["delta_bytes"], 0)

    # 7. User and kernel stack differences
    def test_user_and_kernel_stack_differences(self):
        base = make_report()
        cand_progs = copy.deepcopy(base["memory"]["programs"])
        cand_progs["services/rt_task"]["user_stack_bytes"] += 4096
        cand_progs["services/rt_task"]["kernel_stack_bytes"] += 2048
        cand = make_report(programs=cand_progs)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertEqual(len(result["changed_programs"]), 1)
        changed = result["changed_programs"][0]
        self.assertEqual(changed["name"], "services/rt_task")
        self.assertEqual(changed["metrics"]["user_stack_bytes"]["delta_bytes"], 4096)
        self.assertEqual(changed["metrics"]["kernel_stack_bytes"]["delta_bytes"], 2048)
        self.assertEqual(
            changed["metrics"]["started_once_ram_bytes"]["delta_bytes"], 6144
        )
        self.assertEqual(result["totals"]["least_ram_bytes"]["delta_bytes"], 6144)

    # 8. CPU stack double-count prevention
    def test_cpu_stack_double_count_prevention(self):
        # Case A: valid report where cpu_stacks_bytes is inside kernel_ram_bytes
        base = make_report(cpu_stacks_bytes=16384)
        cand_parts = copy.deepcopy(base["part_sizes"])
        cand_parts["core_kernel"]["ram_bytes"] += 16384
        cand = make_report(part_sizes=cand_parts, cpu_stacks_bytes=32768)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        self.assertTrue(result["accounting"]["all_consistent"])
        self.assertFalse(result["accounting"]["candidate"]["cpu_stack_double_counted"])
        # least_ram_bytes increases by 16384 (from kernel_ram_bytes), NOT 32768.
        self.assertEqual(result["totals"]["least_ram_bytes"]["delta_bytes"], 16384)

        # Case B: inconsistent report that erroneously double-counts cpu_stacks_bytes
        broken_cand = copy.deepcopy(cand)
        broken_cand["memory"]["least_ram_bytes"] += broken_cand["memory"]["cpu_stacks_bytes"]
        code2, result2, _ = self.compare_json(base, broken_cand)
        self.assertEqual(code2, 0)
        self.assertFalse(result2["accounting"]["all_consistent"])
        self.assertTrue(result2["accounting"]["candidate"]["cpu_stack_double_counted"])
        self.assertTrue(
            any("double-count" in w for w in result2["warnings"]),
            result2["warnings"],
        )

    # 9. Zero baseline values
    def test_zero_baseline_values(self):
        base_parts = {
            "core_kernel": {"file_bytes": 100000, "ram_bytes": 150000},
            "linker": {"file_bytes": 0, "ram_bytes": 0},
        }
        cand_parts = {
            "core_kernel": {"file_bytes": 100000, "ram_bytes": 150000},
            "linker": {"file_bytes": 512, "ram_bytes": 1024},
        }
        base = make_report(part_sizes=base_parts)
        cand = make_report(part_sizes=cand_parts)

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        linker = next(c for c in result["components"] if c["name"] == "linker")
        self.assertEqual(linker["file_delta_bytes"], 512)
        self.assertIsNone(linker["file_delta_percent"])
        self.assertEqual(linker["ram_delta_bytes"], 1024)
        self.assertIsNone(linker["ram_delta_percent"])
        text = format_comparison_text(result)
        self.assertIn("n/a (baseline is zero)", text)

    # 10. Missing measurements
    def test_missing_measurements_rejected(self):
        base = make_report()
        cand = make_report()
        del cand["memory"]["least_ram_bytes"]

        base_path = self.write_json("base.json", base)
        cand_path = self.write_json("cand.json", cand)
        code, stdout, stderr = self.run_cli([str(base_path), str(cand_path)])
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("least_ram_bytes", stderr)

        # Also reject null measurement rather than coercing to zero.
        cand_null = make_report()
        cand_null["part_sizes"]["core_kernel"]["ram_bytes"] = None
        with self.assertRaises(ImageReportError):
            validate_report(cand_null, label="candidate")

    # 11. Invalid negative values (and bool-as-int)
    def test_invalid_negative_and_boolean_values_rejected(self):
        base = make_report()
        cand_neg = make_report()
        cand_neg["part_sizes"]["core_kernel"]["file_bytes"] = -100

        base_path = self.write_json("base.json", base)
        cand_path = self.write_json("cand_neg.json", cand_neg)
        code, _, stderr = self.run_cli([str(base_path), str(cand_path)])
        self.assertEqual(code, 2)
        self.assertIn("non-negative integer", stderr)

        cand_bool = make_report()
        cand_bool["sizes"]["kernel_file_bytes"] = True
        with self.assertRaises(ImageReportError):
            validate_report(cand_bool, label="candidate")

    # 12. Malformed JSON
    def test_malformed_json_rejected(self):
        base_path = self.write_json("base.json", make_report())
        bad_path = self.root / "bad.json"
        bad_path.write_text("{not valid json", encoding="utf-8")

        code, stdout, stderr = self.run_cli([str(base_path), str(bad_path)])
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("malformed JSON", stderr)

    # 13. Different architecture or memory model
    def test_different_architecture_or_memory_model(self):
        base = make_report(architecture="arm64", memory_model="MMU_LITE")
        cand = make_report(architecture="riscv64", memory_model="MMU_FULL")

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        compat = result["compatibility"]
        self.assertFalse(compat["equivalent_comparison"])
        self.assertFalse(compat["architecture_match"])
        self.assertFalse(compat["memory_model_match"])
        self.assertEqual(compat["comparison_scope"], "descriptive_only_not_equivalent")
        self.assertTrue(
            any("not proven optimization improvements" in w for w in result["warnings"])
        )
        text = format_comparison_text(result)
        self.assertIn("Non-equivalent configuration comparison", text)

    # 14. Inconsistent component totals
    def test_inconsistent_component_totals_reported_without_mutating_file(self):
        base = make_report()
        cand = make_report()
        # Corrupt candidate kernel_file_bytes so sum(part_sizes) disagrees.
        cand["sizes"]["kernel_file_bytes"] += 999
        cand["memory"]["kernel_image_bytes"] += 999

        base_path = self.write_json("base.json", base)
        cand_path = self.write_json("cand.json", cand)
        original_cand_text = cand_path.read_text(encoding="utf-8")

        result = compare_reports(base_path, cand_path)
        self.assertFalse(result["accounting"]["all_consistent"])
        self.assertFalse(result["accounting"]["candidate"]["consistent"])
        self.assertTrue(
            any("sum(part_sizes.*.file_bytes)" in w for w in result["warnings"])
        )
        # Input report must remain untouched (read-only guarantee).
        self.assertEqual(cand_path.read_text(encoding="utf-8"), original_cand_text)

    # 15. Incomplete qualification evidence
    def test_incomplete_qualification_evidence(self):
        base = make_report(
            qualification="PASSED_IN_SIMULATION",
            simulation_status="PASSED",
            hardware_status="NOT_TESTED",
        )
        cand = make_report(
            qualification="NOT_RUN",
            simulation_status="NOT_RUN",
            hardware_status="NOT_TESTED",
            validation={"boot": "NOT_RUN", "size_budget": "PASS"},
            problems=["size_budget: kernel_file exceeded"],
        )

        code, result, _ = self.compare_json(base, cand)
        self.assertEqual(code, 0)
        cand_qual = result["qualification"]["candidate"]
        self.assertFalse(cand_qual["evidence_complete"])
        self.assertFalse(cand_qual["qualified_in_simulation"])
        self.assertFalse(cand_qual["qualified_in_hardware"])
        self.assertEqual(cand_qual["problem_count"], 1)
        self.assertTrue(result["qualification"]["qualification_changed"])
        self.assertTrue(
            any("qualification is NOT_RUN" in w for w in result["warnings"])
        )
        # Baseline passed in simulation only, never hardware-qualified.
        base_qual = result["qualification"]["baseline"]
        self.assertTrue(base_qual["qualified_in_simulation"])
        self.assertFalse(base_qual["qualified_in_hardware"])

    # 16. Optional regression threshold enforcement
    def test_optional_regression_threshold_enforcement(self):
        base = make_report()
        cand_parts = copy.deepcopy(base["part_sizes"])
        cand_parts["serial_pl011"]["file_bytes"] += 1500
        cand_parts["serial_pl011"]["ram_bytes"] += 2500
        cand = make_report(part_sizes=cand_parts)

        # Within limits -> exit 0
        code_ok, res_ok, _ = self.compare_json(
            base,
            cand,
            extra_args=[
                "--max-kernel-file-growth", "2000",
                "--max-kernel-ram-growth", "3000",
                "--max-least-ram-growth", "3000",
                "--max-component-growth", "3000",
            ],
        )
        self.assertEqual(code_ok, 0)
        self.assertFalse(res_ok["thresholds"]["exceeded"])

        # Exceeds all four limits -> exit 1 and reports every exceeded threshold
        code_fail, res_fail, _ = self.compare_json(
            base,
            cand,
            extra_args=[
                "--max-kernel-file-growth", "1000",
                "--max-kernel-ram-growth", "1000",
                "--max-least-ram-growth", "1000",
                "--max-component-growth", "1000",
            ],
        )
        self.assertEqual(code_fail, 1)
        thresholds = res_fail["thresholds"]
        self.assertTrue(thresholds["exceeded"])
        self.assertEqual(
            thresholds["exceeded_thresholds"],
            [
                "max_kernel_file_growth",
                "max_kernel_ram_growth",
                "max_least_ram_growth",
                "max_component_growth",
            ],
        )
        self.assertEqual(thresholds["exceeding_components"][0]["name"], "serial_pl011")

    # 17. Deterministic JSON output
    def test_deterministic_json_output(self):
        base = make_report()
        cand_parts = {
            "serial_pl011": {"ram_bytes": 9000, "file_bytes": 8000},
            "linker": {"ram_bytes": 8000, "file_bytes": 4000},
            "core_kernel": {"ram_bytes": 200500, "file_bytes": 120500},
            "alpha_mod": {"ram_bytes": 1000, "file_bytes": 1000},
        }
        cand = make_report(part_sizes=cand_parts)

        p1 = self.write_json("base1.json", base)
        p2 = self.write_json("cand1.json", cand)
        # Re-write candidate with reversed key order in JSON
        reversed_cand = {k: cand[k] for k in reversed(list(cand.keys()))}
        p2_rev = self.write_json("cand2.json", reversed_cand)

        code1, out1, _ = self.run_cli([str(p1), str(p2), "--format", "json"])
        code2, out2, _ = self.run_cli([str(p1), str(p2_rev), "--format", "json"])
        self.assertEqual(code1, 0)
        self.assertEqual(code2, 0)
        d1 = json.loads(out1)
        d2 = json.loads(out2)
        # Normalize report_path since p2 vs p2_rev have different filenames.
        d1["candidate"]["report_path"] = "cand.json"
        d2["candidate"]["report_path"] = "cand.json"
        self.assertEqual(
            json.dumps(d1, indent=2, sort_keys=True),
            json.dumps(d2, indent=2, sort_keys=True),
        )

    def test_cli_help_and_text_output_subprocess(self):
        help_run = subprocess.run(
            [sys.executable, str(SCRIPT), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(help_run.returncode, 0, help_run.stderr)
        self.assertIn("--max-kernel-file-growth", help_run.stdout)
        self.assertIn("--max-kernel-ram-growth", help_run.stdout)
        self.assertIn("--max-component-growth", help_run.stdout)

        base_path = self.write_json("cli_base.json", make_report())
        cand_path = self.write_json("cli_cand.json", make_report())
        text_run = subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                str(base_path),
                str(cand_path),
                "--format",
                "text",
                "--top",
                "5",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(text_run.returncode, 0, text_run.stderr)
        self.assertIn("Image Footprint Comparison", text_run.stdout)
        self.assertIn("Total Footprint", text_run.stdout)
        self.assertIn("Qualification Evidence", text_run.stdout)
        self.assertIn("Measurement Limitations", text_run.stdout)


if __name__ == "__main__":
    unittest.main()
