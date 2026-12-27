import contextlib
import importlib.util
import io
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parents[1] / "check_doc_paths.py"


def load_module():
    spec = importlib.util.spec_from_file_location("check_doc_paths", str(MODULE_PATH))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class DocPathCheckerTest(unittest.TestCase):
    def setUp(self):
        self.module = load_module()
        self._tmpdir = tempfile.TemporaryDirectory()
        self.tmp_path = Path(self._tmpdir.name)
        self.repo_root = self.tmp_path / "repo"
        self.repo_root.mkdir()

    def tearDown(self):
        self._tmpdir.cleanup()

    def write_text(self, relative_path, content):
        path = self.repo_root / relative_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def write_bytes(self, relative_path, content):
        path = self.repo_root / relative_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        return path

    def scan_text(self, content, relative_path="docs/guide.md"):
        doc_path = self.write_text(relative_path, content)
        return self.module.scan_markdown_file(doc_path, self.repo_root)

    def test_valid_relative_markdown_link(self):
        self.write_text("docs/target.md", "# Target\n")
        violations = self.scan_text("[Target](target.md)\n")
        self.assertEqual(violations, [])

    def test_broken_relative_markdown_link(self):
        violations = self.scan_text("# Title\n[Missing](missing.md)\n")
        self.assertEqual(len(violations), 1)
        violation = violations[0]
        self.assertEqual(violation["file"], "docs/guide.md")
        self.assertEqual(violation["line"], 2)
        self.assertEqual(violation["ref_type"], "Markdown Link")
        self.assertEqual(violation["raw_ref"], "missing.md")
        self.assertEqual(violation["reason"], "missing")
        self.assertEqual(violation["resolved_path"], "docs/missing.md")

    def test_valid_repository_root_relative_link(self):
        self.write_text("docs/target.md", "# Target\n")
        self.write_text("README.md", "# Root\n")
        violations = self.scan_text(
            "[Target](/docs/target.md)\n[Root](/README.md)\n",
            relative_path="docs/sub/guide.md",
        )
        self.assertEqual(violations, [])

    def test_valid_parent_directory_reference(self):
        self.write_text("docs/target.md", "# Target\n")
        violations = self.scan_text(
            "[Parent](../target.md)\n",
            relative_path="docs/sub/guide.md",
        )
        self.assertEqual(violations, [])

    def test_directory_reference(self):
        (self.repo_root / "docs" / "assets").mkdir(parents=True)
        violations = self.scan_text("[Assets](assets/)\n")
        self.assertEqual(violations, [])

        broken = self.scan_text("[Assets](missing-assets/)\n")
        self.assertEqual(len(broken), 1)
        self.assertEqual(broken[0]["raw_ref"], "missing-assets/")
        self.assertEqual(broken[0]["reason"], "missing")

    def test_image_reference(self):
        self.write_text("docs/images/logo.png", "not-a-real-png")
        violations = self.scan_text("![Logo](images/logo.png)\n")
        self.assertEqual(violations, [])

        broken = self.scan_text("![Logo](images/missing.png)\n")
        self.assertEqual(len(broken), 1)
        self.assertEqual(broken[0]["ref_type"], "Markdown Image")
        self.assertEqual(broken[0]["raw_ref"], "images/missing.png")

    def test_anchor_only_link(self):
        violations = self.scan_text(
            "[Section](#section)\n"
            "[Top](#)\n"
            "[Code](`#not-a-link`)\n"
        )
        self.assertEqual(violations, [])

    def test_link_containing_fragment(self):
        self.write_text("docs/target.md", "# Section\n")
        violations = self.scan_text(
            "[Target](target.md#section)\n"
            "[Broken](missing.md#section)\n"
        )
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["raw_ref"], "missing.md#section")
        self.assertEqual(violations[0]["resolved_path"].split("#")[0], "docs/missing.md")

    def test_url_encoded_filename(self):
        self.write_text("docs/my guide.md", "# Guide\n")
        violations = self.scan_text("[Guide](my%20guide.md)\n")
        self.assertEqual(violations, [])

        broken = self.scan_text("[Guide](missing%20guide.md)\n")
        self.assertEqual(len(broken), 1)
        self.assertEqual(broken[0]["raw_ref"], "missing%20guide.md")

    def test_markdown_link_with_optional_title(self):
        self.write_text("docs/target.md", "# Target\n")
        violations = self.scan_text(
            '[Double](target.md "Title")\n'
            "[Single](target.md 'Title')\n"
            "[Paren](target.md (Title))\n"
            '[Angle](<target.md> "Title")\n'
        )
        self.assertEqual(violations, [])

        broken = self.scan_text('[Missing](missing.md "Title")\n')
        self.assertEqual(len(broken), 1)
        self.assertEqual(broken[0]["raw_ref"], "missing.md")

    def test_external_url(self):
        violations = self.scan_text(
            "[HTTPS](https://example.com/missing.md)\n"
            "[HTTP](http://example.com/missing.md)\n"
            "[Mail](mailto:docs@example.com)\n"
            "[FTP](ftp://example.com/file.md)\n"
            "[CDN](//cdn.example.com/file.md)\n"
        )
        self.assertEqual(violations, [])

    def test_fenced_code_blocks(self):
        content = (
            "# Guide\n"
            "```markdown\n"
            "[Broken](missing-backtick.md)\n"
            "`missing/backtick.md`\n"
            "```\n"
            "~~~\n"
            "[Broken](missing-tilde.md)\n"
            "`missing/tilde.md`\n"
            "~~~\n"
            "Inline `[Broken](missing-inline.md)` example.\n"
            "[Real](missing-real.md)\n"
        )
        violations = self.scan_text(content)
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["raw_ref"], "missing-real.md")
        self.assertEqual(violations[0]["line"], 11)

    def test_backtick_path_references(self):
        self.write_text("tools/root-tool.py", "print('ok')\n")
        self.write_text("docs/local.json", "{}\n")
        violations = self.scan_text(
            "`local.json`\n"
            "`tools/root-tool.py`\n"
            "`missing/backtick.md`\n"
        )
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["ref_type"], "Backtick Path")
        self.assertEqual(violations[0]["raw_ref"], "missing/backtick.md")
        self.assertEqual(violations[0]["line"], 3)

    def test_repository_path_traversal(self):
        outside_file = self.tmp_path / "outside.md"
        outside_file.write_text("# Outside\n", encoding="utf-8")

        violations = self.scan_text(
            "[Outside](../../outside.md)\n"
            "[Encoded](../../outside%2Emd)\n"
            "`../../outside.md`\n"
        )
        self.assertEqual(len(violations), 3)
        for violation in violations:
            self.assertEqual(violation["reason"], "outside")

    def test_symlink_escaping_repository(self):
        outside_file = self.tmp_path / "outside.md"
        outside_file.write_text("# Outside\n", encoding="utf-8")
        link_path = self.repo_root / "docs" / "escape.md"
        link_path.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.symlink(outside_file, link_path)
        except OSError as exc:
            self.skipTest(f"Symlinks are not supported: {exc}")

        violations = self.scan_text("[Escape](escape.md)\n")
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["reason"], "outside")

    def test_missing_or_unreadable_markdown_file(self):
        missing = self.module.scan_markdown_file(self.repo_root / "docs" / "missing.md", self.repo_root)
        self.assertEqual(len(missing), 1)
        self.assertEqual(missing[0]["ref_type"], "Scan Error")
        self.assertIn("does not exist", missing[0]["message"])

        doc_path = self.write_text("docs/guide.md", "# Guide\n")
        with mock.patch.object(Path, "read_bytes", side_effect=PermissionError(13, "Permission denied")):
            unreadable = self.module.scan_markdown_file(doc_path, self.repo_root)
        self.assertEqual(len(unreadable), 1)
        self.assertEqual(unreadable[0]["ref_type"], "Scan Error")
        self.assertIn("Could not read", unreadable[0]["message"])

    def test_invalid_utf8(self):
        bad_path = self.write_bytes("docs/bad.md", b"# Bad\n\xff\xfe\n")
        entries = self.module.scan_markdown_file(bad_path, self.repo_root)
        self.assertEqual(len(entries), 1)
        self.assertEqual(entries[0]["ref_type"], "Scan Error")
        self.assertIn("Invalid UTF-8", entries[0]["message"])

        result = self.module.check_repository(self.repo_root)
        self.assertEqual(result["violations"], [])
        self.assertEqual(len(result["scan_errors"]), 1)

        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            with self.assertRaises(SystemExit) as context:
                self.module.main(self.repo_root)
        self.assertEqual(context.exception.code, self.module.EXIT_SCAN_ERRORS)
        self.assertIn("Scan Errors:", output.getvalue())
        self.assertIn("Invalid UTF-8", output.getvalue())

    def test_deterministic_diagnostic_ordering(self):
        self.write_text("z.md", "[B](missing-b.md) [A](missing-a.md)\n")
        self.write_text("a.md", "# A\n[Missing](missing-root.md)\n")
        self.write_text("sub/m.md", "[Missing](missing-sub.md)\n")

        first = self.module.check_repository(self.repo_root)
        second = self.module.check_repository(self.repo_root)
        self.assertEqual(first, second)
        self.assertEqual(first["scanned"], 3)
        self.assertEqual(first["scan_errors"], [])
        self.assertEqual(
            [(entry["file"], entry["line"], entry["raw_ref"]) for entry in first["violations"]],
            [
                ("a.md", 2, "missing-root.md"),
                ("sub/m.md", 1, "missing-sub.md"),
                ("z.md", 1, "missing-a.md"),
                ("z.md", 1, "missing-b.md"),
            ],
        )
        for entry in first["violations"]:
            self.assertFalse(Path(entry["file"]).is_absolute())

    def test_cli_exit_codes_and_offline_output(self):
        self.write_text("docs/guide.md", "[Target](target.md)\n")
        self.write_text("docs/target.md", "# Target\n")

        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            with self.assertRaises(SystemExit) as context:
                self.module.main(self.repo_root)
        self.assertEqual(context.exception.code, self.module.EXIT_SUCCESS)
        self.assertIn("Scanned 2 Markdown files.", output.getvalue())
        self.assertIn("Found 0 broken path references.", output.getvalue())
        self.assertIn("Found 0 scan errors.", output.getvalue())

        self.write_text("docs/guide.md", "[Missing](missing.md)\n")
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            with self.assertRaises(SystemExit) as context:
                self.module.main(self.repo_root)
        self.assertEqual(context.exception.code, self.module.EXIT_BROKEN_REFERENCES)
        self.assertIn("Broken References:", output.getvalue())
        self.assertIn("[DRIFT] docs/guide.md:1 (Markdown Link): 'missing.md' does not exist.", output.getvalue())


if __name__ == "__main__":
    unittest.main()
