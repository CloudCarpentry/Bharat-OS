"""Unit tests for tools/verify/generate_sbom.py (Task FB-007A / BH-DEL-011A).

Uses only Python standard-library unittest and temporary directories. No test
accesses the network or modifies repository files.
"""

from __future__ import annotations

import copy
import hashlib
import io
import json
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import Any, Dict, Optional
from unittest import mock

# Add tools/ to import path (matching test_license_inventory.py convention)
sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from verify import generate_sbom as gs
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

VALID_COMMIT = "0123456789abcdef0123456789abcdef01234567"
ARCHIVE_BYTES = b"synthetic-upstream-archive-payload\n" * 256
ARCHIVE_SHA256 = hashlib.sha256(ARCHIVE_BYTES).hexdigest()
FIXED_TIMESTAMP = "2026-12-29T00:00:00Z"


class TestGenerateSbom(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = Path(self._tmp.name)
        self.repo_root = self.tmp_root / "repo"
        self.repo_root.mkdir()
        self.third_party = self.repo_root / "third_party"
        self.third_party.mkdir()
        self.archives_dir = self.tmp_root / "archives"
        self.archives_dir.mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write_text(self, rel_path: str, content: str) -> Path:
        full = self.repo_root / rel_path
        full.parent.mkdir(parents=True, exist_ok=True)
        full.write_text(content, encoding="utf-8", newline="\n")
        return full

    def write_archive(self, filename: str, payload: bytes = ARCHIVE_BYTES) -> Path:
        path = self.archives_dir / filename
        path.write_bytes(payload)
        return path

    def run_cli(self, *args: str) -> tuple[int, str, str]:
        out_buf = io.StringIO()
        err_buf = io.StringIO()
        with redirect_stdout(out_buf), redirect_stderr(err_buf):
            code = gs.main(list(args))
        return code, out_buf.getvalue(), err_buf.getvalue()

    def create_component(
        self,
        comp_rel: str = "third_party/alpha",
        *,
        name: str = "AlphaLib",
        version: Optional[str] = "2.3.4",
        repository: Optional[str] = "https://example.org/alphalib",
        commit: Optional[str] = VALID_COMMIT,
        license_id: Optional[str] = "MIT",
        archive_sha256: Optional[str] = None,
        local_patches: Any = (),
        with_license_file: bool = True,
        license_text: str = MIT_TEXT,
    ) -> None:
        source_data: Dict[str, Any] = {
            "name": name,
            "repository": repository,
            "vendoring_method": "release archive",
            "local_patches": list(local_patches),
        }
        if version is not None:
            source_data["version"] = version
        if commit is not None:
            source_data["commit"] = commit
        if license_id is not None:
            source_data["license"] = license_id
        if archive_sha256 is not None:
            source_data["archive_sha256"] = archive_sha256
        self.write_text(f"{comp_rel}/SOURCE.json", json.dumps(source_data, indent=2))
        if version is not None:
            self.write_text(f"{comp_rel}/VERSION", version + "\n")
        if with_license_file:
            self.write_text(f"{comp_rel}/LICENSE", license_text)

    def build_doc(
        self,
        *args: str,
        archive_mappings: tuple = (),
        timestamp: str = FIXED_TIMESTAMP,
    ) -> Dict[str, Any]:
        result = gs.build_sbom(
            self.repo_root,
            ["third_party"],
            timestamp,
            archive_mappings=list(archive_mappings),
        )
        if args:
            raise AssertionError("unused args")
        return result

    # 1. Valid dependency metadata -> complete SPDX package and file evidence
    def test_01_valid_dependency_metadata(self) -> None:
        self.create_component(archive_sha256=ARCHIVE_SHA256)
        archive = self.write_archive("alpha-2.3.4.tar.gz")
        license_path = self.repo_root / "third_party/alpha/LICENSE"
        expected_license_sha = hashlib.sha256(license_path.read_bytes()).hexdigest()

        out_path = self.tmp_root / "out" / "alpha.spdx.json"
        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--format",
            "spdx-json",
            "--output",
            str(out_path),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--archive",
            f"alpha={archive}",
        )
        self.assertEqual(code, 0, msg=stdout + stderr)
        self.assertTrue(out_path.is_file())
        doc = json.loads(out_path.read_text(encoding="utf-8"))
        self.assertEqual(gs.validate_spdx_document(doc), [])
        self.assertEqual(doc["spdxVersion"], "SPDX-2.3")
        self.assertEqual(doc["dataLicense"], "CC0-1.0")
        self.assertEqual(doc["creationInfo"]["created"], FIXED_TIMESTAMP)

        packages = {p["SPDXID"]: p for p in doc["packages"]}
        comp_pkg = packages["SPDXRef-Package-third-party-alpha"]
        self.assertEqual(comp_pkg["name"], "AlphaLib")
        self.assertEqual(comp_pkg["versionInfo"], "2.3.4")
        self.assertEqual(comp_pkg["licenseDeclared"], "MIT")
        self.assertEqual(comp_pkg["licenseConcluded"], "NOASSERTION")
        self.assertEqual(comp_pkg["copyrightText"], "NOASSERTION")
        self.assertEqual(comp_pkg["downloadLocation"], "https://example.org/alphalib")
        self.assertIn(VALID_COMMIT, comp_pkg["sourceInfo"])
        # Verified archive checksum included only because it matched locally.
        self.assertEqual(
            comp_pkg["checksums"],
            [{"algorithm": "SHA256", "checksumValue": ARCHIVE_SHA256}],
        )
        self.assertEqual(comp_pkg["packageFileName"], "alpha-2.3.4.tar.gz")

        files = {f["fileName"]: f for f in doc["files"]}
        lic_file = files["third_party/alpha/LICENSE"]
        self.assertEqual(
            lic_file["checksums"],
            [{"algorithm": "SHA256", "checksumValue": expected_license_sha}],
        )
        self.assertEqual(lic_file["licenseConcluded"], "NOASSERTION")
        self.assertIn("Repository-relative license/copyright evidence file.", lic_file["comment"])

        rels = {
            (r["spdxElementId"], r["relationshipType"], r["relatedSpdxElement"])
            for r in doc["relationships"]
        }
        self.assertIn(("SPDXRef-DOCUMENT", "DESCRIBES", "SPDXRef-Package-bharat-os-root"), rels)
        self.assertIn(("SPDXRef-Package-bharat-os-root", "CONTAINS", "SPDXRef-Package-third-party-alpha"), rels)
        self.assertIn(
            ("SPDXRef-Package-third-party-alpha", "CONTAINS", lic_file["SPDXID"]), rels
        )
        # Summary is human-readable and honest about scope.
        self.assertIn("Total components discovered:          1", stdout)
        self.assertIn("Total components represented:         1", stdout)
        self.assertIn("Components with known licenses:       1", stdout)
        self.assertIn("Components with known versions:       1", stdout)
        self.assertIn("Components with verified source:      1", stdout)
        self.assertIn("not an exact inventory", stdout)
        self.assertNotIn(str(self.repo_root), out_path.read_text(encoding="utf-8"))

    # 2. Missing license information is reported, never invented
    def test_02_missing_license_information(self) -> None:
        self.create_component(license_id=None, with_license_file=False)
        result = self.build_doc()
        self.assertEqual(result["validation_errors"], [])
        doc = result["document"]
        comp_pkg = [p for p in doc["packages"] if p["SPDXID"].endswith("third-party-alpha")][0]
        self.assertEqual(comp_pkg["licenseDeclared"], "NOASSERTION")
        self.assertEqual(comp_pkg["licenseConcluded"], "NOASSERTION")
        self.assertEqual(comp_pkg["copyrightText"], "NOASSERTION")
        self.assertIn("Declared license: NOASSERTION", comp_pkg["comment"])
        self.assertEqual(result["counts"]["known_licenses"], 0)
        self.assertEqual(result["counts"]["unknown_licenses"], 1)
        violation = result["strict_violations"][0]
        self.assertIn("LICENSE_EVIDENCE_MISSING", violation["reasons"])
        self.assertIn("LICENSE_ID_UNKNOWN", violation["reasons"])
        code, stdout, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--strict",
            "--output",
            str(self.tmp_root / "missing-license.spdx.json"),
        )
        self.assertEqual(code, 1)
        self.assertIn("LICENSE_EVIDENCE_MISSING", stdout)

    # 3. Unknown component version is omitted, not fabricated
    def test_03_unknown_component_version(self) -> None:
        self.create_component(version=None)
        result = self.build_doc()
        comp_pkg = [p for p in result["document"]["packages"] if p["SPDXID"].endswith("third-party-alpha")][0]
        self.assertNotIn("versionInfo", comp_pkg)
        self.assertIn("Version: NOASSERTION", comp_pkg["comment"])
        self.assertEqual(result["counts"]["known_versions"], 0)
        self.assertEqual(result["counts"]["unknown_versions"], 1)
        self.assertIn("VERSION_UNKNOWN", result["strict_violations"][0]["reasons"])
        self.assertEqual(gs.validate_spdx_document(result["document"]), [])

    # 4. Invalid inventory input fails with exit code 2
    def test_04_invalid_inventory_input(self) -> None:
        # Missing file
        code, _, err = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--inventory",
            str(self.tmp_root / "does-not-exist.json"),
        )
        self.assertEqual(code, 2)
        self.assertIn("unable to read inventory report", err)

        # Malformed JSON
        bad_json = self.tmp_root / "bad.json"
        bad_json.write_text("{not json", encoding="utf-8")
        code, _, err = self.run_cli(
            "--repo-root", str(self.repo_root), "--inventory", str(bad_json)
        )
        self.assertEqual(code, 2)
        self.assertIn("not valid JSON", err)

        # Structural validation errors
        base_report, _ = li.run_inventory(self.repo_root, ["third_party"])
        cases = []
        missing_version = copy.deepcopy(base_report)
        missing_version.pop("schema_version")
        cases.append(("schema version", missing_version))

        wrong_type = copy.deepcopy(base_report)
        wrong_type["components"] = "not-a-list"
        cases.append(("components type", wrong_type))

        bad_path = copy.deepcopy(base_report)
        bad_path["components"] = [
            {
                "component": "x",
                "path": "third_party/x",
                "resolved": {
                    "name": {"value": "X"},
                    "version": {"value": "1"},
                    "repository_url": {"value": "https://example.org/x"},
                    "revision": {"value": "abc"},
                    "license_expression": {"value": "MIT"},
                    "local_patches": {"value": []},
                },
                "statuses": [],
                "license_files": [
                    {
                        "path": "third_party/x/LICENSE",
                        "sha256": "not-a-sha",
                        "size_bytes": 1,
                    }
                ],
                "findings": [],
            }
        ]
        cases.append(("bad license checksum", bad_path))

        for label, payload in cases:
            with self.subTest(case=label):
                with self.assertRaises(gs.InventoryInputError):
                    gs.normalize_inventory_report(payload)

    # 5. Duplicate component names with distinct source locations
    def test_05_duplicate_names_distinct_locations(self) -> None:
        self.create_component(
            "third_party/common",
            name="CommonLib",
            repository="https://example.org/common-a",
        )
        self.create_component(
            "vendor_extra/common",
            name="CommonLib",
            repository="https://example.org/common-b",
        )
        result = gs.build_sbom(
            self.repo_root,
            ["third_party", "vendor_extra"],
            FIXED_TIMESTAMP,
        )
        doc = result["document"]
        self.assertEqual(gs.validate_spdx_document(doc), [])
        comp_packages = [p for p in doc["packages"] if p["name"] == "CommonLib"]
        self.assertEqual(len(comp_packages), 2)
        ids = {p["SPDXID"] for p in comp_packages}
        self.assertEqual(len(ids), 2)
        self.assertEqual(
            ids,
            {
                "SPDXRef-Package-third-party-common",
                "SPDXRef-Package-vendor-extra-common",
            },
        )
        root_rels = {
            r["relatedSpdxElement"]
            for r in doc["relationships"]
            if r["spdxElementId"] == "SPDXRef-Package-bharat-os-root"
            and r["relationshipType"] == "CONTAINS"
        }
        self.assertTrue(ids.issubset(root_rels))
        self.assertEqual(result["counts"]["components_discovered"], 2)
        self.assertEqual(result["counts"]["components_represented"], 2)

    # 6. Missing and placeholder source checksums; verified archive checksum behavior
    def test_06_missing_placeholder_and_verified_source_checksums(self) -> None:
        self.create_component("third_party/nochecksum", name="NoChecksum", archive_sha256=None)
        self.create_component(
            "third_party/placeholder", name="PlaceholderChecksum", archive_sha256="placeholder"
        )
        self.create_component(
            "third_party/good", name="GoodChecksum", archive_sha256=ARCHIVE_SHA256
        )
        good_archive = self.write_archive("good-2.3.4.tar.gz")

        result = gs.build_sbom(
            self.repo_root,
            ["third_party"],
            FIXED_TIMESTAMP,
            archive_mappings=[("good", good_archive)],
        )
        self.assertEqual(result["validation_errors"], [])
        doc = result["document"]
        by_id = {p["SPDXID"]: p for p in doc["packages"]}
        no_ck = by_id["SPDXRef-Package-third-party-nochecksum"]
        ph_ck = by_id["SPDXRef-Package-third-party-placeholder"]
        good_ck = by_id["SPDXRef-Package-third-party-good"]
        self.assertNotIn("checksums", no_ck)
        self.assertNotIn("checksums", ph_ck)
        self.assertIn("NOASSERTION (not declared)", no_ck["comment"])
        self.assertIn("placeholder", ph_ck["comment"])
        self.assertEqual(
            good_ck["checksums"],
            [{"algorithm": "SHA256", "checksumValue": ARCHIVE_SHA256}],
        )
        self.assertEqual(result["counts"]["archive_verified"], 1)
        self.assertEqual(result["counts"]["archive_checksums_expected"], 1)
        reasons_by_path = {v["path"]: v["reasons"] for v in result["strict_violations"]}
        self.assertIn("SOURCE_CHECKSUM_UNKNOWN", reasons_by_path["third_party/nochecksum"])
        self.assertIn(
            "SOURCE_CHECKSUM_PLACEHOLDER", reasons_by_path["third_party/placeholder"]
        )
        # The good component passes all policies when its archive matches.
        good_result = gs.build_sbom(
            self.repo_root,
            ["third_party"],
            FIXED_TIMESTAMP,
            archive_mappings=[("good", good_archive)],
            inventory_report={
                "schema_version": "1.0",
                "components": [
                    c
                    for c in li.run_inventory(self.repo_root, ["third_party"])[0][
                        "components"
                    ]
                    if c["component"] == "good"
                ],
                "top_level_findings": [],
            },
        )
        good_only = [v for v in good_result["strict_violations"] if v["path"].endswith("good")]
        self.assertEqual(good_only, [])

        # Mismatching archive must exit 1 and never be recorded as verified.
        tampered = self.write_archive("good-tampered.tar.gz", ARCHIVE_BYTES + b"x")
        tampered_result = gs.build_sbom(
            self.repo_root,
            ["third_party"],
            FIXED_TIMESTAMP,
            archive_mappings=[("good", tampered)],
        )
        tampered_pkg = [
            p for p in tampered_result["document"]["packages"]
            if p["SPDXID"] == "SPDXRef-Package-third-party-good"
        ][0]
        self.assertNotIn("checksums", tampered_pkg)
        self.assertTrue(tampered_result["had_integrity_mismatch"])
        code, _, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--archive",
            f"good={tampered}",
            "--output",
            str(self.tmp_root / "mismatch.spdx.json"),
        )
        self.assertEqual(code, 1)

    # 7. Deterministic output with explicit timestamp and SOURCE_DATE_EPOCH
    def test_07_deterministic_output(self) -> None:
        self.create_component("third_party/zeta", name="ZetaLib")
        self.create_component("third_party/beta", name="BetaLib")
        out1 = self.tmp_root / "one.spdx.json"
        out2 = self.tmp_root / "two.spdx.json"
        for out in (out1, out2):
            code, _, stderr = self.run_cli(
                "--repo-root",
                str(self.repo_root),
                "--timestamp",
                FIXED_TIMESTAMP,
                "--output",
                str(out),
                "--quiet",
            )
            self.assertEqual(code, 0, msg=stderr)
        self.assertEqual(out1.read_bytes(), out2.read_bytes())
        doc = json.loads(out1.read_text(encoding="utf-8"))
        names = [p["name"] for p in doc["packages"] if p["SPDXID"] != gs.ROOT_PACKAGE_ID]
        self.assertEqual(names, ["BetaLib", "ZetaLib"])
        self.assertNotIn(str(self.repo_root), out1.read_text(encoding="utf-8"))

        # SOURCE_DATE_EPOCH provides a documented reproducible default timestamp.
        env_out1 = self.tmp_root / "env1.spdx.json"
        env_out2 = self.tmp_root / "env2.spdx.json"
        with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1700000000"}, clear=False):
            code1, _, _ = self.run_cli(
                "--repo-root", str(self.repo_root), "--output", str(env_out1), "--quiet"
            )
            code2, _, _ = self.run_cli(
                "--repo-root", str(self.repo_root), "--output", str(env_out2), "--quiet"
            )
        self.assertEqual(code1, 0)
        self.assertEqual(code2, 0)
        self.assertEqual(env_out1.read_bytes(), env_out2.read_bytes())
        env_doc = json.loads(env_out1.read_text(encoding="utf-8"))
        self.assertEqual(env_doc["creationInfo"]["created"], "2023-11-14T22:13:20Z")

    # 8. Paths outside the repository are rejected
    def test_08_paths_outside_repository(self) -> None:
        outside = self.tmp_root / "outside"
        outside.mkdir()
        code, _, _ = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--directory",
            "../outside",
            "--output",
            str(self.tmp_root / "x.spdx.json"),
        )
        self.assertEqual(code, 2)

        report, _ = li.run_inventory(self.repo_root, ["third_party"])
        base_component = {
            "component": "evil",
            "path": "third_party/evil",
            "resolved": {
                "name": {"value": "Evil"},
                "version": {"value": "1.0"},
                "repository_url": {"value": "https://example.org/evil"},
                "revision": {"value": VALID_COMMIT},
                "license_expression": {"value": "MIT"},
                "local_patches": {"value": []},
            },
            "statuses": [],
            "license_files": [],
            "findings": [],
        }
        for bad_path in (
            "../outside/evil",
            "/etc/passwd",
            "third_party/../../outside",
            "C:\\outside\\evil",
            "\\\\server\\share\\evil",
        ):
            with self.subTest(path=bad_path):
                payload = copy.deepcopy(report)
                comp = copy.deepcopy(base_component)
                comp["path"] = bad_path
                payload["components"] = [comp]
                with self.assertRaises(gs.InventoryInputError):
                    gs.normalize_inventory_report(payload)

    # 9. Windows and Linux path portability
    def test_09_windows_and_linux_path_portability(self) -> None:
        self.assertEqual(
            gs.normalize_repo_relative_path("third_party\\alpha\\LICENSE"),
            "third_party/alpha/LICENSE",
        )
        self.assertEqual(
            gs.normalize_repo_relative_path("./third_party//alpha/LICENSE"),
            "third_party/alpha/LICENSE",
        )
        for bad in ("", "   ", "/abs", "\\abs", "C:\\abs", "third_party\\..\\x"):
            with self.subTest(path=bad):
                with self.assertRaises(gs.InventoryInputError):
                    gs.normalize_repo_relative_path(bad)

        # An inventory report using Windows separators produces POSIX SPDX paths.
        self.create_component("third_party/alpha")
        raw_report, _ = li.run_inventory(self.repo_root, ["third_party"])
        windows_report = copy.deepcopy(raw_report)
        for comp in windows_report["components"]:
            comp["path"] = comp["path"].replace("/", "\\")
            for lf in comp["license_files"]:
                lf["path"] = lf["path"].replace("/", "\\")
        inv_path = self.tmp_root / "windows-inventory.json"
        inv_path.write_text(json.dumps(windows_report), encoding="utf-8")
        out_path = self.tmp_root / "windows.spdx.json"
        code, _, err = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--inventory",
            str(inv_path),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--output",
            str(out_path),
        )
        self.assertEqual(code, 0, msg=err)
        doc = json.loads(out_path.read_text(encoding="utf-8"))
        self.assertEqual(gs.validate_spdx_document(doc), [])
        self.assertEqual(
            [f["fileName"] for f in doc["files"]], ["third_party/alpha/LICENSE"]
        )
        comp_pkg = [p for p in doc["packages"] if p["SPDXID"].endswith("third-party-alpha")][0]
        self.assertIn("third_party/alpha", comp_pkg["comment"])
        self.assertNotIn("third_party\\\\", json.dumps(doc))
        self.assertTrue(all("\\" not in f["fileName"] for f in doc["files"]))
        self.assertTrue(all("\\" not in pkg["SPDXID"] for pkg in doc["packages"]))

    # 10. SPDX document and relationship integrity validation
    def test_10_spdx_document_and_relationship_integrity(self) -> None:
        self.create_component()
        doc = self.build_doc()["document"]
        self.assertEqual(gs.validate_spdx_document(doc), [])

        missing_required = copy.deepcopy(doc)
        del missing_required["creationInfo"]
        errors = gs.validate_against_schema(
            missing_required, json.loads(gs.SCHEMA_PATH.read_text(encoding="utf-8"))
        )
        self.assertTrue(any("creationInfo" in e for e in errors))

        unexpected = copy.deepcopy(doc)
        unexpected["inventedProperty"] = True
        errors = gs.validate_against_schema(
            unexpected, json.loads(gs.SCHEMA_PATH.read_text(encoding="utf-8"))
        )
        self.assertTrue(any("unexpected property" in e for e in errors))

        dangling = copy.deepcopy(doc)
        dangling["relationships"].append(
            {
                "spdxElementId": "SPDXRef-Package-third-party-alpha",
                "relationshipType": "DEPENDS_ON",
                "relatedSpdxElement": "SPDXRef-Package-does-not-exist",
            }
        )
        errors = gs.validate_relationship_integrity(dangling)
        self.assertTrue(any("unknown SPDXID" in e for e in errors))

        duplicate = copy.deepcopy(doc)
        duplicate["packages"].append(copy.deepcopy(duplicate["packages"][-1]))
        errors = gs.validate_relationship_integrity(duplicate)
        self.assertTrue(any("duplicate SPDXID" in e for e in errors))

        orphan = copy.deepcopy(doc)
        orphan["relationships"] = [
            r
            for r in orphan["relationships"]
            if not r["relatedSpdxElement"].startswith("SPDXRef-File-")
        ]
        errors = gs.validate_relationship_integrity(orphan)
        self.assertTrue(any("not referenced" in e for e in errors))

    # 11. Honest reporting of incomplete evidence and heuristic licenses
    def test_11_honest_reporting_of_incomplete_evidence(self) -> None:
        # Only a LICENSE file with MIT text: no metadata, no explicit SPDX line.
        self.write_text("third_party/mystery/LICENSE", MIT_TEXT)
        result = self.build_doc()
        doc = result["document"]
        self.assertEqual(gs.validate_spdx_document(doc), [])
        comp_pkg = [
            p for p in doc["packages"] if p["SPDXID"] == "SPDXRef-Package-third-party-mystery"
        ][0]
        # Heuristic match is never promoted to a declared license.
        self.assertEqual(comp_pkg["licenseDeclared"], "NOASSERTION")
        self.assertEqual(comp_pkg["downloadLocation"], "NOASSERTION")
        self.assertNotIn("versionInfo", comp_pkg)
        self.assertNotIn("checksums", comp_pkg)
        self.assertIn("Upstream revision: NOASSERTION", comp_pkg["sourceInfo"])
        self.assertIn("Local patches: NOASSERTION", comp_pkg["sourceInfo"])
        file_elem = doc["files"][0]
        self.assertEqual(file_elem["licenseInfoInFiles"], ["NOASSERTION"])
        self.assertIn("Heuristic text matches (not asserted as license): MIT", file_elem["comment"])
        reasons = result["strict_violations"][0]["reasons"]
        for expected in (
            "VERSION_UNKNOWN",
            "SOURCE_UNKNOWN",
            "REVISION_UNKNOWN",
            "LICENSE_ID_UNKNOWN",
            "SOURCE_CHECKSUM_UNKNOWN",
            "ARCHIVE_INTEGRITY_NOT_VERIFIED",
        ):
            self.assertIn(expected, reasons)
        self.assertEqual(result["counts"]["known_licenses"], 0)
        self.assertEqual(result["counts"]["unknown_licenses"], 1)

    # 12. File output and CLI error handling
    def test_12_file_output_and_cli_errors(self) -> None:
        self.create_component()
        out_path = self.tmp_root / "nested" / "dir" / "sbom.spdx.json"
        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--format",
            "spdx-json",
            "--output",
            str(out_path),
            "--timestamp",
            FIXED_TIMESTAMP,
        )
        self.assertEqual(code, 0, msg=stdout + stderr)
        self.assertTrue(out_path.is_file())
        json.loads(out_path.read_text(encoding="utf-8"))
        self.assertIn("Bharat-OS Repository-Level Source Dependency SBOM", stdout)

        # Output to stdout keeps the SBOM clean on stdout and summary on stderr.
        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--timestamp",
            FIXED_TIMESTAMP,
        )
        self.assertEqual(code, 0)
        parsed = json.loads(stdout)
        self.assertEqual(parsed["spdxVersion"], "SPDX-2.3")
        self.assertIn("Total components discovered:          1", stderr)

        # --quiet suppresses the summary.
        code, stdout, stderr = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--output",
            str(self.tmp_root / "quiet.spdx.json"),
            "--quiet",
        )
        self.assertEqual(code, 0)
        self.assertEqual(stdout, "")
        self.assertEqual(stderr, "")

        # Existing inventory report is accepted.
        inv_report, _ = li.run_inventory(self.repo_root, ["third_party"])
        inv_path = self.tmp_root / "inventory.json"
        inv_path.write_text(li.format_json(inv_report), encoding="utf-8")
        inv_out = self.tmp_root / "from-inventory.spdx.json"
        code, _, err = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--inventory",
            str(inv_path),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--output",
            str(inv_out),
            "--quiet",
        )
        self.assertEqual(code, 0, msg=err)
        inv_doc = json.loads(inv_out.read_text(encoding="utf-8"))
        self.assertEqual(len(inv_doc["packages"]), 2)

        # CLI errors return 2.
        code, _, _ = self.run_cli(
            "--repo-root", str(self.repo_root), "--format", "cyclonedx-json"
        )
        self.assertEqual(code, 2)
        code, _, err = self.run_cli(
            "--repo-root", str(self.tmp_root / "missing-repo"), "--timestamp", FIXED_TIMESTAMP
        )
        self.assertEqual(code, 2)
        code, _, err = self.run_cli(
            "--repo-root", str(self.repo_root), "--timestamp", "not-a-timestamp"
        )
        self.assertEqual(code, 2)
        self.assertIn("invalid timestamp", err)
        with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "abc"}, clear=False):
            code, _, err = self.run_cli("--repo-root", str(self.repo_root))
        self.assertEqual(code, 2)
        self.assertIn("SOURCE_DATE_EPOCH", err)

        # Output path that is a directory fails cleanly.
        dir_out = self.tmp_root / "dir-output"
        dir_out.mkdir()
        code, _, err = self.run_cli(
            "--repo-root",
            str(self.repo_root),
            "--timestamp",
            FIXED_TIMESTAMP,
            "--output",
            str(dir_out),
        )
        self.assertEqual(code, 2)
        self.assertIn("is a directory", err)


if __name__ == "__main__":
    unittest.main()
