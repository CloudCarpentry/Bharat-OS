import contextlib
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

from bench.stack_usage import (  # noqa: E402
    CLASS_DYNAMIC_BOUNDED,
    CLASS_DYNAMIC_UNBOUNDED,
    CLASS_STATIC,
    CLASS_UNKNOWN,
    StackUsageError,
    analyze_reports,
    classify_qualifier,
    compare_reports,
    main,
    normalize_source_path,
    parse_su_file,
)

SCRIPT = REPO / "tools" / "bench" / "stack_usage.py"


class StackUsageTests(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self.temp_dir.name)

    def tearDown(self):
        self.temp_dir.cleanup()

    def write_su(self, relative_path, content):
        path = self.root / relative_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def run_main(self, argv):
        stdout = io.StringIO()
        stderr = io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = main(argv)
        return code, stdout.getvalue(), stderr.getvalue()

    def analyze_json(self, argv):
        code, stdout, stderr = self.run_main(argv + ["--format", "json"])
        self.assertIn(code, (0, 1), stderr)
        return code, json.loads(stdout), stderr

    def test_valid_static_stack_records(self):
        path = self.write_su(
            "static.su",
            "src/main.c:10:5:alpha\t32\tstatic\n"
            "src/main.c:20:9:beta\t64\tstatic\n",
        )
        records = parse_su_file(path)
        self.assertEqual(len(records), 2)
        first = records[0]
        self.assertEqual(first["function_name"], "alpha")
        self.assertEqual(first["source_file"], "src/main.c")
        self.assertEqual(first["source_line"], 10)
        self.assertEqual(first["source_column"], 5)
        self.assertEqual(first["stack_bytes"], 32)
        self.assertEqual(first["classification"], CLASS_STATIC)
        self.assertEqual(first["raw_qualifier"], "static")
        self.assertEqual(first["report_file"], "static.su")
        self.assertEqual(first["compilation_unit"], "static")
        self.assertTrue(first["frame_bound_complete"])

        code, result, stderr = self.analyze_json(["analyze", str(path)])
        self.assertEqual(code, 0, stderr)
        self.assertEqual(result["record_count"], 2)
        self.assertEqual(result["classification_counts"][CLASS_STATIC], 2)
        self.assertEqual(result["classification_counts"][CLASS_DYNAMIC_BOUNDED], 0)
        self.assertEqual(result["largest_frames"][0]["function_name"], "beta")
        self.assertEqual(result["largest_frames"][0]["stack_bytes"], 64)

    def test_dynamic_bounded_records(self):
        path = self.write_su(
            "bounded.su",
            "src/vla.c:4:5:bounded_vla\t96\tdynamic,bounded\n"
            "src/vla.c:9:5:spaced_qualifier\t48\tdynamic, bounded\n",
        )
        records = parse_su_file(path)
        self.assertEqual(len(records), 2)
        for record in records:
            self.assertEqual(record["classification"], CLASS_DYNAMIC_BOUNDED)
            self.assertTrue(record["frame_bound_complete"])
        self.assertEqual(records[0]["stack_bytes"], 96)
        self.assertEqual(classify_qualifier("dynamic,bounded"), CLASS_DYNAMIC_BOUNDED)
        self.assertEqual(classify_qualifier("dynamic, bounded"), CLASS_DYNAMIC_BOUNDED)

        _, result, _ = self.analyze_json(["analyze", str(path)])
        self.assertEqual(result["classification_counts"][CLASS_DYNAMIC_BOUNDED], 2)
        self.assertEqual(result["classification_counts"][CLASS_DYNAMIC_UNBOUNDED], 0)

    def test_dynamic_unbounded_records(self):
        path = self.write_su(
            "unbounded.su",
            "src/vla.c:4:5:runtime_vla\t64\tdynamic\n"
            "src/vla.c:8:5:runtime_alloca\t48\tdynamic,unbounded\n",
        )
        records = parse_su_file(path)
        self.assertEqual(len(records), 2)
        for record in records:
            self.assertEqual(record["classification"], CLASS_DYNAMIC_UNBOUNDED)
            self.assertFalse(record["frame_bound_complete"])
        # Unbounded reported bytes are preserved, never converted to zero.
        self.assertEqual(records[0]["stack_bytes"], 64)
        self.assertEqual(records[1]["stack_bytes"], 48)
        self.assertEqual(classify_qualifier("dynamic"), CLASS_DYNAMIC_UNBOUNDED)
        self.assertEqual(
            classify_qualifier("dynamic,unbounded"), CLASS_DYNAMIC_UNBOUNDED
        )

        code, result, _ = self.analyze_json(["analyze", str(path)])
        self.assertEqual(code, 0)
        self.assertEqual(result["classification_counts"][CLASS_DYNAMIC_UNBOUNDED], 2)
        self.assertFalse(result["thresholds"]["exceeded"])

        code, result, _ = self.analyze_json(
            ["analyze", str(path), "--fail-on-unbounded"]
        )
        self.assertEqual(code, 1)
        self.assertTrue(result["thresholds"]["unbounded_present"])
        self.assertTrue(result["thresholds"]["exceeded"])

    def test_unknown_classifications_preserved(self):
        path = self.write_su(
            "unknown.su",
            "src/x.c:6:5:odd\t24\tspecial,mode\n"
            "src/x.c:7:5:odd2\t40\tstatic,experimental\n",
        )
        records = parse_su_file(path)
        self.assertEqual(len(records), 2)
        self.assertEqual(records[0]["classification"], CLASS_UNKNOWN)
        self.assertEqual(records[0]["raw_qualifier"], "special,mode")
        self.assertEqual(records[0]["stack_bytes"], 24)
        self.assertFalse(records[0]["frame_bound_complete"])
        self.assertEqual(records[1]["classification"], CLASS_UNKNOWN)
        self.assertEqual(records[1]["raw_qualifier"], "static,experimental")

        _, result, _ = self.analyze_json(["analyze", str(path)])
        self.assertEqual(result["classification_counts"][CLASS_UNKNOWN], 2)
        self.assertEqual(result["classification_counts"][CLASS_STATIC], 0)
        self.assertEqual(result["records"][0]["stack_bytes"], 24)
        self.assertNotEqual(result["records"][0]["stack_bytes"], 0)

    def test_multiple_report_files_recursive_discovery(self):
        self.write_su("one.su", "src/a.c:1:1:alpha\t16\tstatic\n")
        self.write_su(
            "nested/deeper/two.su",
            "src/b.c:2:2:beta\t32\tstatic\n"
            "src/b.c:3:2:gamma\t48\tdynamic,bounded\n",
        )
        self.write_su("nested/ignore.txt", "not a report\n")
        self.write_su("nested/three.SU", "src/c.c:4:4:delta\t64\tstatic\n")

        code, result, stderr = self.analyze_json(["analyze", str(self.root)])
        self.assertEqual(code, 0, stderr)
        self.assertEqual(result["input_kind"], "directory")
        self.assertEqual(result["report_file_count"], 3)
        self.assertEqual(
            result["report_files"],
            ["nested/deeper/two.su", "nested/three.SU", "one.su"],
        )
        self.assertEqual(result["record_count"], 4)
        units = {record["compilation_unit"] for record in result["records"]}
        self.assertEqual(
            units, {"nested/deeper/two", "nested/three", "one"}
        )

    def test_duplicate_function_names(self):
        self.write_su("a.su", "src/a.c:1:1:helper\t16\tstatic\n")
        self.write_su(
            "b.su",
            "src/b.c:5:1:helper\t32\tstatic\n"
            "src/b.c:9:1:helper\t48\tstatic\n",
        )
        result = analyze_reports(self.root)
        # All records are kept, including same-name and same-identity records.
        self.assertEqual(result["record_count"], 3)
        self.assertEqual(len(result["duplicate_identities"]), 1)
        duplicate = result["duplicate_identities"][0]
        self.assertEqual(duplicate["identity"]["function_name"], "helper")
        self.assertEqual(duplicate["identity"]["compilation_unit"], "b")
        self.assertEqual(duplicate["record_count"], 2)
        self.assertEqual(
            [record["stack_bytes"] for record in duplicate["records"]], [32, 48]
        )

        # Same function name in different compilation units stays distinct.
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "a.su").write_text(
            "src/a.c:1:1:helper\t16\tstatic\n", encoding="utf-8"
        )
        (baseline / "b.su").write_text(
            "src/b.c:5:1:helper\t32\tstatic\n", encoding="utf-8"
        )
        (candidate / "a.su").write_text(
            "src/a.c:1:1:helper\t24\tstatic\n", encoding="utf-8"
        )
        (candidate / "b.su").write_text(
            "src/b.c:5:1:helper\t64\tstatic\n", encoding="utf-8"
        )
        compared = compare_reports(baseline, candidate)
        self.assertEqual(compared["matched_count"], 2)
        self.assertEqual(compared["ambiguous_count"], 0)
        deltas = {
            entry["identity"]["compilation_unit"]: entry["delta_bytes"]
            for entry in compared["matched"]
        }
        self.assertEqual(deltas, {"a": 8, "b": 32})

    def test_windows_drive_paths(self):
        self.assertEqual(
            normalize_source_path(r"C:\proj\src\a.c"), "c:/proj/src/a.c"
        )
        self.assertEqual(
            normalize_source_path(r"D:\\proj\src\..\b.c"), "d:/proj/b.c"
        )
        self.assertEqual(
            normalize_source_path(r"C:\proj\src\a.c", r"C:\proj"), "src/a.c"
        )

        path = self.write_su(
            "win.su",
            r"C:\proj\src\a.c:12:5:winfunc" + "\t48\tstatic\n"
            r"D:/proj/other.c:7:2:otherfunc" + "\t32\tstatic\n",
        )
        records = parse_su_file(path)
        self.assertEqual(len(records), 2)
        self.assertEqual(records[0]["source_file"], r"C:\proj\src\a.c")
        self.assertEqual(records[0]["source_file_normalized"], "c:/proj/src/a.c")
        self.assertEqual(records[0]["source_line"], 12)
        self.assertEqual(records[0]["source_column"], 5)
        self.assertEqual(records[0]["stack_bytes"], 48)
        self.assertEqual(records[1]["source_file_normalized"], "d:/proj/other.c")
        self.assertEqual(records[1]["source_line"], 7)

    def test_paths_with_spaces(self):
        build_dir = self.root / "build with spaces"
        su_path = build_dir / "sub dir" / "my source.su"
        su_path.parent.mkdir(parents=True)
        su_path.write_text(
            r"C:\My Projects\app source\main.c:5:3:spaced_func" + "\t80\tstatic\n",
            encoding="utf-8",
        )
        result = analyze_reports(build_dir)
        self.assertEqual(result["report_file_count"], 1)
        self.assertEqual(result["report_files"], ["sub dir/my source.su"])
        record = result["records"][0]
        self.assertEqual(record["function_name"], "spaced_func")
        self.assertEqual(record["source_file"], r"C:\My Projects\app source\main.c")
        self.assertEqual(record["source_line"], 5)
        self.assertEqual(record["stack_bytes"], 80)

        baseline = self.root / "baseline build"
        candidate = self.root / "candidate build"
        for directory, size in ((baseline, 64), (candidate, 96)):
            (directory / "obj dir").mkdir(parents=True)
            (directory / "obj dir" / "unit file.su").write_text(
                r"C:\My Projects\app source\main.c:5:3:spaced_func"
                f"\t{size}\tstatic\n",
                encoding="utf-8",
            )
        compared = compare_reports(
            baseline,
            candidate,
            baseline_source_root=r"C:\My Projects",
            candidate_source_root=r"C:\My Projects",
        )
        self.assertEqual(compared["matched_count"], 1)
        self.assertEqual(compared["matched"][0]["delta_bytes"], 32)
        self.assertEqual(
            compared["matched"][0]["identity"]["source_file"],
            "app source/main.c",
        )

    def test_malformed_frame_size_values(self):
        bad_lines = [
            "src/a.c:1:1:bad\tabc\tstatic\n",
            "src/a.c:1:1:bad\t-4\tstatic\n",
            "src/a.c:1:1:bad\t16.5\tstatic\n",
            "src/a.c:1:1:bad\t0x10\tstatic\n",
            "src/a.c:1:1:bad\t16\n",
            "src/a.c:1:1:bad\t16\tstatic\textra\n",
            "no_location\t16\tstatic\n",
        ]
        for index, content in enumerate(bad_lines):
            with self.subTest(content=content):
                path = self.write_su(f"bad{index}/bad.su", content)
                with self.assertRaises(StackUsageError):
                    parse_su_file(path)
                code, _, stderr = self.run_main(["analyze", str(path)])
                self.assertEqual(code, 2)
                self.assertIn("error:", stderr)

    def test_missing_and_empty_report_directories(self):
        missing = self.root / "does-not-exist"
        code, stdout, stderr = self.run_main(["analyze", str(missing)])
        self.assertEqual(code, 2)
        self.assertEqual(stdout, "")
        self.assertIn("error:", stderr)

        empty_dir = self.root / "empty-build"
        empty_dir.mkdir()
        code, _, stderr = self.run_main(["analyze", str(empty_dir)])
        self.assertEqual(code, 2)
        self.assertIn("No .su report files", stderr)

        unrelated = self.root / "only-unrelated"
        unrelated.mkdir()
        (unrelated / "notes.txt").write_text("no reports\n", encoding="utf-8")
        code, _, _ = self.run_main(["analyze", str(unrelated)])
        self.assertEqual(code, 2)

        empty_su = self.write_su("empty-su/empty.su", "\n   \n")
        self.assertEqual(parse_su_file(empty_su), [])
        code, _, stderr = self.run_main(["analyze", str(self.root / "empty-su")])
        self.assertEqual(code, 2)
        self.assertIn("empty report inventory", stderr)

        code, _, stderr = self.run_main(["analyze", str(empty_dir / "missing.su")])
        self.assertEqual(code, 2)
        self.assertIn("error:", stderr)

        not_su = self.root / "not-su.txt"
        not_su.write_text("data\n", encoding="utf-8")
        code, _, stderr = self.run_main(["analyze", str(not_su)])
        self.assertEqual(code, 2)
        self.assertIn(".su", stderr)

    def test_baseline_candidate_growth_and_reduction(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:1:1:grown\t64\tstatic\n"
            "src/a.c:2:1:shrunk\t128\tstatic\n"
            "src/a.c:3:1:same\t32\tstatic\n",
            encoding="utf-8",
        )
        (candidate / "unit.su").write_text(
            "src/a.c:1:1:grown\t128\tstatic\n"
            "src/a.c:2:1:shrunk\t64\tstatic\n"
            "src/a.c:3:1:same\t32\tstatic\n",
            encoding="utf-8",
        )
        result = compare_reports(baseline, candidate)
        self.assertEqual(result["matched_count"], 3)
        self.assertEqual(result["added_count"], 0)
        self.assertEqual(result["removed_count"], 0)
        self.assertEqual(result["ambiguous_count"], 0)
        self.assertEqual(result["largest_regressions"][0]["identity"]["function_name"], "grown")
        growth = result["largest_regressions"][0]
        self.assertEqual(growth["delta_bytes"], 64)
        self.assertEqual(growth["delta_percent"], 100.0)
        self.assertEqual(growth["baseline"]["stack_bytes"], 64)
        self.assertEqual(growth["candidate"]["stack_bytes"], 128)
        reduction = result["largest_reductions"][0]
        self.assertEqual(reduction["identity"]["function_name"], "shrunk")
        self.assertEqual(reduction["delta_bytes"], -64)
        self.assertEqual(reduction["delta_percent"], -50.0)

    def test_added_and_removed_functions(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:1:1:common\t16\tstatic\n"
            "src/a.c:2:1:removed\t32\tstatic\n",
            encoding="utf-8",
        )
        (candidate / "unit.su").write_text(
            "src/a.c:1:1:common\t16\tstatic\n"
            "src/a.c:3:1:added\t48\tdynamic,bounded\n",
            encoding="utf-8",
        )
        result = compare_reports(baseline, candidate)
        self.assertEqual(result["matched_count"], 1)
        self.assertEqual(result["added_count"], 1)
        self.assertEqual(result["removed_count"], 1)
        self.assertEqual(result["ambiguous_count"], 0)
        self.assertEqual(
            result["added_functions"][0]["function_name"], "added"
        )
        self.assertEqual(
            result["removed_functions"][0]["function_name"], "removed"
        )
        self.assertEqual(result["classification_changes"], [])

    def test_ambiguous_function_identity(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:10:1:dup\t16\tstatic\n"
            "src/a.c:12:1:dup\t24\tstatic\n",
            encoding="utf-8",
        )
        (candidate / "unit.su").write_text(
            "src/a.c:10:1:dup\t32\tstatic\n",
            encoding="utf-8",
        )
        result = compare_reports(baseline, candidate)
        self.assertEqual(result["matched_count"], 0)
        self.assertEqual(result["ambiguous_count"], 1)
        self.assertEqual(result["added_count"], 0)
        self.assertEqual(result["removed_count"], 0)
        ambiguous = result["ambiguous_matches"][0]
        self.assertEqual(ambiguous["identity"]["function_name"], "dup")
        self.assertEqual(len(ambiguous["baseline_records"]), 2)
        self.assertEqual(len(ambiguous["candidate_records"]), 1)
        self.assertIn("multiple records", ambiguous["reason"])

    def test_zero_baseline_comparison(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:1:1:zero_base\t0\tstatic\n"
            "src/a.c:2:1:still_zero\t0\tstatic\n",
            encoding="utf-8",
        )
        (candidate / "unit.su").write_text(
            "src/a.c:1:1:zero_base\t16\tstatic\n"
            "src/a.c:2:1:still_zero\t0\tstatic\n",
            encoding="utf-8",
        )
        result = compare_reports(baseline, candidate)
        self.assertEqual(result["matched_count"], 2)
        entries = {
            entry["identity"]["function_name"]: entry
            for entry in result["matched"]
        }
        zero_base = entries["zero_base"]
        self.assertEqual(zero_base["delta_bytes"], 16)
        self.assertIsNone(zero_base["delta_percent"])
        self.assertTrue(zero_base["baseline_zero"])
        still_zero = entries["still_zero"]
        self.assertEqual(still_zero["delta_bytes"], 0)
        self.assertIsNone(still_zero["delta_percent"])
        self.assertTrue(still_zero["baseline_zero"])

    def test_classification_change_reporting(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:1:1:func\t64\tstatic\n", encoding="utf-8"
        )
        (candidate / "unit.su").write_text(
            "src/a.c:1:1:func\t64\tdynamic\n", encoding="utf-8"
        )
        result = compare_reports(baseline, candidate)
        self.assertEqual(result["matched_count"], 1)
        self.assertEqual(len(result["classification_changes"]), 1)
        change = result["classification_changes"][0]
        self.assertEqual(change["baseline_classification"], CLASS_STATIC)
        self.assertEqual(change["candidate_classification"], CLASS_DYNAMIC_UNBOUNDED)
        self.assertTrue(change["classification_changed"])
        self.assertEqual(change["delta_bytes"], 0)

    def test_threshold_enforcement(self):
        build = self.root / "build"
        build.mkdir()
        (build / "unit.su").write_text(
            "src/a.c:1:1:big\t128\tstatic\n"
            "src/a.c:2:1:vla\t64\tdynamic\n",
            encoding="utf-8",
        )
        # No thresholds configured: descriptive PASS even with large frames.
        code, result, _ = self.analyze_json(["analyze", str(build)])
        self.assertEqual(code, 0)
        self.assertFalse(result["thresholds"]["configured"])
        self.assertFalse(result["thresholds"]["exceeded"])

        # Frame-size threshold: boundary equal is OK, exceeding fails.
        code, result, _ = self.analyze_json(
            ["analyze", str(build), "--max-frame-bytes", "128"]
        )
        self.assertEqual(code, 0)
        self.assertFalse(result["thresholds"]["max_frame_exceeded"])
        code, result, _ = self.analyze_json(
            ["analyze", str(build), "--max-frame-bytes", "127"]
        )
        self.assertEqual(code, 1)
        self.assertTrue(result["thresholds"]["max_frame_exceeded"])
        self.assertEqual(result["thresholds"]["exceeding_frame_count"], 1)
        self.assertEqual(
            result["exceeding_max_frame_bytes"][0]["function_name"], "big"
        )

        # Unbounded classification limit.
        code, result, _ = self.analyze_json(
            ["analyze", str(build), "--fail-on-unbounded"]
        )
        self.assertEqual(code, 1)
        self.assertTrue(result["thresholds"]["unbounded_present"])

        static_only = self.root / "static-only"
        static_only.mkdir()
        (static_only / "unit.su").write_text(
            "src/a.c:1:1:ok\t16\tstatic\n", encoding="utf-8"
        )
        code, _, _ = self.run_main(
            ["analyze", str(static_only), "--fail-on-unbounded"]
        )
        self.assertEqual(code, 0)

        # Growth threshold on compare.
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            "src/a.c:1:1:func\t64\tstatic\n", encoding="utf-8"
        )
        (candidate / "unit.su").write_text(
            "src/a.c:1:1:func\t144\tstatic\n", encoding="utf-8"
        )
        code, result, _ = self.analyze_json(
            ["compare", str(baseline), str(candidate), "--max-growth-bytes", "80"]
        )
        self.assertEqual(code, 0)
        self.assertFalse(result["thresholds"]["max_growth_exceeded"])
        code, result, _ = self.analyze_json(
            ["compare", str(baseline), str(candidate), "--max-growth-bytes", "79"]
        )
        self.assertEqual(code, 1)
        self.assertTrue(result["thresholds"]["max_growth_exceeded"])
        self.assertEqual(result["thresholds"]["exceeding_growth_count"], 1)

        # Compare frame-size and unbounded thresholds apply to the candidate.
        code, _, _ = self.run_main(
            [
                "compare",
                str(baseline),
                str(candidate),
                "--max-frame-bytes",
                "143",
            ]
        )
        self.assertEqual(code, 1)
        code, _, _ = self.run_main(
            ["compare", str(baseline), str(candidate), "--fail-on-unbounded"]
        )
        self.assertEqual(code, 0)

        unbounded_candidate = self.root / "unbounded-candidate"
        unbounded_candidate.mkdir()
        (unbounded_candidate / "unit.su").write_text(
            "src/a.c:1:1:func\t64\tdynamic\n", encoding="utf-8"
        )
        code, result, _ = self.analyze_json(
            [
                "compare",
                str(baseline),
                str(unbounded_candidate),
                "--fail-on-unbounded",
            ]
        )
        self.assertEqual(code, 1)
        self.assertTrue(result["thresholds"]["unbounded_present"])

    def test_source_root_normalization_in_compare(self):
        baseline = self.root / "baseline"
        candidate = self.root / "candidate"
        baseline.mkdir()
        candidate.mkdir()
        (baseline / "unit.su").write_text(
            r"C:\work\repo\src\a.c:1:1:func" + "\t64\tstatic\n",
            encoding="utf-8",
        )
        (candidate / "unit.su").write_text(
            "/home/ci/repo/src/a.c:1:1:func\t96\tstatic\n",
            encoding="utf-8",
        )
        # Without normalization the identities do not match.
        unnormalized = compare_reports(baseline, candidate)
        self.assertEqual(unnormalized["matched_count"], 0)
        self.assertEqual(unnormalized["added_count"], 1)
        self.assertEqual(unnormalized["removed_count"], 1)
        normalized = compare_reports(
            baseline,
            candidate,
            baseline_source_root=r"C:\work\repo",
            candidate_source_root="/home/ci/repo",
        )
        self.assertEqual(normalized["matched_count"], 1)
        self.assertEqual(normalized["matched"][0]["delta_bytes"], 32)
        self.assertEqual(
            normalized["baseline"]["source_root_normalization"], r"C:\work\repo"
        )
        self.assertEqual(
            normalized["candidate"]["source_root_normalization"], "/home/ci/repo"
        )

    def test_grouping_and_legacy_record_layouts(self):
        path = self.write_su(
            "legacy.su",
            "src/a.c:1:1:one\t16\tstatic\n"
            "src/sub/b.c:2:2:two\t32\tstatic\n",
        )
        # Older GCC function-first layout with location in the second field.
        legacy = self.write_su(
            "old.su",
            "legacy_func\tsrc/a.c:10\t48\tstatic\n",
        )
        legacy_records = parse_su_file(legacy)
        self.assertEqual(legacy_records[0]["function_name"], "legacy_func")
        self.assertEqual(legacy_records[0]["source_file"], "src/a.c")
        self.assertEqual(legacy_records[0]["source_line"], 10)
        self.assertIsNone(legacy_records[0]["source_column"])
        # 4-field function-first layout keeps the second field as location.
        legacy2 = self.write_su(
            "old2.su",
            "old_func\tsrc/a.c:12:4\t56\tstatic\n",
        )
        record2 = parse_su_file(legacy2)[0]
        self.assertEqual(record2["function_name"], "old_func")
        self.assertEqual(record2["source_file"], "src/a.c")
        self.assertEqual(record2["source_line"], 12)
        self.assertEqual(record2["source_column"], 4)

        # Current GCC 4-field layout: location:function \t mangled \t bytes \t qual.
        current = self.write_su(
            "current.su",
            "src/a.c:13:6:current_func\tcurrent_func.0\t72\tstatic\n",
        )
        record3 = parse_su_file(current)[0]
        self.assertEqual(record3["function_name"], "current_func")
        self.assertEqual(record3["mangled_name"], "current_func.0")
        self.assertEqual(record3["source_file"], "src/a.c")
        self.assertEqual(record3["source_line"], 13)
        self.assertEqual(record3["source_column"], 6)

        build = self.root / "build"
        build.mkdir()
        (build / "a.su").write_text(
            "src/a.c:1:1:one\t16\tstatic\n"
            "src/a.c:2:1:two\t32\tstatic\n",
            encoding="utf-8",
        )
        (build / "b.su").write_text(
            "src/sub/b.c:3:1:three\t48\tstatic\n", encoding="utf-8"
        )
        by_file = analyze_reports(build, group_by="file")
        self.assertEqual(
            [group["key"] for group in by_file["groups"]],
            ["src/a.c", "src/sub/b.c"],
        )
        self.assertEqual(by_file["groups"][0]["record_count"], 2)
        self.assertEqual(by_file["groups"][1]["max_reported_frame_bytes"], 48)
        by_dir = analyze_reports(build, group_by="directory")
        self.assertEqual(
            [group["key"] for group in by_dir["groups"]],
            ["src", "src/sub"],
        )

    def test_deterministic_json_output(self):
        first = self.root / "first"
        second = self.root / "second"
        first.mkdir()
        second.mkdir()
        content_a = "src/a.c:1:1:alpha\t16\tstatic\n"
        content_b = "src/b.c:2:2:beta\t32\tdynamic\n"
        (first / "a.su").write_text(content_a, encoding="utf-8")
        (first / "b.su").write_text(content_b, encoding="utf-8")
        # Write the same reports in the opposite order.
        (second / "b.su").write_text(content_b, encoding="utf-8")
        (second / "a.su").write_text(content_a, encoding="utf-8")

        code1, stdout1, stderr1 = self.run_main(
            ["analyze", str(first), "--format", "json"]
        )
        code2, stdout2, stderr2 = self.run_main(
            ["analyze", str(first), "--format", "json"]
        )
        self.assertEqual(code1, 0, stderr1)
        self.assertEqual(code2, 0, stderr2)
        self.assertEqual(stdout1, stdout2)
        parsed1 = json.loads(stdout1)
        self.assertEqual(
            stdout1, json.dumps(parsed1, indent=2, sort_keys=True) + "\n"
        )

        code3, stdout3, _ = self.run_main(
            ["analyze", str(second), "--format", "json"]
        )
        self.assertEqual(code3, 0)
        parsed_second = json.loads(stdout3)
        self.assertEqual(parsed1["records"], parsed_second["records"])
        self.assertEqual(parsed1["largest_frames"], parsed_second["largest_frames"])

        # Compare JSON is deterministic as well.
        code4, compare_stdout, _ = self.run_main(
            [
                "compare",
                str(first),
                str(second),
                "--format",
                "json",
            ]
        )
        self.assertEqual(code4, 0)
        compare_parsed = json.loads(compare_stdout)
        self.assertEqual(
            compare_stdout,
            json.dumps(compare_parsed, indent=2, sort_keys=True) + "\n",
        )
        self.assertEqual(compare_parsed["matched_count"], 2)
        self.assertEqual(compare_parsed["largest_regressions"], [])

    def test_cli_help_and_text_output(self):
        path = self.write_su(
            "cli.su",
            "src/a.c:1:1:alpha\t16\tstatic\n"
            "src/a.c:2:1:beta\t64\tdynamic\n",
        )
        help_result = subprocess.run(
            [sys.executable, str(SCRIPT), "--help"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(help_result.returncode, 0, help_result.stderr)
        self.assertIn("analyze", help_result.stdout)
        self.assertIn("compare", help_result.stdout)
        self.assertIn("Exit codes: 0", help_result.stdout)

        analyze_help = subprocess.run(
            [sys.executable, str(SCRIPT), "analyze", "--help"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(analyze_help.returncode, 0, analyze_help.stderr)
        for option in (
            "--format",
            "--top",
            "--max-frame-bytes",
            "--fail-on-unbounded",
            "--group-by",
        ):
            self.assertIn(option, analyze_help.stdout)

        compare_help = subprocess.run(
            [sys.executable, str(SCRIPT), "compare", "--help"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(compare_help.returncode, 0, compare_help.stderr)
        for option in (
            "--format",
            "--top",
            "--max-frame-bytes",
            "--max-growth-bytes",
            "--fail-on-unbounded",
            "--baseline-source-root",
            "--candidate-source-root",
        ):
            self.assertIn(option, compare_help.stdout)

        code, stdout, stderr = self.run_main(["analyze", str(path)])
        self.assertEqual(code, 0, stderr)
        self.assertIn("Stack Usage Analysis", stdout)
        self.assertIn("static: 1", stdout)
        self.assertIn("dynamic_unbounded: 1", stdout)
        self.assertIn("not a complete thread stack requirement", stdout)
        self.assertIn("Nested function calls", stdout)
        self.assertIn("not a complete frame bound", stdout)

        code, stdout, stderr = self.run_main(
            ["compare", str(path), str(path)]
        )
        self.assertEqual(code, 0, stderr)
        self.assertIn("Stack Usage Comparison", stdout)
        self.assertIn("Matched functions: 2", stdout)
        self.assertIn("Max growth bytes: not configured", stdout)

        # Invalid option values are rejected with exit code 2.
        bad = subprocess.run(
            [sys.executable, str(SCRIPT), "analyze", str(path), "--top", "-1"],
            cwd=REPO,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(bad.returncode, 2)


if __name__ == "__main__":
    unittest.main()
