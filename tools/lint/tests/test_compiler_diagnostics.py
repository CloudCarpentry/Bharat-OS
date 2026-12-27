#!/usr/bin/env python3
"""Unit tests for the compiler diagnostic regression analyzer."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL_PATH = Path(__file__).resolve().parents[1] / "compiler_diagnostics.py"
SPEC = importlib.util.spec_from_file_location("compiler_diagnostics", TOOL_PATH)
assert SPEC is not None and SPEC.loader is not None
ANALYZER = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = ANALYZER
SPEC.loader.exec_module(ANALYZER)

GCC_BANNER = "gcc version 13.2.0 (Ubuntu 13.2.0-23ubuntu4)\n"
CLANG_BANNER = "Ubuntu clang version 17.0.6 (1ubuntu1)\n"


class AnalyzerTestCase(unittest.TestCase):
    def setUp(self):
        self._temp_dir = tempfile.TemporaryDirectory()
        self.root = Path(self._temp_dir.name)

    def tearDown(self):
        self._temp_dir.cleanup()

    def write_log(self, name, content):
        path = self.root / name
        path.write_text(content, encoding="utf-8")
        return path

    def run_main(self, argv):
        stdout = io.StringIO()
        stderr = io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = ANALYZER.main(argv)
        return code, stdout.getvalue(), stderr.getvalue()

    def analyze(self, content, name="build.log", **kwargs):
        path = self.write_log(name, content)
        return ANALYZER.analyze_logs([path], **kwargs)

    def compare(self, baseline, candidate, **kwargs):
        base_path = self.write_log("baseline.log", baseline)
        cand_path = self.write_log("candidate.log", candidate)
        return ANALYZER.compare_logs(base_path, cand_path, **kwargs)


class ParsingTests(AnalyzerTestCase):
    def test_gcc_warning(self):
        result = self.analyze(
            GCC_BANNER
            + "src/kernel/sched.c: In function 'bh_sched_run':\n"
            + "src/kernel/sched.c:42:12: warning: conversion from 'long int' to "
            + "'unsigned int' may change value [-Wconversion]\n"
        )
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        self.assertEqual(result["counts"]["unique_warnings"], 1)
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["source_file"], "src/kernel/sched.c")
        self.assertEqual(diagnostic["source_file_normalized"], "src/kernel/sched.c")
        self.assertEqual(diagnostic["source_line"], 42)
        self.assertEqual(diagnostic["source_column"], 12)
        self.assertEqual(diagnostic["severity"], "warning")
        self.assertEqual(diagnostic["category"], "-Wconversion")
        self.assertEqual(
            diagnostic["message"],
            "conversion from 'long int' to 'unsigned int' may change value",
        )
        self.assertEqual(diagnostic["origin"], "gcc")
        self.assertEqual(diagnostic["log_file"], "build.log")
        self.assertEqual(diagnostic["log_line"], 3)
        self.assertIn("[-Wconversion]", diagnostic["raw"])
        self.assertEqual(
            result["warning_categories"],
            [{"key": "-Wconversion", "occurrences": 1, "unique": 1}],
        )
        self.assertEqual(result["warning_files"][0]["source_file"], "src/kernel/sched.c")

    def test_clang_warning(self):
        result = self.analyze(
            CLANG_BANNER
            + "src/net/ip.c:9:7: warning: unused variable 'sock' "
            + "[-Wunused-variable]\n"
        )
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["origin"], "clang")
        self.assertEqual(diagnostic["category"], "-Wunused-variable")
        self.assertEqual(diagnostic["source_line"], 9)
        self.assertEqual(diagnostic["source_column"], 7)
        self.assertEqual(result["counts"]["raw_warnings"], 1)

    def test_error_and_fatal_error_are_counted_separately(self):
        result = self.analyze(
            "src/app/main.c:5:1: error: expected ';' before '}' token\n"
            "src/app/main.c:3:10: fatal error: missing.h: No such file or directory\n"
            '#include "missing.h"\n'
        )
        self.assertEqual(result["counts"]["raw_errors"], 1)
        self.assertEqual(result["counts"]["raw_fatal_errors"], 1)
        self.assertEqual(result["counts"]["unique_errors"], 1)
        self.assertEqual(result["counts"]["unique_fatal_errors"], 1)
        self.assertEqual(result["counts"]["raw_warnings"], 0)
        severities = [diagnostic["severity"] for diagnostic in result["diagnostics"]]
        self.assertEqual(severities, ["error", "fatal error"])
        # A plain #include echo line is not a diagnostic record.
        self.assertEqual(result["unsupported"], [])

    def test_linker_warning_without_source_location(self):
        result = self.analyze(
            "/usr/bin/ld: warning: creating a DT_TEXTREL in a shared object\n"
            "ld: warning: cannot find entry symbol _start; defaulting to 0x401000\n"
        )
        self.assertEqual(result["counts"]["raw_warnings"], 2)
        for diagnostic in result["diagnostics"]:
            self.assertIsNone(diagnostic["source_file"])
            self.assertIsNone(diagnostic["source_line"])
            self.assertIsNone(diagnostic["category"])
            self.assertEqual(diagnostic["origin"], "ld")
        self.assertEqual(
            result["warning_files"],
            [{"source_file": "(none)", "occurrences": 2, "unique": 2}],
        )
        self.assertEqual(
            result["warning_categories"],
            [{"key": "(none)", "occurrences": 2, "unique": 2}],
        )

    def test_note_is_not_counted_as_warning(self):
        result = self.analyze(
            "src/core/obj.c:31:5: warning: unused parameter 'flags' "
            "[-Wunused-parameter]\n"
            "src/core/obj.c:28:12: note: declared here\n"
        )
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        self.assertEqual(result["counts"]["raw_notes"], 1)
        self.assertEqual(result["counts"]["unique_warnings"], 1)
        self.assertEqual(result["counts"]["unique_notes"], 1)

    def test_ansi_colored_diagnostic(self):
        colored = (
            "\x1b[01m\x1b[Ksrc/ansi/color.c:7:3:\x1b[m\x1b[K "
            "\x1b[01;35m\x1b[Kwarning: \x1b[m\x1b[Kconversion may change "
            "value\x1b[m\x1b[K\n"
        )
        result = self.analyze(colored)
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["source_file"], "src/ansi/color.c")
        self.assertEqual(diagnostic["source_line"], 7)
        self.assertEqual(diagnostic["message"], "conversion may change value")
        self.assertNotIn("\x1b", diagnostic["raw"])
        self.assertNotIn("\x1b", json.dumps(result))

    def test_windows_drive_letter_path(self):
        result = self.analyze(
            "C:\\src\\bharat\\core\\a.c:12:5: warning: unused variable 'x' "
            "[-Wunused-variable]\n"
        )
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["source_file"], "C:\\src\\bharat\\core\\a.c")
        self.assertEqual(
            diagnostic["source_file_normalized"], "c:/src/bharat/core/a.c"
        )
        self.assertEqual(diagnostic["source_line"], 12)
        self.assertEqual(result["counts"]["raw_warnings"], 1)

    def test_wsl_path_matches_windows_path(self):
        baseline = (
            "C:\\src\\bharat\\core\\a.c:12:5: warning: unused variable 'x' "
            "[-Wunused-variable]\n"
        )
        candidate = (
            "/mnt/c/src/bharat/core/a.c:12:5: warning: unused variable 'x' "
            "[-Wunused-variable]\n"
        )
        result = self.compare(baseline, candidate)
        self.assertEqual(result["counts"]["new_warnings"], 0)
        self.assertEqual(result["counts"]["resolved_warnings"], 0)
        self.assertEqual(result["counts"]["persistent_warnings"], 1)

    def test_missing_warning_category(self):
        result = self.analyze(
            "src/plain/warn.c:1:1: warning: something looks wrong\n"
        )
        diagnostic = result["diagnostics"][0]
        self.assertIsNone(diagnostic["category"])
        self.assertEqual(
            result["warning_categories"],
            [{"key": "(none)", "occurrences": 1, "unique": 1}],
        )

    def test_duplicate_warnings_keep_raw_and_unique_counts(self):
        line = (
            "src/dup.c:8:3: warning: unused variable 'tmp' [-Wunused-variable]\n"
        )
        result = self.analyze(line * 3)
        self.assertEqual(result["counts"]["raw_warnings"], 3)
        self.assertEqual(result["counts"]["unique_warnings"], 1)
        self.assertEqual(result["counts"]["diagnostic_count"], 3)
        self.assertEqual(result["counts"]["unique_diagnostic_count"], 1)
        self.assertEqual(len(result["diagnostics"]), 3)
        top = result["top_diagnostics"][0]
        self.assertEqual(top["occurrences"], 3)
        self.assertEqual(len(top["locations"]), 3)

    def test_multiline_diagnostic_context(self):
        result = self.analyze(
            "In file included from src/multi/a.c:3:\n"
            "src/multi/b.h:9:1: warning: extra tokens at end of #endif "
            "directive [-Wendif-labels]\n"
            "    9 | #endif TYPO\n"
            "      | ^\n"
        )
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        self.assertEqual(result["unsupported"], [])
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["source_file"], "src/multi/b.h")
        self.assertEqual(
            diagnostic["context"],
            ["In file included from src/multi/a.c:3:", "    9 | #endif TYPO", "      | ^"],
        )

    def test_warning_without_column_number(self):
        result = self.analyze("src/nocol.c:15: warning: implicit declaration\n")
        diagnostic = result["diagnostics"][0]
        self.assertEqual(diagnostic["source_line"], 15)
        self.assertIsNone(diagnostic["source_column"])

    def test_unsupported_diagnostics_are_preserved(self):
        result = self.analyze(
            "src/odd/thing.c:3:1: caution: be careful here\n"
            "src/odd/thing.c:4:1: warning: real warning [-Wunused-variable]\n"
            "/usr/bin/ld: mode elf_x86_64\n"
        )
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        reasons = [record["reason"] for record in result["unsupported"]]
        self.assertEqual(len(result["unsupported"]), 2)
        self.assertEqual(
            reasons[0], "source location followed by an unrecognized severity keyword"
        )
        self.assertEqual(reasons[1], "linker message without a severity keyword")
        self.assertEqual(result["unsupported"][0]["log_line"], 1)
        self.assertIn("caution: be careful here", result["unsupported"][0]["text"])
        self.assertEqual(
            result["evidence"]["unsupported_record_count"], 2
        )
        self.assertFalse(result["evidence"]["build_success_inferred"])

    def test_linker_failure_messages_are_errors(self):
        result = self.analyze(
            "/usr/bin/ld: cannot find -lmissinglib: No such file or directory\n"
            "/tmp/cc1.o: in function 'main':\n"
            "main.c:(.text+0x5): undefined reference to 'bh_missing'\n"
            "ld: warning: creating a DT_TEXTREL in a shared object\n"
        )
        self.assertEqual(result["counts"]["raw_errors"], 2)
        self.assertEqual(result["counts"]["raw_warnings"], 1)
        self.assertEqual(result["unsupported"], [])
        errors = [
            diagnostic
            for diagnostic in result["diagnostics"]
            if diagnostic["severity"] == "error"
        ]
        self.assertTrue(any(
            "cannot find -lmissinglib" in diagnostic["message"]
            for diagnostic in errors
        ))
        self.assertTrue(any(
            "undefined reference" in diagnostic["message"]
            for diagnostic in errors
        ))
        for diagnostic in errors:
            self.assertEqual(diagnostic["origin"], "ld")
            self.assertIsNone(diagnostic["source_file"])


class ComparisonTests(AnalyzerTestCase):
    def test_new_warning(self):
        result = self.compare(
            "src/a.c:4:1: warning: old warning [-Wunused-variable]\n",
            "src/a.c:4:1: warning: old warning [-Wunused-variable]\n"
            "src/a.c:9:2: warning: new warning [-Wconversion]\n",
        )
        self.assertEqual(result["counts"]["new_warnings"], 1)
        self.assertEqual(result["counts"]["resolved_warnings"], 0)
        self.assertEqual(result["counts"]["persistent_warnings"], 1)
        new = result["new_warnings"][0]
        self.assertEqual(new["identity"]["category"], "-Wconversion")
        self.assertEqual(new["candidate_occurrences"], 1)
        self.assertEqual(new["baseline_occurrences"], 0)

    def test_resolved_warning(self):
        result = self.compare(
            "src/a.c:4:1: warning: first [-Wunused-variable]\n"
            "src/a.c:9:2: warning: second [-Wconversion]\n",
            "src/a.c:4:1: warning: first [-Wunused-variable]\n",
        )
        self.assertEqual(result["counts"]["resolved_warnings"], 1)
        self.assertEqual(result["counts"]["new_warnings"], 0)
        resolved = result["resolved_warnings"][0]
        self.assertEqual(resolved["identity"]["category"], "-Wconversion")
        self.assertEqual(resolved["candidate_occurrences"], 0)
        self.assertEqual(result["category_changes"]["removed"], ["-Wconversion"])

    def test_source_line_number_movement(self):
        baseline = (
            "src/move.c:10:5: warning: unused variable 'x' [-Wunused-variable]\n"
        )
        candidate = (
            "// header added\n"
            "src/move.c:37:5: warning: unused variable 'x' [-Wunused-variable]\n"
        )
        result = self.compare(baseline, candidate)
        self.assertEqual(result["counts"]["new_warnings"], 0)
        self.assertEqual(result["counts"]["resolved_warnings"], 0)
        persistent = result["persistent_warnings"][0]
        self.assertTrue(persistent["line_moved"])
        self.assertEqual(persistent["baseline_lines"], [10])
        self.assertEqual(persistent["candidate_lines"], [37])

    def test_severity_escalation(self):
        baseline = "src/esc.c:6:3: warning: ignoring return value [-Wunused-result]\n"
        candidate = "src/esc.c:6:3: error: ignoring return value [-Wunused-result]\n"
        result = self.compare(baseline, candidate)
        self.assertEqual(result["counts"]["severity_changes"], 1)
        change = result["severity_changes"][0]
        self.assertTrue(change["escalated"])
        self.assertEqual(change["baseline_severities"], ["warning"])
        self.assertEqual(change["candidate_severities"], ["error"])
        self.assertEqual(result["counts"]["new_errors"], 1)
        self.assertEqual(result["counts"]["resolved_warnings"], 1)

    def test_occurrence_count_change(self):
        result = self.compare(
            "src/occ.c:2:1: warning: unused variable 'a' [-Wunused-variable]\n",
            "src/occ.c:2:1: warning: unused variable 'a' [-Wunused-variable]\n"
            "src/occ.c:8:1: warning: unused variable 'a' [-Wunused-variable]\n",
        )
        self.assertEqual(result["counts"]["occurrence_changes"], 1)
        change = result["new_warnings"] + result["resolved_warnings"]
        self.assertEqual(change, [])
        entry = result["occurrence_changes"][0]
        self.assertEqual(entry["baseline_occurrences"], 1)
        self.assertEqual(entry["candidate_occurrences"], 2)
        self.assertEqual(entry["occurrence_delta"], 1)
        # Two source positions share one identity, so occurrences are compared
        # by count only and are reported as an ambiguous match.
        self.assertEqual(result["counts"]["ambiguous_matches"], 1)
        self.assertIn("count only", result["ambiguous_matches"][0]["reason"])

    def test_non_diagnostic_lines_do_not_count(self):
        result = self.compare(
            "[ 10%] Building C object CMakeFiles/app.dir/main.c.o\n"
            "[100%] Built target app\n",
            "[ 10%] Building C object CMakeFiles/app.dir/main.c.o\n"
            "[100%] Built target app\n",
        )
        self.assertEqual(result["counts"]["new_warnings"], 0)
        self.assertFalse(result["evidence"]["build_success_inferred"])


class InputEvidenceTests(AnalyzerTestCase):
    def test_missing_log_returns_two(self):
        missing = self.root / "does-not-exist.log"
        code, stdout, stderr = self.run_main(["analyze", str(missing)])
        self.assertEqual(code, ANALYZER.EXIT_INPUT)
        self.assertIn("does not exist", stderr)
        self.assertEqual(stdout, "")

    def test_empty_log_is_insufficient_evidence(self):
        empty = self.write_log("empty.log", "")
        code, stdout, stderr = self.run_main(["analyze", str(empty)])
        self.assertEqual(code, ANALYZER.EXIT_INPUT)
        self.assertIn("empty", stderr)
        self.assertNotIn("PASS", stdout)

        whitespace = self.write_log("blank.log", "   \n\n\t\n")
        code, _, stderr = self.run_main(["analyze", str(whitespace)])
        self.assertEqual(code, ANALYZER.EXIT_INPUT)

    def test_empty_baseline_compare_returns_two(self):
        empty = self.write_log("empty.log", "")
        candidate = self.write_log(
            "candidate.log", "src/a.c:1:1: warning: x [-Wunused-variable]\n"
        )
        code, _, stderr = self.run_main(["compare", str(empty), str(candidate)])
        self.assertEqual(code, ANALYZER.EXIT_INPUT)
        self.assertIn("empty", stderr)

    def test_directory_input_returns_two(self):
        code, _, stderr = self.run_main(["analyze", str(self.root)])
        self.assertEqual(code, ANALYZER.EXIT_INPUT)
        self.assertIn("directory", stderr)

    def test_clean_log_does_not_claim_build_success(self):
        log = self.write_log(
            "build.log",
            "[ 10%] Building C object CMakeFiles/app.dir/main.c.o\n"
            "[100%] Built target app\n",
        )
        code, stdout, _ = self.run_main(["analyze", str(log), "--format", "json"])
        self.assertEqual(code, ANALYZER.EXIT_OK)
        payload = json.loads(stdout)
        self.assertFalse(payload["evidence"]["diagnostics_present"])
        self.assertFalse(payload["evidence"]["build_success_inferred"])
        self.assertEqual(payload["counts"]["raw_warnings"], 0)
        self.assertTrue(
            any("not" in advisory and "evidence" in advisory for advisory in payload["advisories"])
        )


class ThresholdTests(AnalyzerTestCase):
    def test_analyze_fails_on_errors_when_configured(self):
        log = self.write_log(
            "build.log", "src/a.c:2:1: error: broken code\n"
        )
        code, _, _ = self.run_main(["analyze", str(log)])
        self.assertEqual(code, ANALYZER.EXIT_OK)

        code, _, _ = self.run_main(["analyze", str(log), "--fail-on-errors"])
        self.assertEqual(code, ANALYZER.EXIT_THRESHOLD)

    def test_compare_fails_on_new_warnings_when_configured(self):
        baseline = self.write_log("baseline.log", "src/a.c:1:1: warning: old\n")
        candidate = self.write_log(
            "candidate.log",
            "src/a.c:1:1: warning: old\nsrc/a.c:2:1: warning: new\n",
        )
        code, _, _ = self.run_main(
            ["compare", str(baseline), str(candidate), "--fail-on-new-warnings"]
        )
        self.assertEqual(code, ANALYZER.EXIT_THRESHOLD)

        same = self.write_log("same.log", "src/a.c:1:1: warning: old\n")
        code, _, _ = self.run_main(
            [
                "compare",
                str(baseline),
                str(same),
                "--fail-on-new-warnings",
                "--fail-on-errors",
            ]
        )
        self.assertEqual(code, ANALYZER.EXIT_OK)

    def test_compare_fails_on_candidate_errors(self):
        baseline = self.write_log("baseline.log", "src/a.c:1:1: warning: old\n")
        candidate = self.write_log(
            "candidate.log", "src/a.c:1:1: fatal error: missing.h: No such file\n"
        )
        code, _, _ = self.run_main(
            ["compare", str(baseline), str(candidate), "--fail-on-errors"]
        )
        self.assertEqual(code, ANALYZER.EXIT_THRESHOLD)

    def test_threshold_reasons_are_reported(self):
        log = self.write_log("build.log", "src/a.c:2:1: error: broken code\n")
        result = ANALYZER.analyze_logs([log], fail_on_errors=True)
        self.assertTrue(result["thresholds"]["exceeded"])
        self.assertEqual(len(result["thresholds"]["reasons"]), 1)


class DeterministicOutputTests(AnalyzerTestCase):
    LOG = (
        GCC_BANNER
        + "src/z.c:9:1: warning: zed [-Wunused-variable]\n"
        + "src/a.c:3:1: warning: alpha [-Wconversion]\n"
        + "src/a.c:1:1: warning: alpha [-Wconversion]\n"
        + "ld: warning: no source location\n"
    )

    def test_deterministic_json_analysis(self):
        log = self.write_log("build.log", self.LOG)
        command = [sys.executable, str(TOOL_PATH), "analyze", str(log), "--format", "json"]
        first = subprocess.run(command, check=False, capture_output=True, text=True)
        second = subprocess.run(command, check=False, capture_output=True, text=True)
        self.assertEqual(first.returncode, ANALYZER.EXIT_OK, first.stderr)
        self.assertEqual(first.stdout, second.stdout)

        payload = json.loads(first.stdout)
        self.assertEqual(payload["tool"], "compiler_diagnostics")
        self.assertEqual(payload["counts"]["raw_warnings"], 4)
        self.assertEqual(payload["counts"]["unique_warnings"], 3)
        self.assertEqual(
            [entry["key"] for entry in payload["warning_categories"]],
            ["(none)", "-Wconversion", "-Wunused-variable"],
        )
        self.assertEqual(
            [entry["occurrences"] for entry in payload["top_diagnostics"]],
            [2, 1, 1],
        )
        self.assertEqual(
            [diagnostic["log_line"] for diagnostic in payload["diagnostics"]],
            [2, 3, 4, 5],
        )

    def test_deterministic_json_comparison(self):
        baseline = self.write_log("baseline.log", self.LOG)
        candidate = self.write_log(
            "candidate.log", self.LOG + "src/new.c:2:2: warning: extra\n"
        )
        command = [
            sys.executable,
            str(TOOL_PATH),
            "compare",
            str(baseline),
            str(candidate),
            "--format",
            "json",
        ]
        first = subprocess.run(command, check=False, capture_output=True, text=True)
        second = subprocess.run(command, check=False, capture_output=True, text=True)
        self.assertEqual(first.returncode, ANALYZER.EXIT_OK, first.stderr)
        self.assertEqual(first.stdout, second.stdout)
        payload = json.loads(first.stdout)
        self.assertEqual(payload["mode"], "compare")
        self.assertEqual(payload["counts"]["new_warnings"], 1)

    def test_source_root_normalization(self):
        log = self.write_log(
            "build.log",
            "/home/ci/work/bharat/src/a.c:5:1: warning: x [-Wunused-variable]\n",
        )
        result = ANALYZER.analyze_logs([log], source_root="/home/ci/work/bharat")
        self.assertEqual(
            result["diagnostics"][0]["source_file_normalized"], "src/a.c"
        )
        self.assertEqual(
            result["source_root_normalization"], "/home/ci/work/bharat"
        )

    def test_help_output(self):
        result = subprocess.run(
            [sys.executable, str(TOOL_PATH), "--help"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 0)
        analyze_help = subprocess.run(
            [sys.executable, str(TOOL_PATH), "analyze", "--help"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(analyze_help.returncode, 0)
        for option in (
            "--format",
            "--source-root",
            "--top",
            "--fail-on-errors",
        ):
            self.assertIn(option, analyze_help.stdout)
        compare_help = subprocess.run(
            [sys.executable, str(TOOL_PATH), "compare", "--help"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(compare_help.returncode, 0)
        self.assertIn("--fail-on-new-warnings", compare_help.stdout)


if __name__ == "__main__":
    unittest.main()
