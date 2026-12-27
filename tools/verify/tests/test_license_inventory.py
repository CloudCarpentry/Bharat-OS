"""Unit tests for tools/verify/license_inventory.py (Task FB-007).

Uses only Python standard-library unittest and temporary directories.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout, redirect_stderr
from pathlib import Path
from unittest import mock

# Add tools/ to import path (matching test_kernel_verifier.py convention)
sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from verify import license_inventory as li


MIT_TEXT = (
    "MIT License\n\n"
    "Copyright (c) 2026 Example Author\n\n"
    "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
    "of this software and associated documentation files (the \"Software\"), to deal\n"
    "in the Software without restriction, including without limitation the rights\n"
    "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
    "copies of the Software.\n"
)

APACHE_TEXT = (
    "Apache License\n"
    "Version 2.0, January 2004\n"
    "http://www.apache.org/licenses/\n"
)


class TestLicenseInventory(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.repo_root = Path(self._tmp.name) / "repo"
        self.repo_root.mkdir()
        self.third_party = self.repo_root / "third_party"
        self.third_party.mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_text(self, rel_path: str, content: str) -> Path:
        full = self.repo_root / rel_path
        full.parent.mkdir(parents=True, exist_ok=True)
        full.write_text(content, encoding="utf-8", newline="\n")
        return full

    def run_cli(self, *args: str) -> tuple[int, str, str]:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with redirect_stdout(out_buf), redirect_stderr(err_buf):
            code = li.main(list(args))
        return code, out_buf.getvalue(), err_buf.getvalue()

    def _create_complete_component(self, comp_rel: str = "third_party/alpha") -> Path:
        self.write_text(
            f"{comp_rel}/SOURCE.json",
            json.dumps(
                {
                    "name": "AlphaLib",
                    "version": "2.3.4",
                    "commit": "0123456789abcdef0123456789abcdef01234567",
                    "repository": "https://example.org/alphalib",
                    "license": "MIT",
                    "local_patches": [],
                }
            ),
        )
        self.write_text(f"{comp_rel}/VERSION", "2.3.4\n")
        self.write_text(
            f"{comp_rel}/README.bharat.md",
            "# AlphaLib\n* **Upstream:** https://example.org/alphalib\n* **License:** MIT\n",
        )
        self.write_text(
            f"{comp_rel}/PATCHES.md",
            "# Local Patches\n\nNo local patches are applied.\n",
        )
        return self.write_text(f"{comp_rel}/LICENSE", MIT_TEXT)

    # 1. Component with complete metadata
    def test_01_component_with_complete_metadata(self) -> None:
        lic_path = self._create_complete_component("third_party/alpha")
        expected_sha = hashlib.sha256(lic_path.read_bytes()).hexdigest()

        report, had_err = li.run_inventory(self.repo_root, ["third_party"])
        self.assertFalse(had_err)
        self.assertEqual(report["summary"]["component_count"], 1)
        self.assertEqual(report["summary"]["components_with_license_evidence"], 1)
        self.assertEqual(report["summary"]["components_missing_license_evidence"], 0)

        comp = report["components"][0]
        self.assertEqual(comp["component"], "alpha")
        self.assertEqual(comp["statuses"], [li.STATUS_LICENSE_EVIDENCE_FOUND])
        self.assertEqual(comp["resolved"]["name"]["value"], "AlphaLib")
        self.assertEqual(comp["resolved"]["version"]["value"], "2.3.4")
        self.assertEqual(
            comp["resolved"]["repository_url"]["value"],
            "https://example.org/alphalib",
        )
        self.assertEqual(
            comp["resolved"]["revision"]["value"],
            "0123456789abcdef0123456789abcdef01234567",
        )
        self.assertEqual(comp["resolved"]["license_expression"]["value"], "MIT")
        self.assertEqual(comp["resolved"]["license_expression"]["origin"], "local")
        self.assertEqual(len(comp["license_files"]), 1)
        self.assertEqual(comp["license_files"][0]["path"], "third_party/alpha/LICENSE")
        self.assertEqual(comp["license_files"][0]["sha256"], expected_sha)
        # Heuristic match is explicitly marked heuristic
        heur = comp["license_files"][0]["heuristic_matches"]
        self.assertEqual(len(heur), 1)
        self.assertEqual(heur[0]["candidate_id"], "MIT")
        self.assertEqual(heur[0]["confidence"], "heuristic")

    # 2. Component without license evidence
    def test_02_component_without_license_evidence(self) -> None:
        self.write_text("third_party/nolic/README.md", "# NoLic\nVersion: 1.0.0\n")

        report, had_err = li.run_inventory(self.repo_root, ["third_party"])
        self.assertFalse(had_err)
        self.assertEqual(report["summary"]["components_missing_license_evidence"], 1)
        comp = report["components"][0]
        self.assertIn(li.STATUS_LICENSE_EVIDENCE_MISSING, comp["statuses"])
        self.assertNotIn(li.STATUS_LICENSE_EVIDENCE_FOUND, comp["statuses"])
        self.assertIn(li.STATUS_SOURCE_UNKNOWN, comp["statuses"])
        self.assertIn(li.STATUS_REVISION_UNKNOWN, comp["statuses"])
        self.assertIn(li.STATUS_LICENSE_ID_UNKNOWN, comp["statuses"])
        self.assertEqual(comp["license_files"], [])

    # 3. Component with multiple license files
    def test_03_component_with_multiple_license_files(self) -> None:
        self.write_text("third_party/multi/LICENSE", MIT_TEXT)
        self.write_text("third_party/multi/COPYING.LESSER", APACHE_TEXT)
        self.write_text("third_party/multi/NOTICE", "Copyright 2026 Multi Contributors\n")

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        comp = report["components"][0]
        paths = [lf["path"] for lf in comp["license_files"]]
        self.assertEqual(
            paths,
            [
                "third_party/multi/COPYING.LESSER",
                "third_party/multi/LICENSE",
                "third_party/multi/NOTICE",
            ],
        )
        finding_codes = {f["code"] for f in comp["findings"]}
        self.assertIn("MULTIPLE_LICENSE_FILES", finding_codes)

    # 4. Component with missing version
    def test_04_component_with_missing_version(self) -> None:
        self.write_text("third_party/noversion/LICENSE", MIT_TEXT)
        self.write_text(
            "third_party/noversion/SOURCE.json",
            json.dumps(
                {
                    "name": "NoVer",
                    "repository": "https://example.org/nover",
                    "commit": "deadbeef",
                    "license": "MIT",
                }
            ),
        )

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        comp = report["components"][0]
        self.assertEqual(comp["resolved"]["version"]["value"], li.UNKNOWN)
        self.assertIn(li.STATUS_VERSION_UNKNOWN, comp["statuses"])
        self.assertEqual(
            report["summary"]["unknown_metadata_counts"]["version_unknown"], 1
        )

    # 5. Invalid SOURCE.json
    def test_05_invalid_source_json(self) -> None:
        self.write_text("third_party/brokenjson/LICENSE", MIT_TEXT)
        self.write_text("third_party/brokenjson/SOURCE.json", "{not valid json")

        report, had_err = li.run_inventory(self.repo_root, ["third_party"])
        self.assertFalse(had_err)
        comp = report["components"][0]
        self.assertIn(li.STATUS_METADATA_INVALID, comp["statuses"])
        self.assertIn(li.STATUS_LICENSE_EVIDENCE_FOUND, comp["statuses"])
        self.assertEqual(report["summary"]["metadata_invalid_count"], 1)

    # 6. Nested upstream license documents
    def test_06_nested_upstream_license_documents(self) -> None:
        self.write_text("third_party/nested/upstream/LICENSE.md", APACHE_TEXT)
        self.write_text("third_party/nested/upstream/src/sub/LICENSE.txt", MIT_TEXT)
        self.write_text(
            "third_party/nested/upstream/LICENSES/CustomRef.txt",
            "SPDX-License-Identifier: Zlib\nCustom zlib text.\n",
        )
        # Generated build directory should be excluded
        self.write_text("third_party/nested/build/LICENSE", MIT_TEXT)
        # Source file named license_check.c should not match
        self.write_text("third_party/nested/upstream/src/license_check.c", "int x = 0;\n")

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        comp = report["components"][0]
        paths = [lf["path"] for lf in comp["license_files"]]
        self.assertEqual(
            paths,
            [
                "third_party/nested/upstream/LICENSE.md",
                "third_party/nested/upstream/LICENSES/CustomRef.txt",
                "third_party/nested/upstream/src/sub/LICENSE.txt",
            ],
        )
        for lf in comp["license_files"]:
            self.assertEqual(lf["scope"], "upstream")

    # 7. SPDX expressions with AND, OR and WITH
    def test_07_spdx_expressions_and_or_with(self) -> None:
        expr = "(Apache-2.0 OR GPL-2.0-or-later) AND (GPL-2.0-only WITH Classpath-exception-2.0)"
        self.write_text(
            "third_party/spdxcomp/SOURCE.json",
            json.dumps(
                {
                    "name": "SpdxComp",
                    "version": "1.0.0",
                    "repository": "https://example.org/spdx",
                    "commit": "abcdef1234",
                    "license": expr,
                }
            ),
        )
        self.write_text(
            "third_party/spdxcomp/LICENSE",
            f"SPDX-License-Identifier: {expr}\n",
        )

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        comp = report["components"][0]
        lic = comp["resolved"]["license_expression"]
        self.assertEqual(lic["value"], expr)
        self.assertEqual(lic["operators"], ["AND", "OR", "WITH"])
        self.assertEqual(
            lic["identifiers"],
            [
                "Apache-2.0",
                "Classpath-exception-2.0",
                "GPL-2.0-only",
                "GPL-2.0-or-later",
            ],
        )
        finding_codes = {f["code"] for f in comp["findings"]}
        self.assertIn("COMPOUND_LICENSE_EXPRESSION", finding_codes)

    # 8. Symlink escaping the repository
    def test_08_symlink_escaping_repository(self) -> None:
        outside_dir = Path(self._tmp.name) / "outside_secret"
        outside_dir.mkdir()
        outside_license = outside_dir / "LICENSE"
        outside_license.write_text(MIT_TEXT, encoding="utf-8")

        comp_dir = self.third_party / "symcomp"
        comp_dir.mkdir()
        link_path = comp_dir / "LICENSE"

        created_real_symlink = False
        try:
            os.symlink(outside_license, link_path)
            created_real_symlink = True
        except (OSError, NotImplementedError):
            created_real_symlink = False

        if created_real_symlink:
            report, had_err = li.run_inventory(self.repo_root, ["third_party"])
            self.assertFalse(had_err)
            comp = report["components"][0]
            self.assertEqual(comp["license_files"], [])
            self.assertIn(li.STATUS_LICENSE_EVIDENCE_MISSING, comp["statuses"])
            finding_codes = {f["code"] for f in comp["findings"]}
            self.assertIn("SYMLINK_ESCAPES_REPO", finding_codes)
            # Ensure outside absolute path is not leaked in deterministic output
            serialized = li.format_json(report)
            self.assertNotIn("outside_secret", serialized)
        else:
            # Verify boundary check logic directly when OS disallows unprivileged symlinks
            self.assertFalse(li.is_within_repo(outside_license, self.repo_root))
            self.assertTrue(li.is_within_repo(comp_dir, self.repo_root))

    # 9. Duplicate license filenames and evidence hashes
    def test_09_duplicate_license_filenames_and_hashes(self) -> None:
        self.write_text("third_party/dupcomp/LICENSE", MIT_TEXT)
        self.write_text("third_party/dupcomp/upstream/sub1/LICENSE", MIT_TEXT)
        self.write_text("third_party/dupcomp/upstream/sub2/LICENSE", APACHE_TEXT)

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        comp = report["components"][0]
        self.assertEqual(len(comp["license_files"]), 3)
        self.assertIn("LICENSE", comp["duplicate_license_filenames"])
        self.assertEqual(
            comp["duplicate_license_filenames"]["LICENSE"],
            [
                "third_party/dupcomp/LICENSE",
                "third_party/dupcomp/upstream/sub1/LICENSE",
                "third_party/dupcomp/upstream/sub2/LICENSE",
            ],
        )
        mit_sha = hashlib.sha256(MIT_TEXT.encode("utf-8")).hexdigest()
        self.assertIn(mit_sha, comp["duplicate_license_hashes"])
        self.assertEqual(
            comp["duplicate_license_hashes"][mit_sha],
            [
                "third_party/dupcomp/LICENSE",
                "third_party/dupcomp/upstream/sub1/LICENSE",
            ],
        )

    # 10. Missing or unreadable directories
    def test_10_missing_or_unreadable_directories(self) -> None:
        code, stdout, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--directory",
            "does_not_exist",
            "--format",
            "json",
        )
        self.assertEqual(code, 2)
        parsed = json.loads(stdout)
        self.assertGreaterEqual(parsed["summary"]["scan_error_count"], 1)

        # Missing repo root also returns exit code 2
        code_root, _, _ = self.run_cli(
            "--repo-root", str(self.repo_root / "no_such_root")
        )
        self.assertEqual(code_root, 2)

        # Unreadable component directory (simulated deterministically across OSes)
        unreadable_comp = self.third_party / "unreadable"
        unreadable_comp.mkdir()
        real_scandir = os.scandir

        def fake_scandir(path):  # type: ignore[no-untyped-def]
            if Path(path).resolve() == unreadable_comp.resolve():
                raise PermissionError("access denied")
            return real_scandir(path)

        with mock.patch("os.scandir", side_effect=fake_scandir):
            code_perm, out_perm, _ = self.run_cli(
                "--repo-root", str(self.repo_root), "--format", "json"
            )
        self.assertEqual(code_perm, 2)
        parsed_perm = json.loads(out_perm)
        self.assertIn(li.STATUS_SCAN_ERROR, parsed_perm["components"][0]["statuses"])

    # 11. Deterministic JSON output
    def test_11_deterministic_json_output(self) -> None:
        self._create_complete_component("third_party/zeta")
        self._create_complete_component("third_party/beta")

        code1, out1, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        code2, out2, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code1, 0)
        self.assertEqual(code2, 0)
        self.assertEqual(out1, out2)
        # No machine-specific absolute paths in deterministic JSON output
        self.assertNotIn(str(self.repo_root), out1)
        self.assertNotIn(self.repo_root.as_posix(), out1)
        parsed = json.loads(out1)
        self.assertEqual(
            [c["component"] for c in parsed["components"]], ["beta", "zeta"]
        )

    # 12. Strict-mode behavior
    def test_12_strict_mode_behavior(self) -> None:
        self._create_complete_component("third_party/complete_one")

        # Complete component passes strict mode (exit 0)
        code_ok, _, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--strict", "--format", "json"
        )
        self.assertEqual(code_ok, 0)

        # Adding a component missing revision causes strict mode failure (exit 1)
        self.write_text("third_party/incomplete_one/LICENSE", MIT_TEXT)
        self.write_text(
            "third_party/incomplete_one/README.md",
            "Version: 1.0\nSource: https://example.org/inc\nLicense: MIT\n",
        )
        code_strict_fail, out_strict, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--strict", "--format", "json"
        )
        self.assertEqual(code_strict_fail, 1)
        parsed = json.loads(out_strict)
        violations = parsed["strict_mode_policy"]["violations"]
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["component"], "incomplete_one")
        self.assertIn(li.STATUS_REVISION_UNKNOWN, violations[0]["failed_statuses"])

        # Non-strict mode still exits 0
        code_non_strict, _, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code_non_strict, 0)

    # 13. Dynamically discovered components (including additional --directory)
    def test_13_dynamically_discovered_components(self) -> None:
        self._create_complete_component("third_party/custom_widget_xyz")
        self._create_complete_component("vendor_extra/custom_crypto_abc")

        code, out, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--directory",
            "third_party",
            "--directory",
            "vendor_extra",
            "--format",
            "json",
        )
        self.assertEqual(code, 0)
        parsed = json.loads(out)
        self.assertEqual(parsed["summary"]["component_count"], 2)
        discovered = [(c["scan_root"], c["component"]) for c in parsed["components"]]
        self.assertEqual(
            discovered,
            [
                ("third_party", "custom_widget_xyz"),
                ("vendor_extra", "custom_crypto_abc"),
            ],
        )

    # 14. Invalid metadata types
    def test_14_invalid_metadata_types(self) -> None:
        # Case A: root is a list instead of object
        self.write_text("third_party/badroot/LICENSE", MIT_TEXT)
        self.write_text("third_party/badroot/SOURCE.json", json.dumps(["not", "an", "object"]))

        # Case B: wrong field types inside object
        self.write_text("third_party/badfields/LICENSE", MIT_TEXT)
        self.write_text(
            "third_party/badfields/SOURCE.json",
            json.dumps(
                {
                    "name": "BadFields",
                    "version": 123,
                    "license": ["MIT"],
                    "local_patches": 42,
                }
            ),
        )

        report, had_err = li.run_inventory(self.repo_root, ["third_party"])
        self.assertFalse(had_err)
        by_name = {c["component"]: c for c in report["components"]}
        self.assertIn(li.STATUS_METADATA_INVALID, by_name["badroot"]["statuses"])
        self.assertIn(li.STATUS_METADATA_INVALID, by_name["badfields"]["statuses"])
        self.assertEqual(by_name["badfields"]["resolved"]["version"]["value"], li.UNKNOWN)
        self.assertEqual(
            by_name["badfields"]["resolved"]["license_expression"]["value"], li.UNKNOWN
        )

    # Additional format checks (text & markdown + disclaimer)
    def test_15_text_and_markdown_formats_and_disclaimer(self) -> None:
        self._create_complete_component("third_party/alpha")

        code_txt, out_txt, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "text"
        )
        self.assertEqual(code_txt, 0)
        self.assertIn("Component: alpha (third_party/alpha)", out_txt)
        self.assertIn("do not constitute legal advice", out_txt)

        code_md, out_md, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "markdown"
        )
        self.assertEqual(code_md, 0)
        self.assertIn("# Bharat-OS Third-Party License and Dependency Inventory", out_md)
        self.assertIn("### `alpha` (`third_party/alpha`)", out_md)
        self.assertIn("do not constitute legal advice", out_md)


if __name__ == "__main__":
    unittest.main()
