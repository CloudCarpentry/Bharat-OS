import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class ImplementationMaturityGateTests(unittest.TestCase):
    checker = Path("tools/check_implementation_maturity.py")

    def run_case(self, maturity, profile, *allow):
        manifest = {
            "schema_version": 1,
            "implementations": [{
                "id": "test.component",
                "maturity": maturity,
                "sources": ["AGENTS.md"],
                "evidence": "test fixture",
            }],
        }
        # Windows cannot reopen a NamedTemporaryFile that is still open.
        with tempfile.TemporaryDirectory() as directory:
            manifest_path = Path(directory) / "manifest.json"
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            command = [sys.executable, str(self.checker), "--manifest", str(manifest_path),
                       "--profile", profile]
            for maturity_name in allow:
                command.extend(["--allow", maturity_name])
            return subprocess.run(command, text=True, capture_output=True, check=False)

    def make_repo(self, root):
        repo_root = root / "repo"
        repo_root.mkdir()
        (repo_root / "AGENTS.md").write_text("fixture\n", encoding="utf-8")
        return repo_root

    def valid_manifest(self):
        return {
            "schema_version": 1,
            "implementations": [{
                "id": "test.component",
                "maturity": "REAL",
                "sources": ["AGENTS.md"],
                "evidence": "test fixture",
            }],
        }

    def run_manifest(self, payload, profile="RELEASE", allow=(), repo_root=None, raw=None):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            manifest_path = root / "manifest.json"
            if raw is not None:
                manifest_path.write_bytes(raw)
            else:
                manifest_path.write_text(json.dumps(payload), encoding="utf-8")
            command = [sys.executable, str(self.checker), "--manifest", str(manifest_path),
                       "--profile", profile]
            for maturity_name in allow:
                command.extend(["--allow", maturity_name])
            if repo_root is not None:
                command.extend(["--repo-root", str(repo_root)])
            return subprocess.run(command, text=True, capture_output=True, check=False)

    def test_valid_manifest_passes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repo_root = self.make_repo(root)
            result = self.run_manifest(self.valid_manifest(), repo_root=repo_root)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("PASSED: 1 implementation declarations checked for RELEASE", result.stdout)

    def test_invalid_json_fails_controlled(self):
        result = self.run_manifest(None, raw=b"{not json")
        self.assertEqual(result.returncode, 2)
        self.assertIn("ERROR: cannot load manifest:", result.stdout)
        self.assertNotIn("Traceback", result.stderr)

    def test_invalid_utf8_fails_controlled(self):
        result = self.run_manifest(None, raw=b'{"schema_version": 1, "implementations": ["\xff"]}')
        self.assertEqual(result.returncode, 2)
        self.assertIn("ERROR: cannot load manifest:", result.stdout)
        self.assertNotIn("Traceback", result.stderr)

    def test_missing_manifest_file_fails_controlled(self):
        with tempfile.TemporaryDirectory() as directory:
            missing = Path(directory) / "missing.json"
            result = subprocess.run(
                [sys.executable, str(self.checker), "--manifest", str(missing), "--profile", "RELEASE"],
                text=True, capture_output=True, check=False)
            self.assertEqual(result.returncode, 2)
            self.assertIn("ERROR: cannot load manifest:", result.stdout)
            self.assertNotIn("Traceback", result.stderr)

    def test_unreadable_manifest_path_fails_controlled(self):
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run(
                [sys.executable, str(self.checker), "--manifest", directory, "--profile", "RELEASE"],
                text=True, capture_output=True, check=False)
            self.assertEqual(result.returncode, 2)
            self.assertIn("ERROR: cannot load manifest:", result.stdout)
            self.assertNotIn("Traceback", result.stderr)

    def test_permission_denied_manifest_fails_controlled(self):
        if not hasattr(os, "geteuid") or os.geteuid() == 0:
            self.skipTest("permission checks do not apply when running as root")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "manifest.json"
            path.write_text(json.dumps(self.valid_manifest()), encoding="utf-8")
            path.chmod(0)
            try:
                result = subprocess.run(
                    [sys.executable, str(self.checker), "--manifest", str(path), "--profile", "RELEASE"],
                    text=True, capture_output=True, check=False)
            finally:
                path.chmod(0o600)
            self.assertEqual(result.returncode, 2)
            self.assertIn("ERROR: cannot load manifest:", result.stdout)
            self.assertNotIn("Traceback", result.stderr)

    def test_non_object_json_root_is_rejected(self):
        for payload in ([], "text", 1, None):
            with self.subTest(payload=payload):
                result = self.run_manifest(payload)
                self.assertEqual(result.returncode, 2)
                self.assertIn("ERROR: manifest root must be a JSON object", result.stdout)

    def test_invalid_schema_version_is_rejected(self):
        for version in (True, False, 1.0, "1", 2, 0, None):
            with self.subTest(version=version):
                manifest = self.valid_manifest()
                manifest["schema_version"] = version
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("ERROR: schema_version must be integer 1", result.stdout)

    def test_missing_manifest_fields_are_rejected(self):
        for field in ("schema_version", "implementations"):
            with self.subTest(field=field):
                manifest = self.valid_manifest()
                del manifest[field]
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("missing required fields", result.stdout)

    def test_missing_entry_fields_are_rejected(self):
        for field in ("id", "maturity", "sources", "evidence"):
            with self.subTest(field=field):
                manifest = self.valid_manifest()
                del manifest["implementations"][0][field]
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn(f"missing: {field}", result.stdout)

    def test_unknown_fields_are_rejected(self):
        manifest = self.valid_manifest()
        manifest["extra"] = 1
        result = self.run_manifest(manifest)
        self.assertEqual(result.returncode, 2)
        self.assertIn("unknown fields", result.stdout)
        manifest = self.valid_manifest()
        manifest["implementations"][0]["extra"] = 1
        result = self.run_manifest(manifest)
        self.assertEqual(result.returncode, 2)
        self.assertIn("unknown fields", result.stdout)

    def test_invalid_implementation_ids_are_rejected(self):
        for identifier in ("", "   ", 1, None, ["test.component"]):
            with self.subTest(identifier=identifier):
                manifest = self.valid_manifest()
                manifest["implementations"][0]["id"] = identifier
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("id must be a non-empty string", result.stdout)
                self.assertNotIn("Traceback", result.stderr)

    def test_duplicate_implementation_ids_are_rejected(self):
        manifest = self.valid_manifest()
        manifest["implementations"].append(dict(manifest["implementations"][0]))
        result = self.run_manifest(manifest)
        self.assertEqual(result.returncode, 2)
        self.assertIn("duplicate implementation id: test.component", result.stdout)

    def test_invalid_maturity_types_and_values_are_rejected(self):
        for maturity in (["REAL"], {"value": "REAL"}, 1, None, "real", "UNKNOWN", ""):
            with self.subTest(maturity=maturity):
                manifest = self.valid_manifest()
                manifest["implementations"][0]["maturity"] = maturity
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("invalid maturity", result.stdout)
                self.assertNotIn("Traceback", result.stderr)

    def test_invalid_sources_are_rejected(self):
        for sources in ([], "AGENTS.md", [1], [""], ["   "], [None]):
            with self.subTest(sources=sources):
                manifest = self.valid_manifest()
                manifest["implementations"][0]["sources"] = sources
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("sources", result.stdout)
                self.assertNotIn("Traceback", result.stderr)

    def test_invalid_evidence_is_rejected(self):
        for evidence in ("", "   ", 1, None, []):
            with self.subTest(evidence=evidence):
                manifest = self.valid_manifest()
                manifest["implementations"][0]["evidence"] = evidence
                result = self.run_manifest(manifest)
                self.assertEqual(result.returncode, 2)
                self.assertIn("evidence must be non-empty", result.stdout)

    def test_absolute_source_path_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repo_root = self.make_repo(root)
            manifest = self.valid_manifest()
            manifest["implementations"][0]["sources"] = [str((repo_root / "AGENTS.md").resolve())]
            result = self.run_manifest(manifest, repo_root=repo_root)
            self.assertEqual(result.returncode, 1)
            self.assertIn("absolute path", result.stdout)
            self.assertNotIn("PASSED", result.stdout)

    def test_repository_path_traversal_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repo_root = self.make_repo(root)
            outside = root / "outside.txt"
            outside.write_text("outside\n", encoding="utf-8")
            manifest = self.valid_manifest()
            manifest["implementations"][0]["sources"] = ["../outside.txt"]
            result = self.run_manifest(manifest, repo_root=repo_root)
            self.assertEqual(result.returncode, 1)
            self.assertIn("escapes repository root", result.stdout)
            self.assertNotIn("PASSED", result.stdout)

    def test_symlink_escape_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repo_root = self.make_repo(root)
            outside = root / "outside.txt"
            outside.write_text("outside\n", encoding="utf-8")
            link = repo_root / "link.txt"
            try:
                link.symlink_to(outside)
            except (OSError, NotImplementedError) as exc:
                self.skipTest(f"symlinks are not available: {exc}")
            manifest = self.valid_manifest()
            manifest["implementations"][0]["sources"] = ["link.txt"]
            result = self.run_manifest(manifest, repo_root=repo_root)
            self.assertEqual(result.returncode, 1)
            self.assertIn("escapes repository root", result.stdout)
            self.assertNotIn("PASSED", result.stdout)

    def test_missing_source_file_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            repo_root = self.make_repo(root)
            manifest = self.valid_manifest()
            manifest["implementations"][0]["sources"] = ["does/not/exist.c"]
            result = self.run_manifest(manifest, repo_root=repo_root)
            self.assertEqual(result.returncode, 1)
            self.assertIn("declared source does not exist", result.stdout)
            self.assertNotIn("PASSED", result.stdout)

    def test_empty_implementation_inventory_is_rejected(self):
        manifest = {"schema_version": 1, "implementations": []}
        result = self.run_manifest(manifest)
        self.assertEqual(result.returncode, 2)
        self.assertIn("implementations must be a non-empty array", result.stdout)
        self.assertNotIn("PASSED", result.stdout)

    def test_production_real_passes(self):
        self.assertEqual(self.run_case("REAL", "RELEASE").returncode, 0)

    def test_production_stub_fails(self):
        result = self.run_case("STUB", "RELEASE")
        self.assertEqual(result.returncode, 1)
        self.assertIn("STUB is forbidden", result.stdout)

    def test_production_test_only_fails(self):
        result = self.run_case("TEST_ONLY", "HARDENED")
        self.assertEqual(result.returncode, 1)
        self.assertIn("TEST_ONLY is forbidden", result.stdout)

    def test_production_rejects_allowances(self):
        for profile in ("RELEASE", "HARDENED"):
            for maturity in ("STUB", "TEST_ONLY"):
                with self.subTest(profile=profile, maturity=maturity):
                    result = self.run_case(maturity, profile, maturity)
                    self.assertEqual(result.returncode, 1)
                    self.assertIn(f"{maturity} is forbidden for {profile}", result.stdout)

    def test_development_explicitly_allowing_stub_passes(self):
        self.assertEqual(self.run_case("STUB", "DEVELOPMENT", "STUB").returncode, 0)

    def test_debug_explicitly_allowing_test_only_passes(self):
        self.assertEqual(self.run_case("TEST_ONLY", "DEBUG", "TEST_ONLY").returncode, 0)

    def test_development_without_allowance_fails_closed(self):
        self.assertEqual(self.run_case("STUB", "DEBUG").returncode, 1)

    def test_development_wrong_allowance_fails_closed(self):
        result = self.run_case("TEST_ONLY", "DEVELOPMENT", "STUB")
        self.assertEqual(result.returncode, 1)
        self.assertIn("TEST_ONLY requires explicit target allowance", result.stdout)


if __name__ == "__main__":
    unittest.main()
