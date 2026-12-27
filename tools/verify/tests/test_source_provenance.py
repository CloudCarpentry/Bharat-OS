"""Unit tests for tools/verify/source_provenance.py (Task FB-007B).

Uses only Python standard-library unittest and temporary directories with
synthetic archive fixtures. Never modifies repository files or accesses the
network.
"""

from __future__ import annotations

import hashlib
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import Any, Dict, Optional

# Add tools/ to import path (matching test_license_inventory.py convention)
sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from verify import source_provenance as sp


VALID_COMMIT_SHA1 = "a50fc40e83ef724560a6aeb011f0088df63ea24a"
VALID_COMMIT_SHA256 = "0123456789abcdef" * 4
VALID_ARCHIVE_BYTES = b"synthetic-upstream-release-archive-payload\n" * 4096  # > 64 KiB for streaming
VALID_ARCHIVE_SHA256 = hashlib.sha256(VALID_ARCHIVE_BYTES).hexdigest()


class TestSourceProvenance(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = Path(self._tmp.name)
        self.repo_root = self.tmp_root / "repo"
        self.repo_root.mkdir()
        self.third_party = self.repo_root / "third_party"
        self.third_party.mkdir()
        self.archives_dir = self.tmp_root / "local_archives"
        self.archives_dir.mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_text(self, rel_path: str, content: str) -> Path:
        full = self.repo_root / rel_path
        full.parent.mkdir(parents=True, exist_ok=True)
        full.write_text(content, encoding="utf-8", newline="\n")
        return full

    def write_archive(self, filename: str, payload: bytes) -> Path:
        archive_path = self.archives_dir / filename
        archive_path.write_bytes(payload)
        return archive_path

    def run_cli(self, *args: str) -> tuple[int, str, str]:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with redirect_stdout(out_buf), redirect_stderr(err_buf):
            code = sp.main(list(args))
        return code, out_buf.getvalue(), err_buf.getvalue()

    def create_valid_component(
        self,
        comp_rel: str = "third_party/alpha",
        *,
        overrides: Optional[Dict[str, Any]] = None,
    ) -> None:
        source_data: Dict[str, Any] = {
            "name": "AlphaLib",
            "version": "2.3.4",
            "tag": "v2.3.4",
            "commit": VALID_COMMIT_SHA1,
            "repository": "https://example.org/alphalib",
            "license": "MIT",
            "archive_sha256": VALID_ARCHIVE_SHA256,
            "vendoring_method": "verified release archive",
            "local_patches": [],
        }
        if overrides:
            for k, v in overrides.items():
                if v is None:
                    source_data.pop(k, None)
                else:
                    source_data[k] = v

        self.write_text(f"{comp_rel}/SOURCE.json", json.dumps(source_data, indent=2))
        self.write_text(f"{comp_rel}/VERSION", "2.3.4\n")
        self.write_text(
            f"{comp_rel}/README.bharat.md",
            "# AlphaLib\n* **Upstream:** https://example.org/alphalib\n",
        )
        self.write_text(
            f"{comp_rel}/PATCHES.md",
            "# Local Patches\n\nNo local patches are applied.\n",
        )

    # 1. Valid provenance metadata
    def test_01_valid_provenance_metadata(self) -> None:
        self.create_valid_component("third_party/alpha")

        code, stdout, stderr = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0, msg=stderr)
        report = json.loads(stdout)
        self.assertEqual(report["summary"]["component_count"], 1)

        comp = report["components"][0]
        self.assertEqual(comp["component"], "alpha")
        self.assertIn(sp.STATUS_METADATA_VALID, comp["statuses"])
        self.assertIn(sp.STATUS_IMMUTABLE_REVISION_DECLARED, comp["statuses"])
        self.assertIn(sp.STATUS_UPSTREAM_REVISION_NOT_VERIFIED, comp["statuses"])
        self.assertIn(sp.STATUS_ARCHIVE_NOT_PROVIDED, comp["statuses"])
        # Valid metadata alone must NOT produce ARCHIVE_HASH_MATCH
        self.assertNotIn(sp.STATUS_ARCHIVE_HASH_MATCH, comp["statuses"])
        self.assertEqual(
            comp["archive_verification"]["state"], sp.ARCHIVE_STATE_NOT_PERFORMED
        )
        self.assertEqual(
            comp["archive_verification"]["expected_archive_sha256"],
            VALID_ARCHIVE_SHA256,
        )
        self.assertIsNone(comp["archive_verification"]["calculated_archive_sha256"])
        self.assertEqual(comp["missing_metadata"], [])
        self.assertEqual(comp["invalid_metadata"], [])
        self.assertEqual(
            comp["evidence_sources"],
            [
                "third_party/alpha/PATCHES.md",
                "third_party/alpha/README.bharat.md",
                "third_party/alpha/SOURCE.json",
                "third_party/alpha/VERSION",
            ],
        )

    # 2. Missing SOURCE.json
    def test_02_missing_source_json(self) -> None:
        self.write_text(
            "third_party/nometa/README.md",
            "# NoMeta\n\nVersion: 1.2.0\nSource: https://example.org/nometa\n",
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        comp = json.loads(stdout)["components"][0]
        self.assertIn(sp.STATUS_METADATA_MISSING, comp["statuses"])
        self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
        self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
        self.assertIn(sp.STATUS_ARCHIVE_NOT_PROVIDED, comp["statuses"])
        self.assertEqual(comp["provenance"]["version"]["value"], "1.2.0")
        self.assertEqual(
            comp["provenance"]["repository_url"]["value"],
            "https://example.org/nometa",
        )
        self.assertIn("SOURCE.json", comp["missing_metadata"])
        self.assertIn("archive_sha256", comp["missing_metadata"])
        self.assertIn("revision", comp["missing_metadata"])

    # 3. Placeholder archive checksum
    def test_03_placeholder_archive_checksum(self) -> None:
        for token in ("placeholder", "TODO", "UNKNOWN", "TBD"):
            with self.subTest(placeholder=token):
                comp_name = f"ph_{token.lower()}"
                self.create_valid_component(
                    f"third_party/{comp_name}",
                    overrides={"archive_sha256": token},
                )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        by_name = {c["component"]: c for c in json.loads(stdout)["components"]}
        for token in ("placeholder", "TODO", "UNKNOWN", "TBD"):
            comp = by_name[f"ph_{token.lower()}"]
            self.assertIn(sp.STATUS_PLACEHOLDER_VALUE, comp["statuses"])
            self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
            self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
            self.assertEqual(
                comp["archive_verification"]["expected_archive_sha256"], token
            )

    # 4. Invalid SHA-256 length
    def test_04_invalid_sha256_length(self) -> None:
        self.create_valid_component(
            "third_party/shortsha",
            overrides={"archive_sha256": "deadbeef" * 4},  # 32 hex chars
        )
        self.create_valid_component(
            "third_party/longsha",
            overrides={"archive_sha256": "a" * 65},
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        by_name = {c["component"]: c for c in json.loads(stdout)["components"]}
        for name in ("shortsha", "longsha"):
            comp = by_name[name]
            self.assertIn(sp.STATUS_METADATA_INVALID, comp["statuses"])
            self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
            self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
            self.assertTrue(
                any("64 hexadecimal characters" in err for err in comp["invalid_metadata"])
            )

    # 5. Invalid checksum characters
    def test_05_invalid_checksum_characters(self) -> None:
        bad_hex = "g" * 64  # exact length 64, non-hex
        self.create_valid_component(
            "third_party/badhex",
            overrides={"archive_sha256": bad_hex},
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        comp = json.loads(stdout)["components"][0]
        self.assertIn(sp.STATUS_METADATA_INVALID, comp["statuses"])
        self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
        self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
        self.assertTrue(
            any("non-hexadecimal" in err for err in comp["invalid_metadata"])
        )

    # 6. Valid local archive checksum (streaming > 64 KiB)
    def test_06_valid_local_archive_checksum(self) -> None:
        self.create_valid_component(
            "third_party/alpha",
            overrides={"archive_sha256": VALID_ARCHIVE_SHA256.upper()},
        )
        archive_file = self.write_archive("alpha-2.3.4.tar.gz", VALID_ARCHIVE_BYTES)

        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive_file}",
            "--format",
            "json",
        )
        self.assertEqual(code, 0, msg=stderr)
        comp = json.loads(stdout)["components"][0]
        self.assertIn(sp.STATUS_ARCHIVE_HASH_MATCH, comp["statuses"])
        self.assertNotIn(sp.STATUS_ARCHIVE_NOT_PROVIDED, comp["statuses"])
        self.assertEqual(comp["archive_verification"]["state"], sp.ARCHIVE_STATE_MATCH)
        self.assertEqual(
            comp["archive_verification"]["calculated_archive_sha256"],
            VALID_ARCHIVE_SHA256,
        )
        self.assertEqual(
            comp["archive_verification"]["archive_size_bytes"],
            len(VALID_ARCHIVE_BYTES),
        )
        # Matching checksum must still note upstream origin is not proven
        finding_codes = {f["code"] for f in comp["findings"]}
        self.assertIn("ARCHIVE_UPSTREAM_ORIGIN_NOT_PROVEN", finding_codes)

    # 7. Archive checksum mismatch
    def test_07_archive_checksum_mismatch(self) -> None:
        self.create_valid_component("third_party/alpha")
        tampered = self.write_archive(
            "alpha-tampered.tar.gz", VALID_ARCHIVE_BYTES + b"tampered"
        )
        tampered_sha = hashlib.sha256(VALID_ARCHIVE_BYTES + b"tampered").hexdigest()

        # Checksum mismatch must return exit code 1 even without --strict
        code, stdout, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={tampered}",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        report = json.loads(stdout)
        self.assertEqual(report["summary"]["archive_mismatch_count"], 1)
        comp = report["components"][0]
        self.assertIn(sp.STATUS_ARCHIVE_HASH_MISMATCH, comp["statuses"])
        self.assertEqual(
            comp["archive_verification"]["state"], sp.ARCHIVE_STATE_MISMATCH
        )
        self.assertEqual(
            comp["archive_verification"]["expected_archive_sha256"],
            VALID_ARCHIVE_SHA256,
        )
        self.assertEqual(
            comp["archive_verification"]["calculated_archive_sha256"],
            tampered_sha,
        )

    # 8. Missing local archive
    def test_08_missing_local_archive(self) -> None:
        self.create_valid_component("third_party/alpha")
        missing_archive = self.archives_dir / "does-not-exist.tar.gz"

        code, stdout, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={missing_archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 2)
        comp = json.loads(stdout)["components"][0]
        self.assertIn(sp.STATUS_SCAN_ERROR, comp["statuses"])
        self.assertEqual(comp["archive_verification"]["state"], sp.ARCHIVE_STATE_ERROR)
        self.assertIsNone(comp["archive_verification"]["calculated_archive_sha256"])

    # 9. Unknown or ambiguous component mapping
    def test_09_unknown_or_ambiguous_component_mapping(self) -> None:
        self.create_valid_component("third_party/shared")
        self.create_valid_component("vendor_extra/shared")
        archive_file = self.write_archive("shared.tar.gz", VALID_ARCHIVE_BYTES)

        # Case A: unknown component name
        code_unk, out_unk, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"nonexistent={archive_file}",
            "--format",
            "json",
        )
        self.assertEqual(code_unk, 2)
        top_codes_unk = {f["code"] for f in json.loads(out_unk)["top_level_findings"]}
        self.assertIn("UNKNOWN_COMPONENT_MAPPING", top_codes_unk)

        # Case B: ambiguous short name across two scan roots
        code_amb, out_amb, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--directory",
            "third_party",
            "--directory",
            "vendor_extra",
            "--archive",
            f"shared={archive_file}",
            "--format",
            "json",
        )
        self.assertEqual(code_amb, 2)
        top_codes_amb = {f["code"] for f in json.loads(out_amb)["top_level_findings"]}
        self.assertIn("AMBIGUOUS_COMPONENT_MAPPING", top_codes_amb)

        # Case C: duplicate mapping for the same component
        code_dup, out_dup, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"third_party/shared={archive_file}",
            "--archive",
            f"shared={archive_file}",
            "--format",
            "json",
        )
        self.assertEqual(code_dup, 2)
        top_codes_dup = {f["code"] for f in json.loads(out_dup)["top_level_findings"]}
        self.assertIn("AMBIGUOUS_COMPONENT_MAPPING", top_codes_dup)

        # Case D: malformed --archive argument without '='
        code_syn, _, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            "shared_without_equals",
        )
        self.assertEqual(code_syn, 2)

    # 10. Malformed metadata
    def test_10_malformed_metadata(self) -> None:
        self.write_text("third_party/broken/SOURCE.json", "{not valid json")

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 2)
        comp = json.loads(stdout)["components"][0]
        self.assertIn(sp.STATUS_METADATA_INVALID, comp["statuses"])
        self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
        self.assertTrue(
            any("malformed JSON" in err for err in comp["invalid_metadata"])
        )

    # 11. Mutable upstream revision
    def test_11_mutable_upstream_revision(self) -> None:
        self.create_valid_component(
            "third_party/branchrev",
            overrides={"commit": "main"},
        )
        self.create_valid_component(
            "third_party/shortrev",
            overrides={"commit": "a50fc40"},
        )
        self.create_valid_component(
            "third_party/tagonly",
            overrides={"commit": None, "tag": "v1.0.0"},
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        by_name = {c["component"]: c for c in json.loads(stdout)["components"]}
        for name in ("branchrev", "shortrev", "tagonly"):
            comp = by_name[name]
            self.assertIn(sp.STATUS_MUTABLE_REVISION_DECLARED, comp["statuses"])
            self.assertIn(sp.STATUS_UPSTREAM_REVISION_NOT_VERIFIED, comp["statuses"])
            self.assertNotIn(sp.STATUS_IMMUTABLE_REVISION_DECLARED, comp["statuses"])

    # 12. Declared immutable revision (SHA-1 40-hex and SHA-256 64-hex)
    def test_12_declared_immutable_revision(self) -> None:
        self.create_valid_component(
            "third_party/sha1comp",
            overrides={"commit": VALID_COMMIT_SHA1},
        )
        self.create_valid_component(
            "third_party/sha256comp",
            overrides={"commit": VALID_COMMIT_SHA256},
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        by_name = {c["component"]: c for c in json.loads(stdout)["components"]}
        for name in ("sha1comp", "sha256comp"):
            comp = by_name[name]
            self.assertIn(sp.STATUS_IMMUTABLE_REVISION_DECLARED, comp["statuses"])
            self.assertIn(sp.STATUS_UPSTREAM_REVISION_NOT_VERIFIED, comp["statuses"])
            self.assertNotIn(sp.STATUS_MUTABLE_REVISION_DECLARED, comp["statuses"])

    # 13. Invalid metadata field types
    def test_13_invalid_metadata_field_types(self) -> None:
        # Case A: root is a JSON list instead of object
        self.write_text("third_party/listroot/SOURCE.json", json.dumps(["invalid"]))

        # Case B: invalid field types and empty strings
        self.write_text(
            "third_party/badtypes/SOURCE.json",
            json.dumps(
                {
                    "name": 123,
                    "version": "",
                    "repository": ["https://example.org/repo"],
                    "commit": True,
                    "archive_sha256": 999999,
                    "vendoring_method": {},
                    "local_patches": 42,
                }
            ),
        )

        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "json"
        )
        self.assertEqual(code, 0)
        by_name = {c["component"]: c for c in json.loads(stdout)["components"]}
        self.assertIn(sp.STATUS_METADATA_INVALID, by_name["listroot"]["statuses"])
        self.assertIn(sp.STATUS_METADATA_INVALID, by_name["badtypes"]["statuses"])
        self.assertNotIn(sp.STATUS_METADATA_VALID, by_name["badtypes"]["statuses"])
        self.assertGreaterEqual(len(by_name["badtypes"]["invalid_metadata"]), 6)

    # 14. Deterministic JSON output (and no timestamps / host absolute paths)
    def test_14_deterministic_json_output(self) -> None:
        self.create_valid_component("third_party/zeta")
        self.create_valid_component("third_party/beta")
        archive_file = self.write_archive("beta-2.3.4.tar.gz", VALID_ARCHIVE_BYTES)

        code1, out1, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"beta={archive_file}",
            "--format",
            "json",
        )
        code2, out2, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"beta={archive_file}",
            "--format",
            "json",
        )
        self.assertEqual(code1, 0)
        self.assertEqual(code2, 0)
        self.assertEqual(out1, out2)

        # Ensure no machine-specific absolute paths leak into default JSON output
        self.assertNotIn(str(self.repo_root), out1)
        self.assertNotIn(self.repo_root.as_posix(), out1)
        self.assertNotIn(str(self.archives_dir), out1)
        self.assertNotIn(self.archives_dir.as_posix(), out1)

        parsed = json.loads(out1)
        self.assertEqual(
            [c["component"] for c in parsed["components"]], ["beta", "zeta"]
        )
        # External archive is recorded by filename only
        beta_av = parsed["components"][0]["archive_verification"]
        self.assertEqual(beta_av["archive_path"], "beta-2.3.4.tar.gz")
        self.assertEqual(beta_av["archive_path_scope"], "external")

    # 15. Strict-mode behavior
    def test_15_strict_mode_behavior(self) -> None:
        self.create_valid_component("third_party/alpha")
        archive_file = self.write_archive("alpha-2.3.4.tar.gz", VALID_ARCHIVE_BYTES)

        # Strict mode FAILS when archive is not provided
        code_no_arch, out_no_arch, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--strict", "--format", "json"
        )
        self.assertEqual(code_no_arch, 1)
        violations = json.loads(out_no_arch)["strict_mode_policy"]["violations"]
        self.assertEqual(len(violations), 1)
        self.assertIn(sp.STATUS_ARCHIVE_NOT_PROVIDED, violations[0]["reasons"])

        # Strict mode PASSES when metadata is valid, revision is immutable, and archive matches
        code_pass, out_pass, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive_file}",
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code_pass, 0)
        self.assertEqual(json.loads(out_pass)["strict_mode_policy"]["violations"], [])

        # Adding a component with a mutable revision causes strict mode to FAIL
        self.create_valid_component(
            "third_party/mutable", overrides={"commit": "release-branch"}
        )
        code_mut, out_mut, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive_file}",
            "--archive",
            f"mutable={archive_file}",
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code_mut, 1)
        mut_violations = json.loads(out_mut)["strict_mode_policy"]["violations"]
        self.assertEqual(len(mut_violations), 1)
        self.assertEqual(mut_violations[0]["component"], "mutable")
        self.assertIn(sp.STATUS_MUTABLE_REVISION_DECLARED, mut_violations[0]["reasons"])

    # Bonus: text format smoke check
    def test_16_text_format_output(self) -> None:
        self.create_valid_component("third_party/alpha")
        code, stdout, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "text"
        )
        self.assertEqual(code, 0)
        self.assertIn("Component: alpha (third_party/alpha)", stdout)
        self.assertIn("Archive verification: NOT_PERFORMED", stdout)
        self.assertIn("METADATA_VALID", stdout)


if __name__ == "__main__":
    unittest.main()
