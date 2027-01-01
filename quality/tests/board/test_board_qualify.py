"""Synthetic-fixture regression tests for the board qualification runner (BH-BSP-006A).

All fixtures in this file are synthetic test data. They do not prove that any
real board boots. Real emulator runs are recorded separately in the task report.
"""

from __future__ import annotations

import json
import os
import struct
import sys
import time
from pathlib import Path

import pytest
import yaml

from tools.board import qualify
from tools.board.catalogue import load_board_catalogue
from tools.nirmaan.commands import board as board_cmd

REPO_ROOT = Path(__file__).resolve().parents[3]
TARGET_NAME = "fixture_arm32_qual"
PRESET = "fixture-preset"


def _write_elf(path: Path, machine: int = 40, bits: int = 32) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    header = bytearray(64)
    header[0:4] = b"\x7fELF"
    header[4] = 1 if bits == 32 else 2
    header[5] = 1
    struct.pack_into("<H", header, 18, machine)
    if bits == 32:
        struct.pack_into("<I", header, 24, 0x40000000)
    else:
        struct.pack_into("<Q", header, 24, 0x40000000)
    path.write_bytes(bytes(header) + b"\x00" * 64)


def _board_manifest(board_id: str) -> dict:
    return {
        "board": board_id,
        "soc": "fixture_soc",
        "architecture": "armv7-a",
        "cpu": "cortex-a15",
        "fpu_abi": "hard",
        "memory": {
            "ram": {
                "origin": "0x40000000",
                "length": "64M",
                "executable": True,
                "writable": True,
                "type": "sram",
            }
        },
        "mmio": [
            {"name": "pl011_uart", "origin": "0x09000000", "length": "0x1000"},
        ],
        "runtime": {
            "kernel_stack": "32K",
            "application_stack": "16K",
            "heap": "1M",
            "mode": "full",
        },
        "protection": {"model": "MMU_LITE"},
        "boot": {
            "entry": "_start",
            "vector_location": "ram",
            "vector_alignment": 32,
        },
        "devices": {
            "console": "pl011",
            "timer": "arch_timer",
            "interrupt_controller": "gicv2",
            "uart_base": "0x09000000",
        },
    }


def _target_yaml(
    board_id: str,
    *,
    name: str = TARGET_NAME,
    arch: str = "arm32",
    backend: str = "qemu",
    protocol: str = "elf_direct",
    artifact_format: str = "elf",
    machine: str = "fixture-machine",
    extra_args: list | None = None,
) -> dict:
    return {
        "name": name,
        "kind": "qemu_target" if backend != "renode" else "renode_target",
        "arch": arch,
        "board": board_id,
        "device_profile": "rtos",
        "personality_profile": "native",
        "execution_profile": "rt",
        "userspace": {"runtime_model": "static"},
        "build": {"cmake_preset": PRESET},
        "kernel": {"canonical_artifacts": {"elf": "kernel/kernel.elf"}},
        "boot": {"protocol": protocol, "artifact_format": artifact_format},
        "package": {"transforms": []},
        "run": {
            "backend": backend,
            "machine": machine,
            "cpu": "cortex-a15",
            "memory": "64M",
            "nographic": True,
            "serial": ["stdio"],
            "boot_artifact": "kernel/kernel.elf",
            "extra_args": extra_args or [],
        },
    }


def _make_fixture(
    tmp_path: Path,
    *,
    elf_machine: int = 40,
    elf_bits: int = 32,
    target_overrides: dict | None = None,
    board_id: str = "fixture-board",
    create_artifact: bool = True,
) -> dict:
    """Create a labelled synthetic mini-repository under tmp_path."""
    board_dir = tmp_path / "platform" / "boards" / "fixture_board"
    board_dir.mkdir(parents=True)
    (board_dir / "board.yaml").write_text(
        yaml.safe_dump(_board_manifest(board_id), sort_keys=False),
        encoding="utf-8",
    )
    target_path = tmp_path / "delivery" / "targets" / "qemu" / f"{TARGET_NAME}.yaml"
    target_path.parent.mkdir(parents=True)
    target = _target_yaml(board_id)
    if target_overrides:
        for key, value in target_overrides.items():
            target[key] = value
    target_path.write_text(yaml.safe_dump(target, sort_keys=False), encoding="utf-8")

    artifact_path = tmp_path / "build" / PRESET / "kernel" / "kernel.elf"
    if create_artifact:
        _write_elf(artifact_path, machine=elf_machine, bits=elf_bits)
        # Keep the artifact newer than the target and manifest definitions.
        future = time.time() + 5
        os.utime(artifact_path, (future, future))
    return {
        "root": tmp_path,
        "board_id": board_id,
        "target_path": target_path,
        "artifact_path": artifact_path,
    }


def _install_fake_qemu(monkeypatch, guest_body: str, tmp_path: Path) -> None:
    guest = tmp_path / "fake_guest.py"
    guest.write_text(guest_body, encoding="utf-8")
    monkeypatch.setattr(
        qualify,
        "detect_simulator",
        lambda backend, arch, machine: qualify.ToolInfo(True, sys.executable, "fake-qemu 1.0", "synthetic fixture"),
    )
    monkeypatch.setattr(
        qualify,
        "build_qemu_command",
        lambda manifest, mode_override=None, display_override=None: [sys.executable, str(guest)],
    )
    monkeypatch.setattr(qualify, "collect_toolchains", lambda: {"clang": {"found": False, "path": None, "version": None}})


def _status(result: dict, check_id: str) -> str:
    return next(item["status"] for item in result["checks"] if item["id"] == check_id)


def test_successful_board_discovery():
    catalogue = load_board_catalogue(REPO_ROOT)
    ids = {entry.board_id for entry in qualify.discover_boards(catalogue)}
    assert {"mps3-an536", "qemu-virt-riscv32", "stm32f407_discovery"}.issubset(ids)
    rows = qualify._discovered_board_rows(catalogue)
    assert any(row["board_id"] == "qemu-virt-riscv32" for row in rows)
    assert all(row["board_id"] for row in rows)


def test_selects_headless_target_for_real_board():
    catalogue = load_board_catalogue(REPO_ROOT)
    entry = catalogue.get("mps3-an536")
    assert entry is not None
    selected = qualify.select_target_yaml(REPO_ROOT, entry, simulator="qemu")
    assert selected is not None
    assert selected.name.endswith("_headless.yaml")


def test_unsupported_board():
    catalogue = load_board_catalogue(REPO_ROOT)
    result = qualify.qualify_board(repo_root=REPO_ROOT, board_id="no_such_board", catalogue=catalogue)
    assert result["overall"] == "FAIL"
    assert _status(result, "manifest_validation") == "FAIL"
    assert "unknown board" in _status(result, "manifest_validation").lower() or "unsupported" in result["checks"][0]["detail"]
    assert all(item["status"] == "NOT_RUN" for item in result["checks"][1:])


def test_unknown_simulator(tmp_path):
    fixture = _make_fixture(tmp_path)
    target = json.loads(json.dumps(_target_yaml(fixture["board_id"])))
    target["run"]["backend"] = "magic-sim"
    fixture["target_path"].write_text(yaml.safe_dump(target, sort_keys=False), encoding="utf-8")
    future = time.time() + 5
    os.utime(fixture["artifact_path"], (future, future))

    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "BLOCKED"
    assert _status(result, "emulator_launch") == "BLOCKED"
    assert "unsupported simulator backend 'magic-sim'" in result["checks"][4]["detail"]
    assert _status(result, "kernel_boot") == "NOT_RUN"


def test_missing_artifact_is_blocked(tmp_path):
    fixture = _make_fixture(tmp_path, create_artifact=False)
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "BLOCKED"
    assert _status(result, "build_verification") == "BLOCKED"
    assert _status(result, "artifact_verification") == "BLOCKED"
    assert _status(result, "emulator_launch") == "BLOCKED"
    assert "build artifact not found" in result["checks"][2]["detail"]
    assert _status(result, "kernel_boot") == "NOT_RUN"


def test_stale_artifact_fails(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    old = time.time() - 100
    os.utime(fixture["artifact_path"], (old, old))
    _install_fake_qemu(monkeypatch, 'print("BOOT: kernel_main reached", flush=True)\n', tmp_path)

    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "build_verification") == "FAIL"
    assert "stale" in result["checks"][2]["detail"]
    assert _status(result, "emulator_launch") == "NOT_RUN"
    assert _status(result, "kernel_boot") == "NOT_RUN"


def test_incorrect_artifact_architecture(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path, elf_machine=243, elf_bits=32)
    _install_fake_qemu(monkeypatch, 'print("BOOT: kernel_main reached", flush=True)\n', tmp_path)

    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "artifact_verification") == "FAIL"
    assert "architecture mismatch" in result["checks"][3]["detail"]
    assert result["artifact"]["detected_architecture"] == "riscv32"
    assert _status(result, "emulator_launch") == "NOT_RUN"


def test_artifact_checksum_mismatch(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(monkeypatch, 'print("BOOT: kernel_main reached", flush=True)\n', tmp_path)
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        expected_sha256="0" * 64,
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "artifact_verification") == "FAIL"
    assert "SHA-256 mismatch" in result["checks"][3]["detail"]
    assert _status(result, "emulator_launch") == "NOT_RUN"


def test_missing_required_boot_marker(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(monkeypatch, 'print("hello console but no boot marker", flush=True)\n', tmp_path)
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "emulator_launch") == "PASS"
    assert _status(result, "console_readiness") == "PASS"
    assert _status(result, "kernel_boot") == "FAIL"
    assert "BOOT: kernel_main reached" in result["checks"][5]["detail"]


def test_emulator_timeout(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(
        monkeypatch,
        'import time\nprint("starting", flush=True)\ntime.sleep(10)\n',
        tmp_path,
    )
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=0.3,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "emulator_launch") == "PASS"
    assert _status(result, "kernel_boot") == "FAIL"
    assert "timeout" in result["checks"][5]["detail"].lower()


def test_unexpected_emulator_exit(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(
        monkeypatch,
        'import sys\nprint("partial output", flush=True)\nsys.exit(7)\n',
        tmp_path,
    )
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "FAIL"
    assert _status(result, "emulator_launch") == "FAIL"
    assert "code 7" in result["checks"][4]["detail"]
    assert _status(result, "kernel_boot") == "FAIL"


def test_successful_partial_qualification(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(
        monkeypatch,
        'print("BOOT: kernel_main reached", flush=True)\n',
        tmp_path,
    )
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert result["overall"] == "PASS"
    assert result["partial"] is True
    assert result["hardware_qualified"] is False
    assert _status(result, "manifest_validation") == "PASS"
    assert _status(result, "target_composition") == "PASS"
    assert _status(result, "build_verification") == "PASS"
    assert _status(result, "artifact_verification") == "PASS"
    assert _status(result, "emulator_launch") == "PASS"
    assert _status(result, "kernel_boot") == "PASS"
    assert _status(result, "console_readiness") == "PASS"
    # No timer, interrupt or device markers are claimed without evidence.
    assert _status(result, "timer_evidence") == "NOT_RUN"
    assert _status(result, "interrupt_evidence") == "NOT_RUN"
    assert _status(result, "device_runtime_evidence") == "NOT_RUN"
    log_file = fixture["root"] / result["console_log"]
    assert log_file.is_file()
    assert "BOOT: kernel_main reached" in log_file.read_text(encoding="utf-8")


def test_contract_marker_classes_are_verified_separately(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    contract = tmp_path / "fixture-contract.yaml"
    contract.write_text(
        yaml.safe_dump({
            "targets": {
                TARGET_NAME: {
                    "required": [
                        "BOOT: kernel_main reached",
                        "RT_TIMER: ACTIVE",
                        "RT_IRQ: ACTIVE",
                        "DEVICE: READY",
                    ],
                    "forbidden": ["PANIC", "BOOT_FAIL:"],
                    "timeout_seconds": 2,
                }
            }
        }),
        encoding="utf-8",
    )
    _install_fake_qemu(
        monkeypatch,
        'print("BOOT: kernel_main reached", flush=True)\n',
        tmp_path,
    )
    result = qualify.qualify_board(
        repo_root=fixture["root"],
        board_id=fixture["board_id"],
        target_yaml=fixture["target_path"],
        contract_path=contract,
        timeout=2,
        log_dir=tmp_path / "logs",
    )
    assert _status(result, "kernel_boot") == "PASS"
    assert _status(result, "timer_evidence") == "FAIL"
    assert _status(result, "interrupt_evidence") == "FAIL"
    assert _status(result, "device_runtime_evidence") == "FAIL"
    assert result["overall"] == "FAIL"


def test_deterministic_json_report(tmp_path, monkeypatch):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(
        monkeypatch,
        'print("BOOT: kernel_main reached", flush=True)\n',
        tmp_path,
    )
    kwargs = {
        "repo_root": fixture["root"],
        "board_id": fixture["board_id"],
        "target_yaml": fixture["target_path"],
        "timeout": 2,
        "log_dir": tmp_path / "logs",
    }
    first = qualify.qualify_board(**kwargs)
    second = qualify.qualify_board(**kwargs)
    assert json.dumps(first, sort_keys=True) == json.dumps(second, sort_keys=True)
    report = qualify.build_report(
        fixture["root"],
        load_board_catalogue(fixture["root"]),
        [first],
        filters={"fixture": "synthetic"},
    )
    assert report["scope"] == "emulator"
    assert report["hardware_qualified"] is False
    assert report["hardware_qualification"] == "NOT_RUN"
    assert report["schema_version"]
    assert json.dumps(report, sort_keys=True) == json.dumps(
        qualify.build_report(
            fixture["root"],
            load_board_catalogue(fixture["root"]),
            [second],
            filters={"fixture": "synthetic"},
        ),
        sort_keys=True,
    )


def test_failure_propagates_to_overall_and_exit_code(tmp_path, monkeypatch, capsys):
    fixture = _make_fixture(tmp_path)
    _install_fake_qemu(
        monkeypatch,
        'import sys\nprint("partial output", flush=True)\nsys.exit(3)\n',
        tmp_path,
    )
    args = type("Args", (), {
        "board": [fixture["board_id"]],
        "target_yaml": None,
        "all": False,
        "arch": None,
        "simulator": "qemu",
        "timeout": 2,
        "artifact": str(fixture["artifact_path"]),
        "expected_sha256": None,
        "contract_path": None,
        "log_dir": str(tmp_path / "logs"),
        "report": None,
        "format": "json",
    })()
    catalogue = load_board_catalogue(fixture["root"])
    rc = qualify.run_qualification(args, catalogue, repo_root=fixture["root"])
    assert rc == 1
    payload = json.loads(capsys.readouterr().out)
    result = payload["results"][0]
    assert result["overall"] == "FAIL"
    assert _status(result, "emulator_launch") == "FAIL"
    assert payload["summary"]["fail"] == 1


def test_nirmaan_board_qualify_cli_dispatch(tmp_path, capsys):
    fixture = _make_fixture(tmp_path, create_artifact=False)
    report = tmp_path / "report.json"
    rc = board_cmd.run([
        "qualify",
        "--target-yaml", str(fixture["target_path"]),
        "--report", str(report),
        "--format", "json",
    ])
    assert rc == 2
    payload = json.loads(capsys.readouterr().out)
    assert payload["results"][0]["overall"] == "BLOCKED"
    assert report.is_file()
    assert json.loads(report.read_text(encoding="utf-8")) == payload
