"""Tests for the Bharat-OS Unified Board Catalogue and Nirmaan board CLI (BH-HWP-001D)."""

from __future__ import annotations

import json
import shutil
from pathlib import Path

import pytest

from tools.board.catalogue import (
    QUAL_EMULATOR_VERIFIED,
    QUAL_HARDWARE_VERIFIED,
    QUAL_MANIFEST_VALIDATED,
    QUAL_PLANNED,
    DuplicateBoardError,
    load_board_catalogue,
)
from tools.nirmaan.commands import board as board_cmd

REPO_ROOT = Path(__file__).resolve().parents[3]


def test_catalogue_discovers_all_canonical_architectures():
    catalogue = load_board_catalogue(REPO_ROOT)
    ids = {entry.board_id for entry in catalogue.list_boards()}

    # All required canonical QEMU and embedded boards are dynamically discovered
    for expected in (
        "qemu-virt-x86_64",
        "qemu-virt-arm64",
        "virt",
        "qemu-virt-arm32",
        "qemu-virt-riscv32",
        "mps3-an536",
        "stm32f407_discovery",
        "hifive1_rev_b",
    ):
        assert expected in ids, f"Missing expected board {expected}"


def test_catalogue_alias_resolution_and_x86_64_metadata():
    catalogue = load_board_catalogue(REPO_ROOT)

    assert catalogue.resolve_id("qemu_virt_arm32") == "qemu-virt-arm32"
    assert catalogue.resolve_id("rv32_virt") == "qemu-virt-riscv32"
    assert catalogue.resolve_id("stm32f4_discovery") == "stm32f407_discovery"
    assert catalogue.get("nonexistent_board") is None

    x86 = catalogue.get("qemu-virt-x86_64")
    assert x86 is not None
    assert "x86_64" in x86.architectures
    assert "MMU_FULL" in x86.supported_memory_models
    assert "MMU_LITE" in x86.supported_memory_models
    assert x86.qualification_status == QUAL_EMULATOR_VERIFIED
    assert x86.simulated is True
    assert "qemu" in x86.supported_simulators
    assert len(x86.target_configs) >= 1


def test_catalogue_never_falsely_claims_hardware_verified():
    catalogue = load_board_catalogue(REPO_ROOT)
    for entry in catalogue.list_boards():
        assert entry.qualification_status != QUAL_HARDWARE_VERIFIED

    stm32 = catalogue.get("stm32f407_discovery")
    assert stm32 is not None
    assert stm32.simulated is False
    assert stm32.qualification_status == QUAL_MANIFEST_VALIDATED
    assert stm32.ram_kib == 128
    assert stm32.flash_kib == 1024
    assert stm32.supported_memory_models == ["MPU_ONLY"]

    hifive = catalogue.get("hifive1_rev_b")
    assert hifive is not None
    assert hifive.simulated is False
    assert hifive.qualification_status == QUAL_MANIFEST_VALIDATED
    assert hifive.ram_kib == 16
    assert hifive.supported_memory_models == ["PMP_ONLY"]


def test_catalogue_filtering():
    catalogue = load_board_catalogue(REPO_ROOT)

    arm64_boards = catalogue.list_boards(arch="arm64")
    assert any(b.board_id == "qemu-virt-arm64" for b in arm64_boards)
    assert all("arm64" in b.architectures for b in arm64_boards)

    mpu_boards = catalogue.list_boards(memory_model="MPU_ONLY")
    assert {"mps3-an536", "stm32f407_discovery"}.issubset({b.board_id for b in mpu_boards})

    manifest_only = catalogue.list_boards(status=QUAL_MANIFEST_VALIDATED)
    assert {"aries_v3", "stm32f407_discovery", "hifive1_rev_b"}.issubset({b.board_id for b in manifest_only})


def test_duplicate_board_identifier_rejected(tmp_path: Path):
    # Clone minimal repo layout with two directories declaring the same board ID
    (tmp_path / "platform" / "boards" / "board_a").mkdir(parents=True)
    (tmp_path / "platform" / "boards" / "board_b").mkdir(parents=True)
    (tmp_path / "tools" / "schemas").mkdir(parents=True)
    shutil.copy(REPO_ROOT / "tools/schemas/board.schema.yaml", tmp_path / "tools/schemas/board.schema.yaml")
    src = REPO_ROOT / "platform/boards/stm32f407_discovery/board.yaml"
    shutil.copy(src, tmp_path / "platform/boards/board_a/board.yaml")
    shutil.copy(src, tmp_path / "platform/boards/board_b/board.yaml")

    with pytest.raises(DuplicateBoardError, match="stm32f407_discovery"):
        load_board_catalogue(tmp_path)


def test_nirmaan_board_cli_json_and_validate(capsys):
    rc = board_cmd.run(["list", "--arch", "arm64", "--format", "json"])
    assert rc == 0
    data = json.loads(capsys.readouterr().out)
    assert data["count"] >= 1
    assert any(b["board_id"] == "qemu-virt-arm64" for b in data["boards"])

    rc = board_cmd.run(["info", "qemu-virt-x86_64", "--format", "json"])
    assert rc == 0
    info = json.loads(capsys.readouterr().out)
    assert info["board_id"] == "qemu-virt-x86_64"
    assert info["qualification_status"] == QUAL_EMULATOR_VERIFIED

    rc = board_cmd.run(["validate", "stm32f407_discovery", "--format", "json"])
    assert rc == 0
    val = json.loads(capsys.readouterr().out)
    assert val["passed"] is True

    rc = board_cmd.run(["validate", "qemu-virt-arm64", "--format", "json"])
    assert rc == 0
    val_arm64 = json.loads(capsys.readouterr().out)
    assert val_arm64["passed"] is True

    rc = board_cmd.run(["validate", "unknown_board_xyz"])
    assert rc == 1
