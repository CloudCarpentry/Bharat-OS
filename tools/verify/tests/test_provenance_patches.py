"""Offline tests for structured patch provenance and vendored-tree verification.

Uses only the Python standard library and synthetic tar.gz fixtures. Never
modifies repository files or accesses the network.
"""

from __future__ import annotations

import hashlib
import io
import json
import shutil
import sys
import tarfile
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import Any, Dict, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from verify import source_provenance as sp


VALID_COMMIT = "0123456789abcdef0123456789abcdef01234567"
DEFAULT_ARCHIVE_FILES: Dict[str, bytes] = {
    "src/a.c": b"upstream a\n",
    "src/b.c": b"upstream b\n",
    "docs/readme.md": b"documentation\n",
}


class TestProvenancePatches(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = Path(self._tmp.name)
        self.repo_root = self.tmp_root / "repo"
        self.third_party = self.repo_root / "third_party"
        self.third_party.mkdir(parents=True)
        self.archives_dir = self.tmp_root / "archives"
        self.archives_dir.mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_text(self, rel_path: str, content: str) -> Path:
        full = self.repo_root / rel_path
        full.parent.mkdir(parents=True, exist_ok=True)
        full.write_text(content, encoding="utf-8", newline="\n")
        return full

    def write_bytes(self, rel_path: str, content: bytes) -> Path:
        full = self.repo_root / rel_path
        full.parent.mkdir(parents=True, exist_ok=True)
        full.write_bytes(content)
        return full

    def write_archive(
        self,
        filename: str = "alpha-2.3.4.tar.gz",
        files: Optional[Dict[str, bytes]] = None,
        *,
        root_prefix: str = "alpha-2.3.4",
    ) -> Tuple[Path, str]:
        payload = DEFAULT_ARCHIVE_FILES if files is None else files
        archive_path = self.archives_dir / filename
        with tarfile.open(archive_path, "w:gz") as tf:
            for rel_path, content in sorted(payload.items()):
                info = tarfile.TarInfo(name=f"{root_prefix}/{rel_path}")
                info.size = len(content)
                info.mtime = 0
                info.uid = 0
                info.gid = 0
                info.uname = ""
                info.gname = ""
                info.mode = 0o644
                tf.addfile(info, io.BytesIO(content))
        digest = hashlib.sha256(archive_path.read_bytes()).hexdigest()
        return archive_path, digest

    def create_component(
        self,
        archive_sha256: Optional[str],
        *,
        archive_files: Optional[Dict[str, bytes]] = None,
        vendored_files: Optional[Dict[str, bytes]] = None,
        local_patches: Any = (),
        excluded_paths: Optional[list] = None,
        source_overrides: Optional[Dict[str, Any]] = None,
        comp_rel: str = "third_party/alpha",
    ) -> None:
        vendored = (
            {"src/a.c": b"upstream a\n", "src/b.c": b"upstream b\n"}
            if vendored_files is None
            else vendored_files
        )
        for rel_path, content in vendored.items():
            self.write_bytes(f"{comp_rel}/upstream/{rel_path}", content)
        source_data: Dict[str, Any] = {
            "name": "AlphaLib",
            "version": "2.3.4",
            "tag": "v2.3.4",
            "commit": VALID_COMMIT,
            "repository": "https://example.org/alphalib",
            "license": "MIT",
            "archive_url": "https://example.org/alphalib/archive/v2.3.4.tar.gz",
            "vendoring_method": "release archive with local modifications",
            "source_comparison": {
                "vendored_root": "upstream",
                "excluded_paths": (
                    ["docs/**"] if excluded_paths is None else excluded_paths
                ),
            },
            "local_patches": list(local_patches),
        }
        if archive_sha256 is not None:
            source_data["archive_sha256"] = archive_sha256
        if source_overrides:
            for key, value in source_overrides.items():
                if value is None:
                    source_data.pop(key, None)
                else:
                    source_data[key] = value
        self.write_text(f"{comp_rel}/SOURCE.json", json.dumps(source_data, indent=2))

    def run_cli(self, *args: str) -> Tuple[int, str, str]:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with redirect_stdout(out_buf), redirect_stderr(err_buf):
            code = sp.main(list(args))
        return code, out_buf.getvalue(), err_buf.getvalue()

    def get_component(self, report: Dict[str, Any], name: str = "alpha") -> Dict[str, Any]:
        return {c["component"]: c for c in report["components"]}[name]

    def reset_components(self) -> None:
        shutil.rmtree(self.third_party)
        self.third_party.mkdir()

    def test_01_valid_source_metadata_and_patch_checksum(self) -> None:
        archive, digest = self.write_archive()
        patch_bytes = b"diff --git a/src/a.c b/src/a.c\n"
        patch_sha = hashlib.sha256(patch_bytes).hexdigest()
        self.write_bytes("third_party/alpha/patches/0001-a.patch", patch_bytes)
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"locally changed a\n",
                "src/b.c": b"upstream b\n",
            },
            local_patches=[
                {
                    "id": "ALPHA-001",
                    "purpose": "Change a for Bharat-OS integration.",
                    "upstream_status": "not-submitted",
                    "modified_files": ["src/a.c"],
                    "patch_file": "patches/0001-a.patch",
                    "patch_sha256": patch_sha,
                }
            ],
        )

        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code, 0, msg=stdout + stderr)
        report = json.loads(stdout)
        self.assertEqual(report["strict_mode_policy"]["violations"], [])
        comp = self.get_component(report)
        self.assertEqual(
            comp["verification_status"], sp.VERIFICATION_TREE_WITH_MODIFICATIONS
        )
        for status in (
            sp.STATUS_METADATA_VALID,
            sp.STATUS_IMMUTABLE_REVISION_DECLARED,
            sp.STATUS_ARCHIVE_HASH_MATCH,
            sp.STATUS_PATCH_HASH_MATCH,
            sp.STATUS_LOCAL_PATCHES_DECLARED,
            sp.STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS,
        ):
            self.assertIn(status, comp["statuses"])
        self.assertEqual(
            comp["provenance"]["archive_url"]["value"],
            "https://example.org/alphalib/archive/v2.3.4.tar.gz",
        )
        patch_record = comp["provenance"]["local_patch_records"][0]
        self.assertEqual(patch_record["id"], "ALPHA-001")
        self.assertEqual(patch_record["purpose"], "Change a for Bharat-OS integration.")
        self.assertEqual(patch_record["upstream_status"], "not-submitted")
        self.assertEqual(patch_record["patch_verification"]["state"], "MATCH")
        self.assertEqual(
            patch_record["patch_verification"]["calculated_sha256"], patch_sha
        )
        tree = comp["tree_verification"]
        self.assertEqual(tree["state"], sp.TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS)
        self.assertEqual(tree["modified_files"], ["src/a.c"])
        self.assertEqual(tree["added_files"], [])
        self.assertEqual(tree["missing_files"], [])
        self.assertEqual(tree["excluded_files"], ["docs/readme.md"])
        self.assertEqual(tree["unexpected_modified_files"], [])
        self.assertEqual(tree["unexpected_added_files"], [])
        self.assertEqual(report["summary"]["archive_verified_count"], 1)
        self.assertEqual(report["summary"]["declared_local_patch_count"], 1)
        self.assertEqual(report["summary"]["modified_vendored_file_count"], 1)

    def test_02_missing_archive_checksum(self) -> None:
        archive, _digest = self.write_archive()
        self.create_component(None)

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        report = json.loads(stdout)
        comp = self.get_component(report)
        self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
        self.assertNotIn(sp.STATUS_ARCHIVE_HASH_MATCH, comp["statuses"])
        self.assertEqual(comp["archive_verification"]["state"], sp.ARCHIVE_STATE_NOT_PERFORMED)
        self.assertEqual(comp["tree_verification"]["state"], sp.TREE_STATE_NOT_PERFORMED)
        self.assertEqual(
            comp["verification_status"], sp.VERIFICATION_ARCHIVE_NOT_VERIFIED
        )
        reasons = report["strict_mode_policy"]["violations"][0]["reasons"]
        self.assertIn("ARCHIVE_NOT_VERIFIED", reasons)
        self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, reasons)

    def test_03_placeholder_archive_checksum(self) -> None:
        self.create_component("placeholder")

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        comp = self.get_component(json.loads(stdout))
        self.assertIn(sp.STATUS_PLACEHOLDER_VALUE, comp["statuses"])
        self.assertIn(sp.STATUS_ARCHIVE_HASH_NOT_DECLARED, comp["statuses"])
        self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
        self.assertEqual(comp["provenance"]["revision"]["value"], VALID_COMMIT)
        self.assertEqual(comp["verification_status"], sp.VERIFICATION_METADATA_INCOMPLETE)

    def test_04_archive_checksum_mismatch(self) -> None:
        _archive, digest = self.write_archive()
        tampered_files = dict(DEFAULT_ARCHIVE_FILES)
        tampered_files["src/a.c"] = b"tampered archive\n"
        tampered_archive, _tampered_digest = self.write_archive(
            "alpha-tampered.tar.gz", tampered_files
        )
        self.create_component(digest)

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={tampered_archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        report = json.loads(stdout)
        comp = self.get_component(report)
        self.assertIn(sp.STATUS_ARCHIVE_HASH_MISMATCH, comp["statuses"])
        self.assertEqual(comp["archive_verification"]["state"], sp.ARCHIVE_STATE_MISMATCH)
        self.assertEqual(comp["tree_verification"]["state"], sp.TREE_STATE_NOT_PERFORMED)
        self.assertEqual(comp["verification_status"], sp.VERIFICATION_ARCHIVE_MISMATCH)
        self.assertEqual(report["summary"]["archive_mismatch_count"], 1)

    def test_05_modified_vendored_source_declared(self) -> None:
        archive, digest = self.write_archive()
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"locally modified\n",
                "src/b.c": b"upstream b\n",
            },
            local_patches=[
                {
                    "id": "ALPHA-002",
                    "purpose": "Local behavioral adaptation.",
                    "upstream_status": "not-submitted",
                    "modified_files": ["src/a.c"],
                }
            ],
        )

        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--strict",
            "--format",
            "json",
        )
        self.assertEqual(code, 0, msg=stdout + stderr)
        comp = self.get_component(json.loads(stdout))
        self.assertEqual(comp["tree_verification"]["modified_files"], ["src/a.c"])
        self.assertEqual(comp["tree_verification"]["unexpected_modified_files"], [])
        self.assertIn(sp.STATUS_TREE_MATCH_WITH_LOCAL_MODIFICATIONS, comp["statuses"])

    def test_06_added_and_removed_source_files(self) -> None:
        archive_files = dict(DEFAULT_ARCHIVE_FILES)
        archive_files["src/removed.c"] = b"upstream removed\n"
        archive, digest = self.write_archive(files=archive_files)
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"upstream a\n",
                "src/b.c": b"upstream b\n",
                "src/added.c": b"local added\n",
            },
            local_patches=[
                {
                    "id": "ALPHA-003",
                    "purpose": "Add a local helper file.",
                    "upstream_status": "not-submitted",
                    "added_files": ["src/added.c"],
                }
            ],
        )

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        comp = self.get_component(json.loads(stdout))
        tree = comp["tree_verification"]
        self.assertEqual(tree["added_files"], ["src/added.c"])
        self.assertEqual(tree["missing_files"], ["src/removed.c"])
        self.assertEqual(tree["excluded_files"], ["docs/readme.md"])
        self.assertEqual(tree["state"], sp.TREE_STATE_MISMATCH)
        self.assertIn(sp.STATUS_VENDORED_SOURCE_MISSING, comp["statuses"])
        self.assertIn(sp.STATUS_TREE_MISMATCH, comp["statuses"])
        self.assertEqual(comp["verification_status"], sp.VERIFICATION_TREE_MISMATCH)

    def test_07_excluded_removed_source_file(self) -> None:
        archive_files = dict(DEFAULT_ARCHIVE_FILES)
        archive_files["src/removed.c"] = b"upstream removed\n"
        archive, digest = self.write_archive(files=archive_files)
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"upstream a\n",
                "src/b.c": b"upstream b\n",
                "src/added.c": b"local added\n",
            },
            excluded_paths=["docs/**", "src/removed.c"],
            local_patches=[
                {
                    "id": "ALPHA-004",
                    "purpose": "Add a local helper file.",
                    "upstream_status": "not-submitted",
                    "added_files": ["src/added.c"],
                }
            ],
        )

        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 0, msg=stdout + stderr)
        comp = self.get_component(json.loads(stdout))
        tree = comp["tree_verification"]
        self.assertEqual(tree["missing_files"], [])
        self.assertEqual(tree["excluded_files"], ["docs/readme.md", "src/removed.c"])
        self.assertEqual(tree["added_files"], ["src/added.c"])
        self.assertEqual(tree["state"], sp.TREE_STATE_MATCH_WITH_LOCAL_MODIFICATIONS)

    def test_08_incorrect_patch_checksum(self) -> None:
        archive, digest = self.write_archive()
        patch_bytes = b"diff --git a/src/a.c b/src/a.c\n"
        self.write_bytes("third_party/alpha/patches/0001-a.patch", patch_bytes)
        wrong_sha = "f" * 64
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"locally changed a\n",
                "src/b.c": b"upstream b\n",
            },
            local_patches=[
                {
                    "id": "ALPHA-005",
                    "purpose": "Local change with a bad recorded checksum.",
                    "upstream_status": "not-submitted",
                    "modified_files": ["src/a.c"],
                    "patch_file": "patches/0001-a.patch",
                    "patch_sha256": wrong_sha,
                }
            ],
        )

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        comp = self.get_component(json.loads(stdout))
        self.assertIn(sp.STATUS_PATCH_HASH_MISMATCH, comp["statuses"])
        self.assertEqual(
            comp["provenance"]["local_patch_records"][0]["patch_verification"]["state"],
            "MISMATCH",
        )
        self.assertEqual(comp["verification_status"], sp.VERIFICATION_PATCH_MISMATCH)

    def test_09_unexpected_untracked_modification(self) -> None:
        archive, digest = self.write_archive()
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"untracked modification\n",
                "src/b.c": b"upstream b\n",
            },
            local_patches=[],
        )

        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        self.assertEqual(code, 1)
        comp = self.get_component(json.loads(stdout))
        self.assertEqual(comp["tree_verification"]["modified_files"], ["src/a.c"])
        self.assertEqual(
            comp["tree_verification"]["unexpected_modified_files"], ["src/a.c"]
        )
        self.assertIn(sp.STATUS_UNEXPECTED_VENDOR_MODIFICATION, comp["statuses"])
        self.assertIn(sp.STATUS_TREE_MISMATCH, comp["statuses"])
        self.assertEqual(comp["verification_status"], sp.VERIFICATION_TREE_MISMATCH)

    def test_10_malformed_manifests(self) -> None:
        cases = [
            ("malformed_json", "{not json", 2),
            (
                "bad_source_comparison",
                json.dumps(
                    {
                        "name": "AlphaLib",
                        "source_comparison": "not-an-object",
                    }
                ),
                0,
            ),
            (
                "bad_patch_record",
                json.dumps(
                    {
                        "name": "AlphaLib",
                        "local_patches": [{"purpose": "missing id"}],
                    }
                ),
                0,
            ),
        ]
        for label, content, expected_code in cases:
            with self.subTest(case=label):
                self.reset_components()
                self.write_text("third_party/alpha/SOURCE.json", content)
                code, stdout, _stderr = self.run_cli(
                    "--repo-root", str(self.repo_root), "--format", "json"
                )
                self.assertEqual(code, expected_code)
                comp = self.get_component(json.loads(stdout))
                self.assertIn(sp.STATUS_METADATA_INVALID, comp["statuses"])
                self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])

    def test_11_path_traversal_manifest_and_archive(self) -> None:
        traversal_cases = [
            ("vendored_root", {"vendored_root": "../outside", "excluded_paths": []}),
            (
                "excluded_paths",
                {"vendored_root": "upstream", "excluded_paths": ["../outside/**"]},
            ),
            (
                "modified_files",
                {
                    "id": "BAD-001",
                    "modified_files": ["../outside/src.c"],
                },
            ),
            (
                "patch_file",
                {
                    "id": "BAD-002",
                    "patch_file": "../../outside.patch",
                    "patch_sha256": "a" * 64,
                },
            ),
        ]
        for field, replacement in traversal_cases:
            with self.subTest(field=field):
                self.reset_components()
                if field in ("vendored_root", "excluded_paths"):
                    self.write_text(
                        "third_party/alpha/SOURCE.json",
                        json.dumps(
                            {
                                "name": "AlphaLib",
                                "version": "2.3.4",
                                "repository": "https://example.org/alphalib",
                                "license": "MIT",
                                "source_comparison": replacement,
                            }
                        ),
                    )
                else:
                    self.write_text(
                        "third_party/alpha/SOURCE.json",
                        json.dumps(
                            {
                                "name": "AlphaLib",
                                "version": "2.3.4",
                                "repository": "https://example.org/alphalib",
                                "license": "MIT",
                                "local_patches": [replacement],
                            }
                        ),
                    )
                code, stdout, _stderr = self.run_cli(
                    "--repo-root", str(self.repo_root), "--format", "json"
                )
                self.assertEqual(code, 0)
                comp = self.get_component(json.loads(stdout))
                self.assertIn(sp.STATUS_METADATA_INVALID, comp["statuses"])
                self.assertNotIn(sp.STATUS_METADATA_VALID, comp["statuses"])
                self.assertTrue(
                    any(
                        ".." in err or "relative" in err
                        for err in comp["invalid_metadata"]
                    )
                )
                self.assertEqual(comp["tree_verification"]["state"], sp.TREE_STATE_NOT_PERFORMED)

        # An archive member that escapes its root must be rejected without extraction.
        self.reset_components()
        malicious = self.archives_dir / "malicious.tar.gz"
        with tarfile.open(malicious, "w:gz") as tf:
            info = tarfile.TarInfo(name="../escape.txt")
            payload = b"escape\n"
            info.size = len(payload)
            info.mtime = 0
            tf.addfile(info, io.BytesIO(payload))
        malicious_sha = hashlib.sha256(malicious.read_bytes()).hexdigest()
        self.create_component(malicious_sha, vendored_files={"src/a.c": b"x\n"})
        code, stdout, _stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={malicious}",
            "--format",
            "json",
        )
        self.assertEqual(code, 2)
        comp = self.get_component(json.loads(stdout))
        self.assertIn(sp.STATUS_SCAN_ERROR, comp["statuses"])
        self.assertEqual(comp["tree_verification"]["state"], sp.TREE_STATE_ERROR)
        self.assertFalse((self.repo_root / "escape.txt").exists())

    def test_12_deterministic_results(self) -> None:
        archive, digest = self.write_archive()
        self.create_component(
            digest,
            vendored_files={
                "src/a.c": b"locally changed a\n",
                "src/b.c": b"upstream b\n",
            },
            local_patches=[
                {
                    "id": "ALPHA-006",
                    "purpose": "Local deterministic change.",
                    "upstream_status": "not-submitted",
                    "modified_files": ["src/a.c"],
                }
            ],
        )
        code1, out1, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        code2, out2, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--archive",
            f"alpha={archive}",
            "--format",
            "json",
        )
        self.assertEqual(code1, 0)
        self.assertEqual(code2, 0)
        self.assertEqual(out1, out2)
        self.assertNotIn(str(self.repo_root), out1)
        self.assertNotIn(self.repo_root.as_posix(), out1)
        parsed = json.loads(out1)
        self.assertEqual(parsed["components"][0]["component"], "alpha")


if __name__ == "__main__":
    unittest.main()
