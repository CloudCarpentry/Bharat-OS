#!/usr/bin/env python3
"""Unit tests for the cross-platform repository portability checker."""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


TOOL_PATH = Path(__file__).resolve().parents[1] / "check_path_portability.py"
SPEC = importlib.util.spec_from_file_location("check_path_portability", TOOL_PATH)
assert SPEC is not None and SPEC.loader is not None
CHECKER = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = CHECKER
SPEC.loader.exec_module(CHECKER)


def _categories(findings: list[dict]) -> set[str]:
    return {finding["category"] for finding in findings}


def _init_git_repo(root: Path, files: list[str]) -> None:
    subprocess.run(
        ["git", "-C", str(root), "init", "-q"],
        check=True,
        capture_output=True,
    )
    for name in files:
        target = root / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text("content\n", encoding="utf-8")
    subprocess.run(
        ["git", "-C", str(root), "add", "--", *files],
        check=True,
        capture_output=True,
    )


class SyntheticPathRuleTests(unittest.TestCase):
    def test_valid_ordinary_filenames_have_no_findings(self) -> None:
        report = CHECKER.check_paths(
            ["README.md", "core/kernel/src/main.c", "docs/adr/ADR-001.md"]
        )
        self.assertEqual(report["violation_count"], 0)
        self.assertEqual(report["warning_count"], 0)

    def test_valid_filenames_with_spaces_have_no_findings(self) -> None:
        report = CHECKER.check_paths(
            ["docs/My File.md", "dir with spaces/file name.txt", "a  b/c d.c"]
        )
        self.assertEqual(report["violation_count"], 0)
        self.assertEqual(report["warning_count"], 0)

    def test_case_insensitive_file_collision(self) -> None:
        report = CHECKER.check_paths(["src/Driver.c", "src/driver.c"])
        self.assertEqual(report["violation_count"], 1)
        finding = report["violations"][0]
        self.assertEqual(finding["category"], CHECKER.CATEGORY_CASE_COLLISION)
        self.assertEqual(finding["component"], "file")
        self.assertEqual(finding["paths"], ["src/Driver.c", "src/driver.c"])
        self.assertEqual(finding["normalized_path"], "src/driver.c")
        self.assertTrue(finding["suggested_action"])

    def test_case_insensitive_directory_collision(self) -> None:
        report = CHECKER.check_paths(["Drivers/uart.c", "drivers/spi.c"])
        self.assertEqual(report["violation_count"], 1)
        finding = report["violations"][0]
        self.assertEqual(finding["category"], CHECKER.CATEGORY_CASE_COLLISION)
        self.assertEqual(finding["component"], "directory")
        self.assertEqual(finding["paths"], ["Drivers/uart.c", "drivers/spi.c"])
        self.assertEqual(finding["normalized_path"], "drivers")

    def test_file_directory_collision(self) -> None:
        report = CHECKER.check_paths(["Config", "config/settings.h"])
        self.assertEqual(report["violation_count"], 1)
        finding = report["violations"][0]
        self.assertEqual(
            finding["category"], CHECKER.CATEGORY_FILE_DIRECTORY_COLLISION
        )
        self.assertEqual(finding["paths"], ["Config", "config/settings.h"])
        self.assertEqual(finding["normalized_path"], "config")

    def test_windows_reserved_names(self) -> None:
        report = CHECKER.check_paths(
            ["CON", "src/aux", "dir/PRN", "logs/nul", "COM1", "lpt9"]
        )
        self.assertEqual(report["violation_count"], 6)
        self.assertEqual(
            _categories(report["violations"]),
            {CHECKER.CATEGORY_WINDOWS_RESERVED_NAME},
        )

    def test_windows_reserved_names_with_extensions(self) -> None:
        report = CHECKER.check_paths(
            ["CON.txt", "include/aux.c", "docs/com1.log", "lpt2.tar.gz"]
        )
        self.assertEqual(report["violation_count"], 4)
        self.assertEqual(
            _categories(report["violations"]),
            {CHECKER.CATEGORY_WINDOWS_RESERVED_NAME},
        )

    def test_invalid_filename_characters(self) -> None:
        report = CHECKER.check_paths(
            ["bad:name.c", "what?.txt", "a\\b.c", "pipe|name", "star*.c", 'quote".c']
        )
        self.assertEqual(report["violation_count"], 6)
        self.assertEqual(
            _categories(report["violations"]),
            {CHECKER.CATEGORY_WINDOWS_INVALID_CHARACTER},
        )

    def test_ascii_control_characters(self) -> None:
        report = CHECKER.check_paths(["dir/tab\tname.c", "new\nline.c"])
        self.assertEqual(report["violation_count"], 2)
        self.assertEqual(
            _categories(report["violations"]), {CHECKER.CATEGORY_CONTROL_CHARACTER}
        )

    def test_trailing_spaces_and_periods(self) -> None:
        report = CHECKER.check_paths(["dir /file.c", "file.", "trailing "])
        self.assertEqual(report["violation_count"], 3)
        self.assertEqual(
            _categories(report["violations"]),
            {CHECKER.CATEGORY_TRAILING_SPACE_OR_PERIOD},
        )

    def test_trailing_normalization_collision(self) -> None:
        report = CHECKER.check_paths(["notes/file", "notes/file "])
        self.assertEqual(
            _categories(report["violations"]),
            {
                CHECKER.CATEGORY_TRAILING_SPACE_OR_PERIOD,
                CHECKER.CATEGORY_TRAILING_NORMALIZATION_COLLISION,
            },
        )
        collision = next(
            finding
            for finding in report["violations"]
            if finding["category"]
            == CHECKER.CATEGORY_TRAILING_NORMALIZATION_COLLISION
        )
        self.assertEqual(collision["paths"], ["notes/file", "notes/file "])
        self.assertEqual(collision["normalized_path"], "notes/file")

    def test_unicode_normalization_collision(self) -> None:
        nfc = "docs/caf\u00e9.c"
        nfd = "docs/cafe\u0301.c"
        report = CHECKER.check_paths([nfc, nfd])
        self.assertEqual(report["violation_count"], 1)
        finding = report["violations"][0]
        self.assertEqual(
            finding["category"], CHECKER.CATEGORY_UNICODE_NORMALIZATION_COLLISION
        )
        self.assertEqual(finding["paths"], [nfd, nfc])
        self.assertEqual(finding["normalized_path"], nfc)

    def test_unicode_normalization_is_distinct_from_case_collision(self) -> None:
        # Same normalization form, only letter case differs: case collision only.
        report = CHECKER.check_paths(["docs/Cafe.c", "docs/cafe.c"])
        self.assertEqual(_categories(report["violations"]), {CHECKER.CATEGORY_CASE_COLLISION})

        # Different normalization forms: normalization collision, not case.
        report = CHECKER.check_paths(["docs/caf\u00e9.c", "docs/cafe\u0301.c"])
        self.assertEqual(
            _categories(report["violations"]),
            {CHECKER.CATEGORY_UNICODE_NORMALIZATION_COLLISION},
        )

    def test_path_length_warning_is_not_a_violation(self) -> None:
        long_path = "a/" + ("segment/" * 4) + "file.c"
        report = CHECKER.check_paths([long_path], max_path_length=10)
        self.assertEqual(report["violation_count"], 0)
        self.assertEqual(report["warning_count"], 1)
        finding = report["warnings"][0]
        self.assertEqual(finding["category"], CHECKER.CATEGORY_PATH_LENGTH_WARNING)
        self.assertEqual(finding["severity"], CHECKER.SEVERITY_WARNING)
        self.assertEqual(finding["paths"], [long_path])

    def test_path_length_uses_repository_relative_path(self) -> None:
        # check_paths does not receive the checkout directory, so only the
        # repository-relative path contributes to the length.
        report = CHECKER.check_paths(["short/name.c"], max_path_length=50)
        self.assertEqual(report["warning_count"], 0)


class NullDelimitedInventoryTests(unittest.TestCase):
    def test_parse_git_inventory_preserves_spaces_tabs_and_unicode(self) -> None:
        payload = (
            b"README.md\0"
            b"docs/My File.md\0"
            b"docs/tab\tname.md\0"
            b"docs/caf\xc3\xa9.md\0"
            b"dir/sub/file.c\0"
        )
        paths = CHECKER.parse_git_inventory(payload)
        self.assertEqual(
            paths,
            [
                "README.md",
                "docs/My File.md",
                "docs/tab\tname.md",
                "docs/caf\u00e9.md",
                "dir/sub/file.c",
            ],
        )

    def test_parse_git_inventory_handles_empty_output(self) -> None:
        self.assertEqual(CHECKER.parse_git_inventory(b""), [])
        self.assertEqual(CHECKER.parse_git_inventory(b"\0\0"), [])


class GitInventoryTests(unittest.TestCase):
    def test_collect_tracked_paths_uses_git_index_only(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _init_git_repo(root, ["tracked.c", "dir with spaces/My File.md"])
            # Untracked and ignored files must not be scanned.
            (root / "untracked.c").write_text("x", encoding="utf-8")
            (root / ".gitignore").write_text("ignored/\n", encoding="utf-8")
            (root / "ignored").mkdir()
            (root / "ignored" / "artifact.c").write_text("x", encoding="utf-8")
            subprocess.run(
                ["git", "-C", str(root), "add", ".gitignore"],
                check=True,
                capture_output=True,
            )

            paths = CHECKER.collect_tracked_paths(root)
            self.assertEqual(
                sorted(paths),
                [".gitignore", "dir with spaces/My File.md", "tracked.c"],
            )

    def test_invalid_repository_raises_controlled_error(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            with self.assertRaises(CHECKER.InventoryError):
                CHECKER.collect_tracked_paths(Path(temp_dir))

    def test_nonexistent_repository_root_raises_controlled_error(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            missing = Path(temp_dir) / "does-not-exist"
            with self.assertRaises(CHECKER.InventoryError):
                CHECKER.collect_tracked_paths(missing)

    def test_git_execution_failure_raises_controlled_error(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            with mock.patch(
                "subprocess.run", side_effect=FileNotFoundError("git")
            ):
                with self.assertRaises(CHECKER.InventoryError):
                    CHECKER.collect_tracked_paths(root)

    def test_git_command_failure_raises_controlled_error(self) -> None:
        completed = subprocess.CompletedProcess(
            args=["git"], returncode=128, stdout=b"", stderr=b"fatal: not a repo"
        )
        with tempfile.TemporaryDirectory() as temp_dir:
            with mock.patch("subprocess.run", return_value=completed):
                with self.assertRaises(CHECKER.InventoryError):
                    CHECKER.collect_tracked_paths(Path(temp_dir))

    def test_cli_returns_two_when_git_inventory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            result = subprocess.run(
                [
                    sys.executable,
                    str(TOOL_PATH),
                    "--repo-root",
                    temp_dir,
                    "--format",
                    "json",
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, CHECKER.EXIT_ERROR)
            self.assertNotIn("PASS", result.stdout)


class CommandLineTests(unittest.TestCase):
    def test_strict_mode_is_non_blocking_without_strict(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _init_git_repo(root, ["a/very/long/path/name.c"])

            relaxed = subprocess.run(
                [
                    sys.executable,
                    str(TOOL_PATH),
                    "--repo-root",
                    str(root),
                    "--max-path-length",
                    "5",
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(relaxed.returncode, CHECKER.EXIT_SUCCESS, relaxed.stdout)
            self.assertIn("Conservative warnings: 1", relaxed.stdout)

            strict = subprocess.run(
                [
                    sys.executable,
                    str(TOOL_PATH),
                    "--repo-root",
                    str(root),
                    "--max-path-length",
                    "5",
                    "--strict",
                ],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(strict.returncode, CHECKER.EXIT_VIOLATIONS, strict.stdout)

    def test_deterministic_json_output(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _init_git_repo(root, ["a/b/c.c", "some/very/long/path/for/warning.c"])
            command = [
                sys.executable,
                str(TOOL_PATH),
                "--repo-root",
                str(root),
                "--format",
                "json",
                "--max-path-length",
                "5",
            ]
            first = subprocess.run(
                command, check=False, capture_output=True, text=True
            )
            second = subprocess.run(
                command, check=False, capture_output=True, text=True
            )
            self.assertEqual(first.returncode, CHECKER.EXIT_SUCCESS, first.stderr)
            self.assertEqual(first.stdout, second.stdout)
            payload = json.loads(first.stdout)
            self.assertEqual(payload["tool"], CHECKER.TOOL_NAME)
            self.assertEqual(payload["scanned_paths"], 2)
            self.assertEqual(payload["warning_count"], 2)
            self.assertEqual(payload["violation_count"], 0)
            warning_paths = [item["paths"] for item in payload["warnings"]]
            self.assertEqual(warning_paths, sorted(warning_paths))

    def test_deterministic_report_order_from_shuffled_input(self) -> None:
        paths = [
            "z/File.c",
            "z/file.c",
            "CON",
            "bad:name.c",
            "a/b/c",
        ]
        first = CHECKER.check_paths(paths)
        second = CHECKER.check_paths(list(reversed(paths)))
        self.assertEqual(first, second)
        categories = [item["category"] for item in first["violations"]]
        self.assertEqual(categories, sorted(categories))

    def test_cli_help(self) -> None:
        result = subprocess.run(
            [sys.executable, str(TOOL_PATH), "--help"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(result.returncode, 0)
        self.assertIn("--repo-root", result.stdout)
        self.assertIn("--strict", result.stdout)
        self.assertIn("--max-path-length", result.stdout)


if __name__ == "__main__":
    unittest.main()
