import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).parents[3] / "tools" / "check_build_variant_equivalence.py"

DEFAULT_INSTRUMENTATION = {
    "variant": "DEBUG",
    "assertions": "ON",
    "symbols": "ON",
    "optimization": "UNOPTIMIZED",
    "tracing": "OFF",
    "test_hooks": "OFF",
    "poisoning": "OFF",
    "invariant_checking": "ON",
}


def config(board="qemu-virt", functional=None, extra_instrumentation=None):
    instrumentation = dict(DEFAULT_INSTRUMENTATION)
    instrumentation.update(extra_instrumentation or {})
    return {
        "schema_version": 1,
        "functional": {"board": board} if functional is None else functional,
        "instrumentation": instrumentation,
    }


class BuildVariantEquivalenceTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp_path = Path(self._tmp.name)

    def write_json(self, name, value):
        path = self.tmp_path / name
        path.write_text(json.dumps(value), encoding="utf-8")
        return path

    def run_paths(self, left_path, right_path):
        return subprocess.run(
            [sys.executable, str(TOOL), str(left_path), str(right_path)],
            capture_output=True,
            text=True,
            check=False,
        )

    def run_configs(self, left, right):
        return self.run_paths(
            self.write_json("debug.json", left),
            self.write_json("release.json", right),
        )

    def test_identical_functional_configurations_pass(self):
        result = self.run_configs(config(), config())
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = {"equivalent": True, "allowed_difference_class": "instrumentation"}
        self.assertEqual(result.stdout.strip(), json.dumps(expected, sort_keys=True))

    def test_permitted_instrumentation_differences_pass(self):
        release = config(extra_instrumentation={
            "variant": "RELEASE",
            "assertions": "OFF",
            "symbols": "OFF",
            "optimization": "OPTIMIZED",
            "tracing": "ON",
            "test_hooks": "ON",
            "poisoning": "ON",
            "invariant_checking": "OFF",
        })
        result = self.run_configs(config(), release)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), {
            "equivalent": True,
            "allowed_difference_class": "instrumentation",
        })

    def test_forbidden_instrumentation_key_fails(self):
        for left, right in (
            (config(extra_instrumentation={"production_service": "OFF"}), config()),
            (config(), config(extra_instrumentation={"production_service": "OFF"})),
        ):
            with self.subTest(left_has_forbidden=left["instrumentation"].get("production_service") == "OFF"):
                result = self.run_configs(left, right)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("non-whitelisted", result.stderr)
                self.assertIn("production_service", result.stderr)

    def test_different_functional_values_fail(self):
        result = self.run_configs(config(), config(board="different-board"))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(json.loads(result.stdout), {
            "equivalent": False,
            "unexpected_functional_differences": ["board"],
        })

    def test_missing_functional_key_versus_null_fails(self):
        with_null = config(functional={"board": "qemu-virt", "feature": None})
        without_key = config(functional={"board": "qemu-virt"})
        for left, right in ((with_null, without_key), (without_key, with_null)):
            with self.subTest(left_has_key="feature" in left["functional"]):
                result = self.run_configs(left, right)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(json.loads(result.stdout), {
                    "equivalent": False,
                    "unexpected_functional_differences": ["feature"],
                })

    def test_boolean_and_integer_values_are_not_equivalent(self):
        cases = (
            ({"flag": True}, {"flag": 1}, ["flag"]),
            ({"flag": False}, {"flag": 0}, ["flag"]),
            ({"nested": {"flag": True}}, {"nested": {"flag": 1}}, ["nested"]),
            ({"nested": {"flag": False}}, {"nested": {"flag": 0}}, ["nested"]),
            ({"items": [True]}, {"items": [1]}, ["items"]),
            ({"items": [{"flag": True}]}, {"items": [{"flag": 1}]}, ["items"]),
        )
        for left_functional, right_functional, expected in cases:
            with self.subTest(left=left_functional, right=right_functional):
                result = self.run_configs(
                    config(functional=left_functional),
                    config(functional=right_functional),
                )
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(json.loads(result.stdout), {
                    "equivalent": False,
                    "unexpected_functional_differences": expected,
                })

    def test_missing_functional_or_instrumentation_object_fails(self):
        valid = config()
        for key in ("functional", "instrumentation"):
            with self.subTest(key=key):
                invalid = config()
                del invalid[key]
                result = self.run_configs(invalid, valid)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("functional and instrumentation objects are required", result.stderr)

    def test_invalid_json_fails(self):
        valid = self.write_json("release.json", config())
        invalid = self.tmp_path / "debug.json"
        invalid.write_text("{not valid json", encoding="utf-8")
        result = self.run_paths(invalid, valid)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("cannot read", result.stderr)
        self.assertIn(str(invalid), result.stderr)

    def test_non_object_json_roots_fail(self):
        valid = self.write_json("release.json", config())
        for root in ([], "text", 1, 1.0, True, None):
            with self.subTest(root=root):
                path = self.write_json("debug.json", root)
                result = self.run_paths(path, valid)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("root JSON value must be an object", result.stderr)
                self.assertIn(str(path), result.stderr)

    def test_invalid_schema_versions_fail(self):
        valid = config()
        invalid_values = (True, False, 0, 2, "1", 1.0, None)
        for schema_version in invalid_values:
            with self.subTest(schema_version=schema_version):
                invalid = config()
                invalid["schema_version"] = schema_version
                result = self.run_configs(invalid, valid)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("unsupported schema_version", result.stderr)

        missing = config()
        del missing["schema_version"]
        result = self.run_configs(missing, valid)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unsupported schema_version", result.stderr)

    def test_missing_input_files_fail(self):
        valid = self.write_json("release.json", config())
        missing = self.tmp_path / "missing.json"
        for left_path, right_path in ((missing, valid), (valid, missing)):
            with self.subTest(left_missing=left_path == missing):
                result = self.run_paths(left_path, right_path)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("cannot read", result.stderr)
                self.assertIn(str(missing), result.stderr)


if __name__ == "__main__":
    unittest.main()
