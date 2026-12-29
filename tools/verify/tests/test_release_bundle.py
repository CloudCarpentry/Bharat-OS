"""Synthetic tests for tools/verify/generate_release_bundle.py and verify_release_bundle.py (FB-007F).

All fixtures are clearly labelled synthetic. They exercise tool behavior only and
are never genuine product build evidence.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import stat
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr
from pathlib import Path
from typing import Any, Dict, List, Optional

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.verify import generate_release_bundle as grb
from tools.verify import verify_release_bundle as vrb
from tools.verify.tests.test_product_sbom import ProductFixture

NOW = "2026-12-29T00:00:00Z"


class ReleaseBundleTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = Path(self._tmp.name)
        self.repo = self.tmp_root / "repo"

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def fixture(self, profile: str = "gui", **kwargs: Any) -> ProductFixture:
        return ProductFixture(self.repo).create(profile, **kwargs)

    def generate(
        self,
        fx: ProductFixture,
        *,
        output_dir: str = "release-evidence",
        zip_archive: bool = False,
        strict: bool = False,
        release_version: Optional[str] = None,
        test_results: Optional[Path] = None,
        now: str = NOW,
        extra_args: Optional[List[str]] = None,
    ) -> tuple[int, Path, Optional[Path]]:
        repo = fx.repo
        args = [
            "--repo-root",
            str(repo),
            "--manifest",
            str(fx.manifest_path.relative_to(repo)),
            "--repository-sbom",
            "build/sbom/bharat-os.spdx.json",
            "--output-dir",
            output_dir,
            "--now",
            now,
            "--quiet",
        ]
        if fx.evidence_input_path is not None:
            args.extend(["--evidence-file", str(fx.evidence_input_path.relative_to(repo))])
        if release_version is not None:
            args.extend(["--release-version", release_version])
        if test_results is not None:
            args.extend(["--test-results", str(test_results.relative_to(repo))])
        if zip_archive:
            args.append("--zip")
        if strict:
            args.append("--strict")
        args.extend(extra_args or [])
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            rc = grb.main(args)
        bundle_dir = repo / output_dir
        zip_path = (repo / (output_dir + ".zip")) if zip_archive else None
        return rc, bundle_dir, zip_path

    def verify(
        self,
        bundle_dir: Path,
        *,
        repo_root: Optional[Path] = None,
        zip_path: Optional[Path] = None,
        strict: bool = False,
    ) -> Dict[str, Any]:
        return vrb.verify_bundle(
            bundle_dir,
            repo_root=repo_root if repo_root is not None else bundle_dir.parent,
            zip_path=zip_path,
            strict=strict,
        )

    def bundle_files(self, bundle_dir: Path) -> set[str]:
        return {
            p.relative_to(bundle_dir).as_posix()
            for p in bundle_dir.rglob("*")
            if p.is_file() and not p.is_symlink()
        }

    # 1. Required layout for GUI bundle.
    def test_01_required_layout_gui(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        files = self.bundle_files(bundle_dir)
        for required in grb.REQUIRED_BUNDLE_FILES:
            self.assertIn(required, files, msg=required)
        self.assertTrue((bundle_dir / "LICENSES").is_dir())

    # 2. Required layout for ARM32 bundle.
    def test_02_required_layout_arm32(self) -> None:
        fx = self.fixture("arm32")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        files = self.bundle_files(bundle_dir)
        for required in grb.REQUIRED_BUNDLE_FILES:
            self.assertIn(required, files, msg=required)

    # 3. Verifier accepts a generated bundle.
    def test_03_verifier_integrity_passes(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        report = self.verify(bundle_dir)
        self.assertTrue(report["integrity_verified"])
        self.assertEqual(report["summary"]["integrity_finding_count"], 0)

    # 4. Contrasting profiles.
    def test_04_contrasting_profiles(self) -> None:
        gui = self.fixture("gui")
        rcg, bundle_g, _ = self.generate(gui)
        self.assertEqual(rcg, 0)
        arm_repo = self.tmp_root / "armrepo"
        # Reuse a second repo to avoid clobbering.
        self.repo = arm_repo
        arm = ProductFixture(arm_repo).create("arm32")
        rca, bundle_a, _ = self.generate(arm)
        self.assertEqual(rca, 0)
        g_manifest = json.loads((bundle_g / "RELEASE-MANIFEST.json").read_text())
        a_manifest = json.loads((bundle_a / "RELEASE-MANIFEST.json").read_text())
        self.assertEqual(g_manifest["release"]["product"]["architecture"], "x86_64")
        self.assertEqual(g_manifest["release"]["product"]["memory_model"], "MMU_FULL")
        self.assertEqual(a_manifest["release"]["product"]["architecture"], "arm32")
        self.assertEqual(a_manifest["release"]["product"]["memory_model"], "MPU_ONLY")
        # Reset repo for tearDown consistency not required.

    # 5. Strict mode rejects synthetic evidence.
    def test_05_strict_rejects_synthetic(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx, strict=False)
        self.assertEqual(rc, 0)
        report = self.verify(bundle_dir, strict=True)
        self.assertFalse(report["strict_passed"])
        codes = {f["code"] for f in report["strict_findings"]}
        self.assertIn("SYNTHETIC_EVIDENCE_NOT_GENUINE", codes)

    # 6. Modified evidence file detected.
    def test_06_modified_evidence_file_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        target = bundle_dir / "sbom" / "product-evidence.json"
        target.write_bytes(target.read_bytes() + b"\n/* tampered */\n")
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertTrue(codes & {"EVIDENCE_HASH_MISMATCH", "MISSING_FROM_SHA256SUMS"})

    # 7. Missing required file detected.
    def test_07_missing_required_file_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        (bundle_dir / "THIRD-PARTY-NOTICES.txt").unlink()
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertIn("MISSING_REQUIRED_FILE", codes)

    # 8. SHA256SUMS mismatch detected.
    def test_08_sha256sums_mismatch_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        sha = bundle_dir / "SHA256SUMS"
        text = sha.read_text()
        # corrupt first digest
        lines = text.splitlines()
        if lines:
            lines[0] = "0" * 64 + lines[0][64:]
        sha.write_text("\n".join(lines) + "\n")
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertTrue(codes & {"EVIDENCE_HASH_MISMATCH", "SHA256SUMS_MALFORMED"})

    # 9. Artifact checksum mismatch detected.
    def test_09_artifact_checksum_mismatch_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        artifact_rel = "build/x86_64-gui/kernel/kernel.elf"
        (fx.repo / artifact_rel).write_bytes(b"TAMPERED AFTER BUNDLE")
        report = self.verify(bundle_dir, repo_root=fx.repo)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertIn("ARTIFACT_CHECKSUM_MISMATCH", codes)

    # 10. Synthetic fixture clearly labelled.
    def test_10_synthetic_fixture_labelled(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        self.assertTrue(manifest["synthetic_fixture"])
        readme = (bundle_dir / "RELEASE-NOTES.md").read_text()
        self.assertIn("synthetic", readme.lower())
        readiness = json.loads((bundle_dir / "qualification" / "release-readiness.json").read_text())
        self.assertTrue(readiness["synthetic_fixture"])

    # 11. Real product qualification blocked.
    def test_11_real_product_qualification_blocked(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        self.assertEqual(manifest["qualification"]["real_product_qualification"], "BLOCKED")
        readiness = json.loads((bundle_dir / "qualification" / "release-readiness.json").read_text())
        self.assertEqual(readiness["real_product_qualification"], "BLOCKED")

    # 12. Qualification states never silently pass for synthetic.
    def test_12_qualification_states_not_all_pass(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        gates = {g["id"]: g["status"] for g in manifest["qualification"]["gates"]}
        self.assertEqual(set(gates), set(grb.GATE_IDS))
        self.assertTrue(any(v != grb.PASS for v in gates.values()))
        self.assertNotEqual(manifest["qualification"]["overall_status"], "PASS")

    # 13. Missing evidence never becomes PASS.
    def test_13_missing_evidence_never_pass(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        gates = {g["id"]: g["status"] for g in manifest["qualification"]["gates"]}
        self.assertNotEqual(gates["host_testing"], grb.PASS)
        self.assertNotEqual(gates["qemu_testing"], grb.PASS)
        self.assertNotEqual(gates["real_hardware_testing"], grb.PASS)

    # 14. TF-PSA advisory preserved.
    def test_14_tf_psa_advisory_preserved(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        readiness = json.loads((bundle_dir / "qualification" / "release-readiness.json").read_text())
        adv = readiness["advisory_preservation"]
        self.assertFalse(adv["tf_psa_crypto_1_2_0_suppressed"])
        self.assertFalse(adv["product_suppression_applied"])
        vuln = json.loads((bundle_dir / "security" / "vulnerability-report.json").read_text())
        # advisory database status present
        self.assertIn("advisory_database", vuln)

    # 15. Deterministic ZIP generation and verification.
    def test_15_deterministic_zip(self) -> None:
        fx = self.fixture("gui")
        rc1, bundle_dir1, zip1 = self.generate(fx, zip_archive=True)
        self.assertEqual(rc1, 0)
        self.assertTrue(zip1.is_file())
        # Regenerate in a second repo to compare bytes deterministically is expensive;
        # instead verify same bundle produces same ZIP when regenerated with same timestamp.
        out2 = fx.repo / "release-evidence-2"
        rc2, bundle_dir2, zip2 = self.generate(fx, output_dir="release-evidence-2", zip_archive=True, now=NOW)
        self.assertEqual(rc2, 0)
        self.assertEqual(zip1.read_bytes(), zip2.read_bytes())

    # 16. ZIP contents match bundle.
    def test_16_zip_contents_match(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, zip_path = self.generate(fx, zip_archive=True)
        self.assertEqual(rc, 0)
        report = self.verify(bundle_dir, zip_path=zip_path)
        self.assertTrue(report["integrity_verified"])
        self.assertEqual(report["zip"]["findings"], [])

    # 17. Corrupt ZIP detected.
    def test_17_corrupt_zip_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, zip_path = self.generate(fx, zip_archive=True)
        self.assertEqual(rc, 0)
        data = zip_path.read_bytes()
        zip_path.write_bytes(data[:-5] + b"XXXXX")
        report = self.verify(bundle_dir, zip_path=zip_path)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertTrue(codes & {"ARCHIVE_CORRUPT", "ARCHIVE_CONTENT_MISMATCH"})

    # 18. Unattributed license file detected.
    def test_18_unattributed_license_file_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        (bundle_dir / "LICENSES" / "extra.txt").write_text("extra license\n")
        # Add to SHA256SUMS? Leave missing to detect; verifier should flag unattributed or missing.
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertTrue(codes & {"UNATTRIBUTED_LICENSE_FILE", "MISSING_FROM_SHA256SUMS"})

    # 19. Path traversal in SHA256SUMS rejected.
    def test_19_path_traversal_in_sha256sums_rejected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        sha = bundle_dir / "SHA256SUMS"
        sha.write_text(sha.read_text() + "0" * 64 + "  ../escape.txt\n")
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertTrue(codes & {"UNSAFE_PATH", "MISSING_EVIDENCE_FILE"})

    # 20. Non-empty output dir rejected.
    def test_20_non_empty_output_dir_rejected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        # second generation into same non-empty dir should fail
        args = [
            "--repo-root",
            str(fx.repo),
            "--manifest",
            str(fx.manifest_path.relative_to(fx.repo)),
            "--repository-sbom",
            "build/sbom/bharat-os.spdx.json",
            "--output-dir",
            "release-evidence",
            "--now",
            NOW,
            "--quiet",
        ]
        if fx.evidence_input_path is not None:
            args.extend(["--evidence-file", str(fx.evidence_input_path.relative_to(fx.repo))])
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            rc2 = grb.main(args)
        self.assertEqual(rc2, 2)

    # 21. Bad manifest schema exits 2.
    def test_21_bad_manifest_schema_exits_2(self) -> None:
        fx = self.fixture("gui")
        # corrupt product manifest schema_version
        manifest = fx.load_manifest()
        manifest["schema_version"] = 999
        fx.save_manifest(manifest, recompute_identity=False)
        args = [
            "--repo-root",
            str(fx.repo),
            "--manifest",
            str(fx.manifest_path.relative_to(fx.repo)),
            "--repository-sbom",
            "build/sbom/bharat-os.spdx.json",
            "--output-dir",
            "release-evidence",
            "--now",
            NOW,
            "--quiet",
        ]
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            rc = grb.main(args)
        self.assertEqual(rc, 2)

    # 22. Verifier exit codes.
    def test_22_verifier_exit_codes(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        # non-strict integrity pass -> exit 0 via CLI
        import subprocess
        proc = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools/verify/verify_release_bundle.py"),
             "--bundle", str(bundle_dir), "--repo-root", str(fx.repo), "--quiet"],
            capture_output=True, text=True,
        )
        self.assertEqual(proc.returncode, 0)
        # strict -> exit 1
        proc2 = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools/verify/verify_release_bundle.py"),
             "--bundle", str(bundle_dir), "--repo-root", str(fx.repo), "--strict", "--quiet"],
            capture_output=True, text=True,
        )
        self.assertEqual(proc2.returncode, 1)
        # missing bundle -> exit 2
        proc3 = subprocess.run(
            [sys.executable, str(REPO_ROOT / "tools/verify/verify_release_bundle.py"),
             "--bundle", str(self.tmp_root / "nope"), "--quiet"],
            capture_output=True, text=True,
        )
        self.assertEqual(proc3.returncode, 2)

    # 23. Release version override and unknown.
    def test_23_release_version(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx, release_version="1.2.3")
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        self.assertEqual(manifest["release"]["product"]["version"], "1.2.3")
        # without override product manifest has no version -> UNKNOWN
        fx2_repo = self.tmp_root / "repo2"
        fx2 = ProductFixture(fx2_repo).create("gui")
        rc2, bundle_dir2, _ = self.generate(fx2)
        self.assertEqual(rc2, 0)
        manifest2 = json.loads((bundle_dir2 / "RELEASE-MANIFEST.json").read_text())
        self.assertEqual(manifest2["release"]["product"]["version"], "UNKNOWN")

    # 24. Notices contains component attribution.
    def test_24_notices_contains_components(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        notices = (bundle_dir / "THIRD-PARTY-NOTICES.txt").read_text()
        self.assertIn("third_party/lvgl", notices)
        self.assertIn("third_party/tf-psa-crypto", notices)

    # 25. License hash mismatch detected by verifier.
    def test_25_license_hash_mismatch_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        # Create a license record manually in manifest to trigger check.
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        (bundle_dir / "LICENSES" / "sample.txt").write_text("license text\n")
        digest = hashlib.sha256(b"license text\n").hexdigest()
        manifest["licenses"] = [
            {
                "component": "third_party/lvgl",
                "bundle_path": "LICENSES/sample.txt",
                "sha256": "0" * 64,
                "size_bytes": 13,
            }
        ]
        # Update SHA256SUMS? Add entry for new file manually.
        sha_file = bundle_dir / "SHA256SUMS"
        sha_file.write_text(sha_file.read_text() + digest + "  LICENSES/sample.txt\n")
        (bundle_dir / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        # Recompute manifest hash in SHA256SUMS
        manifest_digest = hashlib.sha256((bundle_dir / "RELEASE-MANIFEST.json").read_bytes()).hexdigest()
        # replace manifest line
        lines = [ln for ln in sha_file.read_text().splitlines() if "RELEASE-MANIFEST.json" not in ln]
        lines.append(f"{manifest_digest}  RELEASE-MANIFEST.json")
        sha_file.write_text("\n".join(lines) + "\n")
        report = self.verify(bundle_dir)
        self.assertFalse(report["integrity_verified"])
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertIn("LICENSE_HASH_MISMATCH", codes)

    # 26. Deterministic output bytes.
    def test_26_deterministic_output(self) -> None:
        fx = self.fixture("gui")
        rc1, bundle_dir1, _ = self.generate(fx, output_dir="out1")
        self.assertEqual(rc1, 0)
        # Need second separate repo to avoid non-empty dir; reuse same repo different output dir already done.
        rc2, bundle_dir2, _ = self.generate(fx, output_dir="out2")
        self.assertEqual(rc2, 0)
        files1 = sorted(p.relative_to(bundle_dir1).as_posix() for p in bundle_dir1.rglob("*") if p.is_file())
        files2 = sorted(p.relative_to(bundle_dir2).as_posix() for p in bundle_dir2.rglob("*") if p.is_file())
        self.assertEqual(files1, files2)
        for rel in files1:
            self.assertEqual(
                (bundle_dir1 / rel).read_bytes(),
                (bundle_dir2 / rel).read_bytes(),
                msg=rel,
            )

    # 27. Test results JSON host/qemu/hardware statuses carried.
    def test_27_test_results_statuses(self) -> None:
        fx = self.fixture("gui")
        tr = fx.manifest_dir_rel + "/test-results.json"
        fx.write_json(
            tr,
            {
                "synthetic_fixture": True,
                "host_testing": {"status": "PASS", "reason": "synthetic host tests passed"},
                "qemu_testing": {"status": "NOT_RUN", "reason": "no qemu"},
                "real_hardware_testing": {"status": "NOT_TESTED", "reason": "no hardware"},
            },
        )
        tr_path = fx.repo / tr
        rc, bundle_dir, _ = self.generate(fx, test_results=tr_path)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        gates = {g["id"]: g["status"] for g in manifest["qualification"]["gates"]}
        self.assertEqual(gates["host_testing"], grb.PASS)
        self.assertEqual(gates["qemu_testing"], grb.NOT_RUN)
        self.assertEqual(gates["real_hardware_testing"], grb.NOT_RUN)

    # 28. Verifier detects stale vulnerability assessment time.
    def test_28_stale_vulnerability_time_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        vuln_path = bundle_dir / "security" / "vulnerability-report.json"
        vuln = json.loads(vuln_path.read_text())
        vuln["assessment_time"] = "2020-01-01T00:00:00Z"
        vuln_path.write_text(json.dumps(vuln, indent=2, sort_keys=True) + "\n")
        # update manifest evidence hash too
        manifest_path = bundle_dir / "RELEASE-MANIFEST.json"
        manifest = json.loads(manifest_path.read_text())
        for entry in manifest.get("evidence_files", []):
            if entry.get("path") == "security/vulnerability-report.json":
                entry["sha256"] = hashlib.sha256(vuln_path.read_bytes()).hexdigest()
                entry["size_bytes"] = vuln_path.stat().st_size
        manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        digest = hashlib.sha256(vuln_path.read_bytes()).hexdigest()
        sha_file = bundle_dir / "SHA256SUMS"
        lines = [ln for ln in sha_file.read_text().splitlines() if "vulnerability-report.json" not in ln]
        lines.append(f"{digest}  security/vulnerability-report.json")
        lines = [ln for ln in lines if "RELEASE-MANIFEST.json" not in ln]
        lines.append(f"{hashlib.sha256(manifest_path.read_bytes()).hexdigest()}  RELEASE-MANIFEST.json")
        sha_file.write_text("\n".join(lines) + "\n")
        report = self.verify(bundle_dir)
        # integrity passes (hash updated) but strict finding for stale
        self.assertTrue(report["integrity_verified"])
        codes = {f["code"] for f in report["strict_findings"]}
        self.assertIn("STALE_VULNERABILITY_EVIDENCE", codes)

    # 29. Verifier detects readiness inconsistency.
    def test_29_readiness_inconsistency_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        readiness_path = bundle_dir / "qualification" / "release-readiness.json"
        readiness = json.loads(readiness_path.read_text())
        readiness["certification"] = True
        readiness_path.write_text(json.dumps(readiness, indent=2, sort_keys=True) + "\n")
        # update manifest evidence hash too
        manifest_path = bundle_dir / "RELEASE-MANIFEST.json"
        manifest = json.loads(manifest_path.read_text())
        for entry in manifest.get("evidence_files", []):
            if entry.get("path") == "qualification/release-readiness.json":
                entry["sha256"] = hashlib.sha256(readiness_path.read_bytes()).hexdigest()
                entry["size_bytes"] = readiness_path.stat().st_size
        manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        digest = hashlib.sha256(readiness_path.read_bytes()).hexdigest()
        sha_file = bundle_dir / "SHA256SUMS"
        lines = [ln for ln in sha_file.read_text().splitlines() if "release-readiness.json" not in ln]
        lines.append(f"{digest}  qualification/release-readiness.json")
        lines = [ln for ln in lines if "RELEASE-MANIFEST.json" not in ln]
        lines.append(f"{hashlib.sha256(manifest_path.read_bytes()).hexdigest()}  RELEASE-MANIFEST.json")
        sha_file.write_text("\n".join(lines) + "\n")
        report = self.verify(bundle_dir)
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertIn("READINESS_INCONSISTENT", codes)

    # 30. Verifier detects product identity mismatch.
    def test_30_product_identity_mismatch_detected(self) -> None:
        fx = self.fixture("gui")
        rc, bundle_dir, _ = self.generate(fx)
        self.assertEqual(rc, 0)
        manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text())
        manifest["release"]["product"]["name"] = "tampered-product-name"
        (bundle_dir / "RELEASE-MANIFEST.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        digest = hashlib.sha256((bundle_dir / "RELEASE-MANIFEST.json").read_bytes()).hexdigest()
        sha_file = bundle_dir / "SHA256SUMS"
        lines = [ln for ln in sha_file.read_text().splitlines() if "RELEASE-MANIFEST.json" not in ln]
        lines.append(f"{digest}  RELEASE-MANIFEST.json")
        sha_file.write_text("\n".join(lines) + "\n")
        report = self.verify(bundle_dir, repo_root=fx.repo)
        codes = {f["code"] for f in report["integrity_findings"]}
        self.assertIn("PRODUCT_IDENTITY_MISMATCH", codes)


if __name__ == "__main__":
    unittest.main()
