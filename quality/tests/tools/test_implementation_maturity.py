import json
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

    def test_development_explicitly_allowing_stub_passes(self):
        self.assertEqual(self.run_case("STUB", "DEVELOPMENT", "STUB").returncode, 0)

    def test_development_without_allowance_fails_closed(self):
        self.assertEqual(self.run_case("STUB", "DEBUG").returncode, 1)


if __name__ == "__main__":
    unittest.main()
