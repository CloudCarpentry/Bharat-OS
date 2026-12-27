import contextlib
import importlib.util
import io
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


class TestCheckProfiles(unittest.TestCase):
    def setUp(self):
        # Dynamically find the repo root relative to this test file
        self.repo_root = Path(__file__).resolve().parents[3]
        self.script_path = self.repo_root / "tools/check_profiles.py"

    def _load_module(self):
        spec = importlib.util.spec_from_file_location("check_profiles", str(self.script_path))
        check_profiles = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(check_profiles)
        return check_profiles

    def _write_config(self, tmpdir_path, data):
        config_file = tmpdir_path / "build_config.json"
        if isinstance(data, str):
            config_file.write_text(data, encoding="utf-8")
        else:
            config_file.write_text(json.dumps(data), encoding="utf-8")
        return config_file

    def _write_text(self, path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def _run_main(self, config_file, docs_paths):
        check_profiles = self._load_module()
        check_profiles.BUILD_CONFIG = Path(config_file)
        check_profiles.DOCS_DIRS = [Path(path) for path in docs_paths]
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            result = check_profiles.main()
        return result, output.getvalue()

    def test_valid_build_configuration_success(self):
        """Valid build config with documented profiles returns success."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path,
                {
                    "builds": {
                        "desktop_build": {"profile": "DESKTOP"},
                        "edge_build": {"profile": "EDGE"},
                    }
                },
            )
            readme_file = self._write_text(
                tmpdir_path / "README.md",
                "# Bharat-OS\nUses DESKTOP and EDGE profiles.",
            )

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

    def test_get_build_profiles_distinguishes_valid_and_invalid_configs(self):
        """Helper raises distinct errors instead of returning an empty set."""
        check_profiles = self._load_module()
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)

            missing = tmpdir_path / "missing.json"
            with self.assertRaises(check_profiles.MissingConfigError):
                check_profiles.get_build_profiles(missing)

            malformed = self._write_config(tmpdir_path, "{not json")
            with self.assertRaises(check_profiles.InvalidConfigError):
                check_profiles.get_build_profiles(malformed)

            valid = self._write_config(
                tmpdir_path,
                {"builds": {"b1": {"profile": "edge"}, "b2": {"profile": "EDGE"}}},
            )
            self.assertEqual(check_profiles.get_build_profiles(valid), {"EDGE"})

    def test_missing_configuration_file(self):
        """Missing configuration returns a non-zero config error code."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = tmpdir_path / "does_not_exist.json"
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 2)
            self.assertIn("Error:", output)
            self.assertNotIn("OK:", output)

    def test_unreadable_configuration_file(self):
        """Unreadable configuration returns a non-zero config error code."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(tmpdir_path, {"builds": {"b": {"profile": "DESKTOP"}}})
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            with patch.object(Path, "read_text", side_effect=PermissionError("denied")):
                result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 2)
            self.assertIn("cannot read", output)
            self.assertNotIn("OK:", output)

    def test_malformed_json(self):
        """Malformed JSON returns a non-zero config error code."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(tmpdir_path, "{bad json")
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 2)
            self.assertIn("cannot parse", output)
            self.assertNotIn("OK:", output)

    def test_invalid_json_root(self):
        """Non-object JSON roots are rejected."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            for root in ([], "text", 42, None):
                with self.subTest(root=root):
                    config_file = tmpdir_path / "build_config.json"
                    config_file.write_text(json.dumps(root), encoding="utf-8")
                    result, output = self._run_main(config_file, [readme_file])
                    self.assertEqual(result, 2)
                    self.assertIn("configuration root must be a JSON object", output)
                    self.assertNotIn("OK:", output)

    def test_missing_or_invalid_builds_field(self):
        """Missing, non-object or non-dict builds fields are rejected."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            cases = [
                ({}, "must contain a 'builds' field"),
                ({"builds": []}, "'builds' must be a JSON object"),
                ({"builds": "bad"}, "'builds' must be a JSON object"),
                ({"builds": None}, "'builds' must be a JSON object"),
            ]
            for data, expected in cases:
                with self.subTest(data=data):
                    config_file = self._write_config(tmpdir_path, data)
                    result, output = self._run_main(config_file, [readme_file])
                    self.assertEqual(result, 2)
                    self.assertIn(expected, output)
                    self.assertNotIn("OK:", output)

    def test_invalid_build_entries_and_profile_types(self):
        """Invalid build entries and profile values fail validation."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            cases = [
                ({"builds": {"bad": "not-an-object"}}, "must be a JSON object"),
                ({"builds": {"bad": {}}}, "missing the 'profile' field"),
                ({"builds": {"bad": {"profile": ""}}}, "must not be empty"),
                ({"builds": {"bad": {"profile": "   "}}}, "must not be empty"),
                ({"builds": {"bad": {"profile": 123}}}, "profile must be a string"),
                ({"builds": {"bad": {"profile": True}}}, "profile must be a string"),
                ({"builds": {"bad": {"profile": None}}}, "profile must be a string"),
                ({"builds": {"bad": {"profile": ["DESKTOP"]}}}, "profile must be a string"),
                ({"builds": {"bad": {"profile": "bad profile!"}}}, "invalid profile value"),
                ({"builds": {"bad": {"profile": "1BAD"}}}, "invalid profile value"),
                ({"builds": {"": {"profile": "DESKTOP"}}}, "non-empty string identifiers"),
            ]
            for data, expected in cases:
                with self.subTest(data=data):
                    config_file = self._write_config(tmpdir_path, data)
                    result, output = self._run_main(config_file, [readme_file])
                    self.assertEqual(result, 2)
                    self.assertIn(expected, output)
                    self.assertNotIn("OK:", output)

    def test_duplicate_profiles_are_valid_and_deduplicated(self):
        """Multiple builds sharing a profile yield one normalized profile."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path,
                {
                    "builds": {
                        "first": {"profile": "DESKTOP"},
                        "second": {"profile": "desktop"},
                    }
                },
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            check_profiles = self._load_module()
            self.assertEqual(check_profiles.get_build_profiles(config_file), {"DESKTOP"})

            result, output = self._run_main(config_file, [readme_file])
            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

    def test_empty_build_inventory_is_not_success(self):
        """An empty build inventory must not report misleading success."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(tmpdir_path, {"builds": {}})
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 2)
            self.assertIn("at least one build entry", output)
            self.assertNotIn("OK:", output)

    def test_exact_profile_matching(self):
        """Only exact tokens match; substrings of tokens do not count."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "TEST_PROFILE"}}}
            )
            readme_file = self._write_text(
                tmpdir_path / "README.md",
                "TEST_PROFILE_EXTRA and MY_TEST_PROFILE are different tokens.",
            )

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 1)
            self.assertIn("ERR: The following build profiles are not mentioned", output)
            self.assertNotIn("OK:", output)

    def test_exact_profile_matching_accepts_exact_token(self):
        """Exact token match succeeds."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "TEST_PROFILE"}}}
            )
            readme_file = self._write_text(
                tmpdir_path / "README.md", "Use `TEST_PROFILE` for this build."
            )

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

    def test_supported_aliases_and_normalization(self):
        """Aliases and normalization are applied consistently."""
        check_profiles = self._load_module()
        self.assertEqual(check_profiles.normalize_token(" ev-automobile "), "EV_AUTOMOBILE")
        self.assertEqual(check_profiles.normalize_token("ev automobile"), "EV_AUTOMOBILE")
        self.assertEqual(check_profiles.normalize_token("EV_AUTOMOBILE"), "EV_AUTOMOBILE")

        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)

            # Alias AUTOMOTIVE documents AUTOMOBILE.
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "AUTOMOBILE"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "AUTOMOTIVE")
            result, output = self._run_main(config_file, [readme_file])
            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

            # Normalized config value matches exact documented token.
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": " ev automobile "}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "EV_AUTOMOBILE")
            result, output = self._run_main(config_file, [readme_file])
            self.assertEqual(result, 0)

            # Hyphenated document token normalizes to the profile token.
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "EV_AUTOMOBILE"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "EV-AUTOMOBILE")
            result, output = self._run_main(config_file, [readme_file])
            self.assertEqual(result, 0)

            # Alias ELECTRIC_VEHICLE documents EV_AUTOMOBILE.
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "ev-automobile"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "ELECTRIC_VEHICLE")
            result, output = self._run_main(config_file, [readme_file])
            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

    def test_missing_documented_profiles_sorted(self):
        """Missing profiles are reported in deterministic sorted order."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path,
                {
                    "builds": {
                        "one": {"profile": "ZETA"},
                        "two": {"profile": "MIDDLE"},
                        "three": {"profile": "ALPHA"},
                    }
                },
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "# No profiles")

            result, output = self._run_main(config_file, [readme_file])

            self.assertEqual(result, 1)
            err_section = output.split("ERR:", 1)[1]
            positions = [err_section.index(f"- {name}") for name in ("ALPHA", "MIDDLE", "ZETA")]
            self.assertEqual(positions, sorted(positions))

    def test_nested_markdown_documents(self):
        """Markdown files in nested architecture directories are discovered."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "NESTED_PROFILE"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "# No profiles")
            docs_dir = tmpdir_path / "docs" / "architecture"
            self._write_text(docs_dir / "level1" / "level2" / "profile.md", "NESTED_PROFILE")

            result, output = self._run_main(config_file, [readme_file, docs_dir])

            self.assertEqual(result, 0)
            self.assertIn("OK: All build_config profiles are mentioned", output)

    def test_unreadable_documentation_is_not_success(self):
        """An unreadable documentation file cannot produce validation success."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "DESKTOP"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")
            unreadable = self._write_text(
                tmpdir_path / "docs" / "architecture" / "unreadable.md", "EDGE"
            )

            real_read_text = Path.read_text

            def fake_read_text(path, *args, **kwargs):
                if path == unreadable:
                    raise PermissionError("denied")
                return real_read_text(path, *args, **kwargs)

            with patch.object(Path, "read_text", fake_read_text):
                result, output = self._run_main(
                    config_file, [readme_file, tmpdir_path / "docs" / "architecture"]
                )

            self.assertEqual(result, 1)
            self.assertIn("cannot read documentation file", output)
            self.assertNotIn("OK:", output)

    def test_missing_documentation_path_is_not_success(self):
        """A missing configured documentation path fails validation."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "DESKTOP"}}}
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            result, output = self._run_main(
                config_file, [readme_file, tmpdir_path / "docs" / "missing"]
            )

            self.assertEqual(result, 1)
            self.assertIn("documentation path not found", output)
            self.assertNotIn("OK:", output)

    def test_deterministic_output(self):
        """Repeated runs with the same inputs produce identical output."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            config_file = self._write_config(
                tmpdir_path,
                {
                    "builds": {
                        "z": {"profile": "ZETA"},
                        "a": {"profile": "ALPHA"},
                    }
                },
            )
            readme_file = self._write_text(tmpdir_path / "README.md", "# No profiles")

            result1, output1 = self._run_main(config_file, [readme_file])
            result2, output2 = self._run_main(config_file, [readme_file])

            self.assertEqual(result1, 1)
            self.assertEqual(result2, 1)
            self.assertEqual(output1, output2)

            known_section = output1.split("Known build profiles:", 1)[1].split(
                "Documented profile tokens", 1
            )[0]
            self.assertLess(known_section.index("- ALPHA"), known_section.index("- ZETA"))

    def test_exit_codes(self):
        """Success returns 0, documentation failures return 1, config errors return 2."""
        with tempfile.TemporaryDirectory() as tmpdir:
            tmpdir_path = Path(tmpdir)
            readme_file = self._write_text(tmpdir_path / "README.md", "DESKTOP")

            success_config = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "DESKTOP"}}}
            )
            result, _ = self._run_main(success_config, [readme_file])
            self.assertEqual(result, 0)

            missing_doc_config = self._write_config(
                tmpdir_path, {"builds": {"b": {"profile": "UNDOCUMENTED"}}}
            )
            result, _ = self._run_main(missing_doc_config, [readme_file])
            self.assertEqual(result, 1)

            invalid_config = self._write_config(tmpdir_path, {"builds": []})
            result, _ = self._run_main(invalid_config, [readme_file])
            self.assertEqual(result, 2)


if __name__ == "__main__":
    unittest.main()
