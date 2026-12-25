"""Tests for the environment doctor and its tool manifest."""

import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from tools.environment import doctor

REPO_ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture
def manifest():
    return doctor.load_manifest()


def fake_tool(directory: Path, name: str, output: str, code: int = 0) -> None:
    path = directory / name
    path.write_text(f"#!/bin/sh\necho '{output}'\nexit {code}\n")
    path.chmod(0o755)


def test_manifest_is_consistent(manifest):
    ids = [t["id"] for t in manifest["tools"]]
    assert len(ids) == len(set(ids))
    for tool in manifest["tools"]:
        assert tool["kind"] in doctor.PROBES
        assert tool["needed_by"]
        assert set(tool["profiles"]) <= set(manifest["profiles"])
        if "min_version" in tool:
            # Quoted in YAML: a bare 3.20 would load as the float 3.2.
            assert isinstance(tool["min_version"], str)
    assert set(manifest["default_profiles"]) <= set(manifest["profiles"])


def test_cmake_minimum_matches_presets(manifest):
    presets = json.loads((REPO_ROOT / "CMakePresets.json").read_text())
    minimum = presets["cmakeMinimumRequired"]
    cmake = next(t for t in manifest["tools"] if t["id"] == "cmake")
    assert doctor.parse_version(cmake["min_version"]) == (minimum["major"], minimum["minor"])


def test_every_matrix_emulator_is_in_the_manifest(manifest):
    from tools.run_qemu_matrix import EMULATOR_MAP

    known = {c for t in manifest["tools"] for c in t.get("commands", [])}
    assert set(EMULATOR_MAP.values()) <= known
    assert set(EMULATOR_MAP) == set(manifest["cross_targets"])


@pytest.mark.skipif(sys.platform == "win32", reason="uses POSIX shell scripts")
@pytest.mark.parametrize("output, code, expected", [
    ("clang version 13.0.1", 0, doctor.FAIL),
    ("clang version 14.0.0", 0, doctor.PASS),
    ("no digits here", 0, doctor.FAIL),
    ("clang version 18.1.3", 1, doctor.FAIL),
])
def test_command_probe_checks_the_version(tmp_path, monkeypatch, output, code, expected):
    fake_tool(tmp_path, "clang", output, code)
    monkeypatch.setenv("PATH", str(tmp_path))
    status, _ = doctor.probe_command({"commands": ["clang"], "min_version": "14.0"})
    assert status == expected


def test_missing_tool_blocks_the_verdict_and_the_exit_code(tmp_path, monkeypatch, capsys):
    monkeypatch.setenv("PATH", str(tmp_path))
    assert doctor.main(["--profile", "qemu", "--json"]) == 1
    report = json.loads(capsys.readouterr().out)
    assert report["verdict"] == doctor.BLOCKED
    qemu = next(c for c in report["checks"] if c["id"] == "qemu-riscv32")
    assert qemu["status"] == doctor.BLOCKED and qemu["fix"]


def test_unknown_profile_is_a_usage_error():
    with pytest.raises(SystemExit) as exc:
        doctor.main(["--profile", "nope"])
    assert exc.value.code == 2


def test_package_lists_have_no_duplicates(manifest):
    for manager in ("apt", "brew", "winget", "pip"):
        names = doctor.packages_for(manifest, manifest["default_profiles"], manager)
        assert names and len(names) == len(set(names))


@pytest.mark.parametrize("known, expected", [(True, "new"), (False, "old")])
def test_renamed_package_uses_the_name_this_release_has(monkeypatch, known, expected):
    doctor.available_name.cache_clear()
    monkeypatch.setattr(doctor.shutil, "which", lambda name: f"/usr/bin/{name}")
    monkeypatch.setattr(doctor.subprocess, "run",
                        lambda *args, **kwargs: subprocess.CompletedProcess(args, 0 if known else 100))
    try:
        assert doctor.package_names({"packages": {"apt": ["new|old", "same"]}}, "apt") == [expected, "same"]
    finally:
        doctor.available_name.cache_clear()


@pytest.mark.skipif(not shutil.which("bash") or not shutil.which("apt-get"), reason="needs an apt host")
def test_setup_dry_run_installs_exactly_the_manifest_packages(manifest):
    out = subprocess.run(["bash", str(REPO_ROOT / "tools/environment/setup.sh"), "--dry-run"],
                         capture_output=True, text=True, check=True).stdout
    line = next(l for l in out.splitlines() if re.search(r"apt-get install .*cmake", l))
    installed = line.split("--no-install-recommends ")[1].split()
    assert installed == doctor.packages_for(manifest, manifest["default_profiles"], "apt")
