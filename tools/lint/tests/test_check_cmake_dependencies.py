#!/usr/bin/env python3
"""Regression tests for CMake dependency-linter baseline handling."""

from __future__ import annotations

import importlib.util
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


LINTER_PATH = Path(__file__).resolve().parents[1] / "check_cmake_dependencies.py"
SPEC = importlib.util.spec_from_file_location("check_cmake_dependencies", LINTER_PATH)
assert SPEC is not None and SPEC.loader is not None
LINTER = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = LINTER
SPEC.loader.exec_module(LINTER)


class SyntheticFileApi:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.reply_dir = root / ".cmake" / "api" / "v1" / "reply"
        self.reply_dir.mkdir(parents=True)
        self._target_count = 0

    def add_target(
        self,
        name: str,
        source: str,
        dependencies: tuple[str, ...] = (),
        tag: str = "",
        link: dict | None = None,
    ) -> dict:
        target_id = f"{name}::@{tag or self._target_count}"
        json_file = f"target-{self._target_count}.json"
        self._target_count += 1
        target = {
            "id": target_id,
            "name": name,
            "paths": {"source": source},
            "dependencies": [{"id": dep_id} for dep_id in dependencies],
        }
        if link is not None:
            target["link"] = link
        (self.reply_dir / json_file).write_text(json.dumps(target), encoding="utf-8")
        return {"id": target_id, "name": name, "jsonFile": json_file}

    def add_raw_target_ref(self, target_id: str, name: str, json_file: str) -> dict:
        return {"id": target_id, "name": name, "jsonFile": json_file}

    def write_codemodel(self, configurations: list[dict], json_file: str) -> None:
        codemodel = {"configurations": configurations}
        (self.reply_dir / json_file).write_text(json.dumps(codemodel), encoding="utf-8")

    def write_index(self, codemodel_file: str, index_file: str, mtime_ns: int) -> None:
        index = {
            "reply": {
                "client-linter": {
                    "query.json": {
                        "responses": [{
                            "kind": "codemodel",
                            "version": {"major": 2, "minor": 6},
                            "jsonFile": codemodel_file,
                        }]
                    }
                }
            }
        }
        path = self.reply_dir / index_file
        path.write_text(json.dumps(index), encoding="utf-8")
        os.utime(path, ns=(mtime_ns, mtime_ns))


class SyntheticFileApiTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp_dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp_dir.cleanup)
        self.build_dir = Path(self.temp_dir.name)
        self.fixture = SyntheticFileApi(self.build_dir)

    @staticmethod
    def config(name: str, *targets: dict) -> dict:
        return {"name": name, "targets": list(targets)}

    def analyze(self, baseline=None) -> list[dict]:
        return LINTER.analyze_dependencies(self.build_dir, baseline)

    def test_valid_graph_and_external_link_item(self) -> None:
        core = self.fixture.add_target(
            "kernel_part", "core/kernel/src",
            link={"commandFragments": [{"fragment": "-lexternal_sdk", "role": "libraries"}]},
        )
        kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", (core["id"],)
        )
        self.fixture.write_codemodel(
            [self.config("Debug", kernel, core)], "codemodel-v2-current.json"
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        self.assertEqual(self.analyze(), [])

    def test_prohibited_kernel_dependencies(self) -> None:
        for target_name, target_layer in (
            ("subsys_manager", "core/services"),
            ("bharatos_personality_windows", "core/personalities"),
        ):
            with self.subTest(target=target_name):
                fixture = SyntheticFileApi(self.build_dir / target_name)
                dependency = fixture.add_target(target_name, target_layer)
                kernel = fixture.add_target(
                    "kernel.elf", "core/kernel/src", (dependency["id"],)
                )
                fixture.write_codemodel(
                    [self.config("Release", kernel, dependency)],
                    "codemodel-v2-current.json",
                )
                fixture.write_index(
                    "codemodel-v2-current.json", "index-current.json", 1_000_000_000
                )

                violations = LINTER.analyze_dependencies(fixture.root)
                self.assertEqual(len(violations), 1)
                self.assertEqual(violations[0]["source_target"], "kernel.elf")
                self.assertEqual(violations[0]["target_target"], target_name)

    def test_latest_index_selects_current_codemodel_not_stale_filename(self) -> None:
        stale_dependency = self.fixture.add_target(
            "subsys_manager", "core/services", tag="stale"
        )
        stale_kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", (stale_dependency["id"],), tag="stale"
        )
        self.fixture.write_codemodel(
            [self.config("Release", stale_kernel, stale_dependency)],
            "codemodel-v2-z-stale.json",
        )
        self.fixture.write_index(
            "codemodel-v2-z-stale.json", "index-old.json", 1_000_000_000
        )

        current_kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", tag="current"
        )
        self.fixture.write_codemodel(
            [self.config("Release", current_kernel)],
            "codemodel-v2-a-current.json",
        )
        self.fixture.write_index(
            "codemodel-v2-a-current.json", "index-current.json", 2_000_000_000
        )

        self.assertEqual(self.analyze(), [])

    def test_incomplete_latest_index_does_not_fall_back_to_stale_graph(self) -> None:
        kernel = self.fixture.add_target("kernel.elf", "core/kernel/src")
        self.fixture.write_codemodel(
            [self.config("Release", kernel)], "codemodel-v2-stale.json"
        )
        self.fixture.write_index(
            "codemodel-v2-stale.json", "index-old.json", 1_000_000_000
        )

        current_index = self.fixture.reply_dir / "index-current.json"
        current_index.write_text(json.dumps({"reply": {}}), encoding="utf-8")
        os.utime(current_index, ns=(2_000_000_000, 2_000_000_000))

        with self.assertRaisesRegex(
            LINTER.DependencyAnalysisError, "no client-linter query responses"
        ):
            self.analyze()

    def test_missing_target_json_fails_analysis(self) -> None:
        missing = self.fixture.add_raw_target_ref(
            "kernel.elf::@missing", "kernel.elf", "missing-target.json"
        )
        self.fixture.write_codemodel(
            [self.config("Release", missing)], "codemodel-v2-current.json"
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        with self.assertRaisesRegex(LINTER.DependencyAnalysisError, "Cannot read CMake target"):
            self.analyze()

    def test_malformed_target_json_fails_analysis(self) -> None:
        (self.fixture.reply_dir / "broken-target.json").write_text("{", encoding="utf-8")
        broken = self.fixture.add_raw_target_ref(
            "kernel.elf::@broken", "kernel.elf", "broken-target.json"
        )
        self.fixture.write_codemodel(
            [self.config("Release", broken)], "codemodel-v2-current.json"
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        with self.assertRaisesRegex(LINTER.DependencyAnalysisError, "Cannot read CMake target"):
            self.analyze()

    def test_unresolved_dependency_fails_analysis(self) -> None:
        kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", ("missing::@target",)
        )
        self.fixture.write_codemodel(
            [self.config("Release", kernel)], "codemodel-v2-current.json"
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        with self.assertRaisesRegex(LINTER.DependencyAnalysisError, "Unresolved dependency identifier"):
            self.analyze()

    def test_violation_in_second_configuration_is_reported(self) -> None:
        debug_kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", tag="debug"
        )
        release_dependency = self.fixture.add_target(
            "subsys_manager", "core/services", tag="release"
        )
        release_kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src",
            (release_dependency["id"],), tag="release",
        )
        self.fixture.write_codemodel(
            [
                self.config("Debug", debug_kernel),
                self.config("Release", release_kernel, release_dependency),
            ],
            "codemodel-v2-current.json",
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        violations = self.analyze()
        self.assertEqual(len(violations), 1)
        self.assertEqual(violations[0]["configuration"], "Release")

    def test_existing_baseline_suppresses_known_violation(self) -> None:
        service = self.fixture.add_target("subsys_manager", "core/services")
        kernel = self.fixture.add_target(
            "kernel.elf", "core/kernel/src", (service["id"],)
        )
        self.fixture.write_codemodel(
            [self.config("Release", kernel, service)], "codemodel-v2-current.json"
        )
        self.fixture.write_index(
            "codemodel-v2-current.json", "index-current.json", 1_000_000_000
        )

        self.assertEqual(
            self.analyze({"kernel.elf -> subsys_manager"}),
            [],
        )


class CommandLineBaselineTests(unittest.TestCase):
    def run_main(self, arguments: list[str], invalid_graph: bool = False) -> int:
        with tempfile.TemporaryDirectory() as temp_dir:
            analyzer = (
                mock.Mock(side_effect=LINTER.DependencyAnalysisError("missing target"))
                if invalid_graph
                else mock.Mock(side_effect=lambda _build_dir, baseline: [] if baseline else [
                    {
                        "source_target": "kernel.elf",
                        "source_layer": "kernel",
                        "target_target": "subsys_manager",
                        "target_layer": "services",
                        "message": "upward dependency",
                        "configuration": "Release",
                    }
                ])
            )
            with (
                mock.patch.object(sys, "argv", [str(LINTER_PATH), *arguments]),
                mock.patch.object(LINTER, "register_query"),
                mock.patch.object(LINTER, "run_configure", return_value=True),
                mock.patch.object(LINTER, "analyze_dependencies", analyzer),
            ):
                try:
                    LINTER.main()
                except SystemExit as error:
                    return int(error.code)
        self.fail("main() did not exit")

    def test_checked_in_baseline_is_applied_by_default(self) -> None:
        self.assertEqual(self.run_main(["--strict"]), 0)

    def test_no_baseline_exposes_known_debt(self) -> None:
        self.assertEqual(self.run_main(["--strict", "--no-baseline"]), 1)

    def test_invalid_analysis_fails_without_strict_mode(self) -> None:
        self.assertEqual(self.run_main([], invalid_graph=True), 1)

    def test_invalid_analysis_fails_in_strict_mode(self) -> None:
        self.assertEqual(self.run_main(["--strict"], invalid_graph=True), 1)


if __name__ == "__main__":
    unittest.main()
