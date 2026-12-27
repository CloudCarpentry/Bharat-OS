"""The tools choose a QEMU that has the board of the target."""

import sys

import pytest

from tools.environment import doctor
from tools.run import emulator, runner_qemu

pytestmark = pytest.mark.skipif(sys.platform == "win32", reason="uses POSIX shell scripts")


@pytest.fixture
def install(tmp_path, monkeypatch):
    monkeypatch.setenv("PATH", str(tmp_path / "system"))
    monkeypatch.setenv("BHARAT_QEMU_DIR", str(tmp_path / "own"))

    def add(place, *boards):
        directory = tmp_path / ("system" if place == "system" else "own/bin")
        directory.mkdir(parents=True, exist_ok=True)
        path = directory / "qemu-system-arm"
        lines = "\n".join(f"{board}   a board" for board in boards)
        path.write_text(f"#!/bin/sh\n/bin/cat <<'END'\nSupported machines are:\n{lines}\nEND\n")
        path.chmod(0o755)
        emulator.machines.cache_clear()
        return str(path)

    yield add
    emulator.machines.cache_clear()


def test_the_one_on_path_goes_first(install):
    system, _ = install("system", "virt", "mps3-an536"), install("own", "virt", "mps3-an536")
    assert emulator.find_emulator("qemu-system-arm", "virt,gic-version=3") == system
    assert emulator.find_emulator("qemu-system-arm", "mps3-an536") == system
    assert emulator.find_emulator("qemu-system-arm", None) == system


def test_the_own_one_only_runs_boards_that_the_other_does_not_have(install):
    system, own = install("system", "virt", "mps3-an524"), install("own", "virt", "mps3-an536")
    assert emulator.find_emulator("qemu-system-arm", "virt") == system
    assert emulator.find_emulator("qemu-system-arm", "mps3-an536") == own
    assert emulator.find_emulator("qemu-system-arm", "mps3-an5") is None

    command = runner_qemu.build_qemu_command({"arch": "arm32", "run_config": {"machine": "mps3-an536"}})
    assert command[0] == own
    command = runner_qemu.build_qemu_command({"arch": "arm32", "run_config": {"machine": "virt"}})
    assert command[0] == "qemu-system-arm"


def test_without_any_qemu(install):
    assert emulator.find_emulator("qemu-system-arm", "virt") is None
    assert emulator.candidates("qemu-system-arm") == []


def test_the_doctor_says_how_to_get_the_board(install):
    tool = next(t for t in doctor.load_manifest()["tools"] if t["id"] == "qemu-arm32-mpu")
    install("system", "virt")
    status, detail = doctor.probe_qemu_machine(tool)
    assert status == doctor.BLOCKED and "mps3-an536" in detail
    assert "build_qemu_arm.sh" in doctor.install_hint(tool, "apt")
    own = install("own", "mps3-an536")
    assert doctor.probe_qemu_machine(tool) == (doctor.PASS, f"mps3-an536 ({own})")
