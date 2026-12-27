#!/usr/bin/env python3
"""
Unit tests for tools/agents/check_patch_scope.py (Task FB-015).

Uses Python standard-library unittest and isolated temporary Git repositories.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import List, Optional, Tuple
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.agents import check_patch_scope as cps


def _remove_readonly(func, path, _exc_info) -> None:
    os.chmod(path, stat.S_IWRITE)
    func(path)


class TempGitRepo:
    """Helper managing an isolated temporary Git repository."""

    def __init__(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="bharat_fb015_"))
        self.git("init", "-b", "main")
        self.git("config", "user.name", "Test Agent")
        self.git("config", "user.email", "agent@example.invalid")
        self.git("config", "core.quotepath", "false")
        self.git("config", "core.autocrlf", "false")

    def cleanup(self) -> None:
        shutil.rmtree(self.root, onerror=_remove_readonly)

    def git(self, *args: str) -> str:
        proc = subprocess.run(
            ["git", "-C", str(self.root), *args],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"git {' '.join(args)} failed ({proc.returncode}): "
                f"{proc.stderr.decode('utf-8', errors='replace')}"
            )
        return proc.stdout.decode("utf-8", errors="replace").strip()

    def write(self, rel_path: str, content: str) -> Path:
        target = self.root / Path(rel_path)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8")
        return target

    def delete(self, rel_path: str) -> None:
        (self.root / Path(rel_path)).unlink()

    def commit_all(self, message: str) -> str:
        self.git("add", "-A")
        self.git("commit", "-m", message)
        return self.git("rev-parse", "HEAD")


def run_cli(argv: List[str]) -> Tuple[int, str, str]:
    """Invoke check_patch_scope.main() and capture (exit_code, stdout, stderr)."""
    out_buf = io.StringIO()
    err_buf = io.StringIO()
    with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
        code = cps.main(argv)
    return code, out_buf.getvalue(), err_buf.getvalue()


class TestCheckPatchScope(unittest.TestCase):
    def setUp(self) -> None:
        self.repo = TempGitRepo()
        self.repo.write("tools/agents/allowed.py", "print('v1')\n")
        self.repo.write("tools/lint/check.py", "print('lint')\n")
        self.repo.write("tools/lint_other/other.py", "print('other')\n")
        self.repo.write("core/kernel/sched.c", "int sched(void) { return 0; }\n")
        self.repo.write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\n")
        self.base_sha = self.repo.commit_all("initial commit")

    def tearDown(self) -> None:
        self.repo.cleanup()

    def _run(self, *extra_args: str, fmt: str = "json") -> Tuple[int, str, str]:
        return run_cli(["--repo-root", str(self.repo.root), "--format", fmt, *extra_args])

    # 1. Allowed file modification.
    def test_01_allowed_file_modification(self) -> None:
        self.repo.write("tools/agents/allowed.py", "print('v2')\n")
        head_sha = self.repo.commit_all("update allowed file")

        code, out, err = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/allowed.py",
        )
        self.assertEqual(code, 0, err)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        self.assertEqual(data["summary"]["total_changed_files"], 1)
        self.assertEqual(data["summary"]["allowed_count"], 1)
        self.assertEqual(data["allowed_changes"][0]["change_type"], "modified")
        self.assertEqual(data["allowed_changes"][0]["matched_rule"], "tools/agents/allowed.py")

    # 2. Denied file modification.
    def test_02_denied_file_modification(self) -> None:
        self.repo.write("core/kernel/sched.c", "int sched(void) { return 1; }\n")
        head_sha = self.repo.commit_all("touch kernel")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["denied_count"], 1)
        self.assertEqual(data["denied_changes"][0]["path"], "core/kernel/sched.c")
        self.assertEqual(data["denied_changes"][0]["matched_rule"], "core/kernel/")

    # 3. Change outside the allowlist.
    def test_03_change_outside_allowlist(self) -> None:
        self.repo.write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.25)\n")
        head_sha = self.repo.commit_all("touch CMakeLists")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/allowed.py",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["out_of_scope_count"], 1)
        self.assertEqual(data["summary"]["denied_count"], 0)
        self.assertEqual(data["out_of_scope_changes"][0]["path"], "CMakeLists.txt")
        self.assertIsNone(data["out_of_scope_changes"][0]["matched_rule"])

    # 4. Directory boundary matching.
    def test_04_directory_boundary_matching(self) -> None:
        self.repo.write("tools/lint/check.py", "print('lint v2')\n")
        self.repo.write("tools/lint_other/other.py", "print('other v2')\n")
        head_sha = self.repo.commit_all("edit lint and lint_other")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/lint/",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["allowed_count"], 1)
        self.assertEqual(data["summary"]["out_of_scope_count"], 1)
        self.assertEqual(data["allowed_changes"][0]["path"], "tools/lint/check.py")
        self.assertEqual(data["out_of_scope_changes"][0]["path"], "tools/lint_other/other.py")

    # 5. Deny rule precedence.
    def test_05_deny_rule_precedence(self) -> None:
        self.repo.write("tools/agents/allowed.py", "print('blocked')\n")
        head_sha = self.repo.commit_all("edit denied file under allowed dir")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
            "--deny", "tools/agents/allowed.py",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["denied_count"], 1)
        self.assertEqual(data["summary"]["allowed_count"], 0)
        self.assertEqual(data["denied_changes"][0]["matched_rule"], "tools/agents/allowed.py")

    # 6. Added and deleted files.
    def test_06_added_and_deleted_files(self) -> None:
        self.repo.write("tools/agents/new_tool.py", "# new\n")
        self.repo.delete("tools/agents/allowed.py")
        head_sha = self.repo.commit_all("add and delete files")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
        )
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        by_path = {c["path"]: c for c in data["allowed_changes"]}
        self.assertEqual(by_path["tools/agents/new_tool.py"]["change_type"], "added")
        self.assertEqual(by_path["tools/agents/allowed.py"]["change_type"], "deleted")

    # 7. Rename within allowed scope.
    def test_07_rename_within_allowed_scope(self) -> None:
        self.repo.git("mv", "tools/agents/allowed.py", "tools/agents/renamed.py")
        head_sha = self.repo.commit_all("rename inside allowed scope")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
        )
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        entry = data["allowed_changes"][0]
        self.assertEqual(entry["change_type"], "renamed")
        self.assertEqual(entry["original_path"], "tools/agents/allowed.py")
        self.assertEqual(entry["destination_path"], "tools/agents/renamed.py")

    # 8. Rename from a protected area.
    def test_08_rename_from_protected_area(self) -> None:
        self.repo.git("mv", "core/kernel/sched.c", "tools/agents/sched_moved.c")
        head_sha = self.repo.commit_all("rename out of protected kernel")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["denied_count"], 1)
        entry = data["denied_changes"][0]
        self.assertEqual(entry["change_type"], "renamed")
        self.assertEqual(entry["original_path"], "core/kernel/sched.c")
        self.assertEqual(entry["destination_path"], "tools/agents/sched_moved.c")
        self.assertEqual(entry["original_decision"], "denied")
        self.assertEqual(entry["destination_decision"], "allowed")

    # 9. Rename into a protected area.
    def test_09_rename_into_protected_area(self) -> None:
        self.repo.git("mv", "tools/agents/allowed.py", "core/kernel/injected.py")
        head_sha = self.repo.commit_all("rename into protected kernel")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["denied_count"], 1)
        entry = data["denied_changes"][0]
        self.assertEqual(entry["change_type"], "renamed")
        self.assertEqual(entry["original_path"], "tools/agents/allowed.py")
        self.assertEqual(entry["destination_path"], "core/kernel/injected.py")
        self.assertEqual(entry["original_decision"], "allowed")
        self.assertEqual(entry["destination_decision"], "denied")

    # 10. Staged changes.
    def test_10_staged_changes(self) -> None:
        self.repo.write("tools/agents/allowed.py", "print('staged')\n")
        self.repo.git("add", "tools/agents/allowed.py")
        # Also make an unstaged edit to a protected file that should NOT be checked by --staged alone.
        self.repo.write("core/kernel/sched.c", "int sched(void) { return 99; }\n")

        code, out, _ = self._run("--staged", "--allow", "tools/agents/allowed.py")
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        self.assertEqual(data["summary"]["total_changed_files"], 1)
        self.assertEqual(data["allowed_changes"][0]["source"], "staged")

    # 11. Unstaged changes.
    def test_11_unstaged_changes(self) -> None:
        self.repo.write("core/kernel/sched.c", "int sched(void) { return 42; }\n")

        code, out, _ = self._run(
            "--unstaged",
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        )
        self.assertEqual(code, 1)
        data = json.loads(out)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["denied_changes"][0]["source"], "unstaged")
        self.assertEqual(data["denied_changes"][0]["path"], "core/kernel/sched.c")

    # 12. Optional untracked changes.
    def test_12_optional_untracked_changes(self) -> None:
        self.repo.write("tools/agents/untracked_ok.py", "# ok\n")
        self.repo.write("core/kernel/untracked_bad.c", "// bad\n")

        # Without --include-untracked, --unstaged sees NO_CHANGES.
        code_no, out_no, _ = self._run("--unstaged", "--allow", "tools/agents/")
        self.assertEqual(code_no, 0)
        self.assertEqual(json.loads(out_no)["status"], "NO_CHANGES")

        # With --include-untracked, both untracked files are evaluated.
        code_yes, out_yes, _ = self._run(
            "--unstaged",
            "--include-untracked",
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        )
        self.assertEqual(code_yes, 1)
        data = json.loads(out_yes)
        self.assertEqual(data["status"], "FAIL")
        self.assertEqual(data["summary"]["allowed_count"], 1)
        self.assertEqual(data["summary"]["denied_count"], 1)
        self.assertEqual(data["denied_changes"][0]["change_type"], "untracked")

    # 13. Paths containing spaces.
    def test_13_paths_containing_spaces(self) -> None:
        spaced = "tools/agents/my scope file.py"
        self.repo.write(spaced, "x = 1\n")
        head_sha = self.repo.commit_all("add file with spaces")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", spaced,
        )
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        self.assertEqual(data["allowed_changes"][0]["path"], spaced)

    # 14. Unicode paths.
    def test_14_unicode_paths(self) -> None:
        unicode_path = "tools/agents/café_über_テスト.py"
        self.repo.write(unicode_path, "# unicode\n")
        head_sha = self.repo.commit_all("add unicode path")

        code, out, _ = self._run(
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/*.py",
        )
        self.assertEqual(code, 0)
        data = json.loads(out)
        self.assertEqual(data["status"], "PASS")
        self.assertEqual(data["allowed_changes"][0]["path"], unicode_path)

    # 15. Invalid Git revision.
    def test_15_invalid_git_revision(self) -> None:
        for bad_rev in ("nonexistent-branch-xyz", "--all", "HEAD..main", ""):
            code, out, _ = self._run(
                f"--base={bad_rev}",
                "--head", "HEAD",
                "--allow", "tools/agents/",
            )
            self.assertEqual(code, 2, f"Expected exit 2 for revision {bad_rev!r}")
            self.assertEqual(json.loads(out)["status"], "ERROR")

    # 16. Malformed JSON policy.
    def test_16_malformed_json_policy(self) -> None:
        policy_dir = Path(tempfile.mkdtemp(prefix="bharat_fb015_pol_"))
        self.addCleanup(lambda: shutil.rmtree(policy_dir, onerror=_remove_readonly))

        cases = [
            ("broken.json", "{not valid json"),
            ("list_root.json", json.dumps(["tools/agents/"])),
            ("missing_task_id.json", json.dumps({"allow": ["tools/agents/"]})),
            ("bad_task_id_type.json", json.dumps({"task_id": 123, "allow": ["tools/agents/"]})),
            ("bad_allow_type.json", json.dumps({"task_id": "FB-015", "allow": "tools/agents/"})),
            ("bad_deny_item.json", json.dumps({"task_id": "FB-015", "allow": ["tools/"], "deny": [42]})),
            ("unknown_key.json", json.dumps({"task_id": "FB-015", "allow": ["tools/"], "exec": "echo hi"})),
            ("traversal.json", json.dumps({"task_id": "FB-015", "allow": ["../outside.py"]})),
            ("absolute.json", json.dumps({"task_id": "FB-015", "allow": ["/etc/passwd"]})),
            ("bad_glob.json", json.dumps({"task_id": "FB-015", "allow": ["tools/[unclosed"]})),
        ]
        for filename, content in cases:
            p = policy_dir / filename
            p.write_text(content, encoding="utf-8")
            code, out, _ = self._run("--unstaged", "--policy", str(p))
            self.assertEqual(code, 2, f"Policy case {filename} should fail with exit 2")
            self.assertEqual(json.loads(out)["status"], "ERROR")

    # 17. Empty ownership policy.
    def test_17_empty_ownership_policy(self) -> None:
        # No policy and no --allow flags at all.
        code_missing, out_missing, _ = self._run("--unstaged")
        self.assertEqual(code_missing, 2)
        self.assertEqual(json.loads(out_missing)["status"], "ERROR")

        # Policy file with empty allow list.
        policy_dir = Path(tempfile.mkdtemp(prefix="bharat_fb015_empty_"))
        self.addCleanup(lambda: shutil.rmtree(policy_dir, onerror=_remove_readonly))
        empty_policy = policy_dir / "empty.json"
        empty_policy.write_text(
            json.dumps({"task_id": "FB-015", "allow": [], "deny": ["core/kernel/"]}),
            encoding="utf-8",
        )
        code_empty, out_empty, _ = self._run("--unstaged", "--policy", str(empty_policy))
        self.assertEqual(code_empty, 2)
        self.assertEqual(json.loads(out_empty)["status"], "ERROR")

    # 18. Empty diff.
    def test_18_empty_diff(self) -> None:
        code, out_json, _ = self._run(
            "--base", self.base_sha,
            "--head", self.base_sha,
            "--allow", "tools/agents/",
            fmt="json",
        )
        self.assertEqual(code, 0)
        data = json.loads(out_json)
        self.assertEqual(data["status"], "NO_CHANGES")
        self.assertEqual(data["summary"]["total_changed_files"], 0)

        code_txt, out_txt, _ = self._run(
            "--base", self.base_sha,
            "--head", self.base_sha,
            "--allow", "tools/agents/",
            fmt="text",
        )
        self.assertEqual(code_txt, 0)
        self.assertIn("Status: NO_CHANGES", out_txt)

    # 19. Deterministic JSON output.
    def test_19_deterministic_json_output(self) -> None:
        self.repo.write("tools/agents/b.py", "b\n")
        self.repo.write("tools/agents/a.py", "a\n")
        self.repo.write("core/kernel/sched.c", "int sched(void) { return 7; }\n")
        head_sha = self.repo.commit_all("multiple changes")

        args = [
            "--base", self.base_sha,
            "--head", head_sha,
            "--allow", "tools/agents/",
            "--deny", "core/kernel/",
        ]
        code1, out1, _ = self._run(*args, fmt="json")
        code2, out2, _ = self._run(*args, fmt="json")
        self.assertEqual(code1, 1)
        self.assertEqual(code2, 1)
        self.assertEqual(out1, out2)

    # 20. Git execution failure.
    def test_20_git_execution_failure(self) -> None:
        non_git = Path(tempfile.mkdtemp(prefix="bharat_fb015_nongit_"))
        self.addCleanup(lambda: shutil.rmtree(non_git, onerror=_remove_readonly))

        code, out, _ = run_cli([
            "--repo-root", str(non_git),
            "--unstaged",
            "--allow", "tools/agents/",
            "--format", "json",
        ])
        self.assertEqual(code, 2)
        self.assertEqual(json.loads(out)["status"], "ERROR")

        # Simulated git binary / OSError failure.
        with mock.patch.object(cps.subprocess, "run", side_effect=OSError("git not found")):
            code_mock, out_mock, _ = self._run("--unstaged", "--allow", "tools/agents/")
        self.assertEqual(code_mock, 2)
        self.assertEqual(json.loads(out_mock)["status"], "ERROR")

    # Additional coverage: copied files, glob '**', invalid mode combinations, read-only guarantee.
    def test_21_copied_file_validates_both_paths(self) -> None:
        changes = cps.parse_name_status_z(
            b"C100\x00core/kernel/sched.c\x00tools/agents/sched_copy.c\x00",
            source="revision_range",
        )
        self.assertEqual(len(changes), 1)
        self.assertEqual(changes[0].change_type, "copied")
        policy = cps.build_policy(None, ["tools/agents/"], ["core/kernel/"])
        ev = cps.evaluate_change(changes[0], policy)
        self.assertEqual(ev.decision, "denied")
        self.assertIsNotNone(ev.original_evaluation)
        assert ev.original_evaluation is not None
        self.assertEqual(ev.original_evaluation.decision, "denied")
        self.assertEqual(ev.destination_evaluation.decision, "allowed")

    def test_22_type_change_parsing_and_glob_doublestar(self) -> None:
        changes = cps.parse_name_status_z(b"T\x00tools/agents/sub/mod.py\x00", source="unstaged")
        self.assertEqual(changes[0].change_type, "type_changed")
        policy = cps.build_policy(None, ["tools/**/*.py"], [])
        ev = cps.evaluate_change(changes[0], policy)
        self.assertEqual(ev.decision, "allowed")
        self.assertEqual(ev.matched_rule, "tools/**/*.py")

    def test_23_invalid_comparison_mode_combinations(self) -> None:
        # No mode selected.
        code0, _, _ = self._run("--allow", "tools/agents/")
        self.assertEqual(code0, 2)
        # --base without --head.
        code1, _, _ = self._run("--base", self.base_sha, "--allow", "tools/agents/")
        self.assertEqual(code1, 2)
        # Mixing revision mode and working-tree mode.
        code2, _, _ = self._run(
            "--base", self.base_sha,
            "--head", "HEAD",
            "--staged",
            "--allow", "tools/agents/",
        )
        self.assertEqual(code2, 2)

    def test_24_valid_policy_file_and_read_only_repo(self) -> None:
        policy_dir = Path(tempfile.mkdtemp(prefix="bharat_fb015_validpol_"))
        self.addCleanup(lambda: shutil.rmtree(policy_dir, onerror=_remove_readonly))
        pol_path = policy_dir / "fb015.json"
        pol_path.write_text(
            json.dumps(
                {
                    "task_id": "FB-015",
                    "allow": ["tools/agents/allowed.py"],
                    "deny": ["core/kernel/"],
                }
            ),
            encoding="utf-8",
        )

        self.repo.write("core/kernel/sched.c", "int sched(void) { return 9; }\n")
        status_before = self.repo.git("status", "--porcelain=v1")
        head_before = self.repo.git("rev-parse", "HEAD")

        code, out, _ = self._run("--unstaged", "--policy", str(pol_path), fmt="text")
        self.assertEqual(code, 1)
        self.assertIn("Task ID: FB-015", out)
        self.assertIn("Status: FAIL", out)

        # Repository must remain completely untouched.
        self.assertEqual(self.repo.git("status", "--porcelain=v1"), status_before)
        self.assertEqual(self.repo.git("rev-parse", "HEAD"), head_before)


if __name__ == "__main__":
    unittest.main()
