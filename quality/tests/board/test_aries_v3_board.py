"""Qualification and negative tests for the C-DAC ARIES v3.0 / THEJAS32 board manifest."""

from __future__ import annotations

import copy
from pathlib import Path

import yaml

from tools.board.linker_generator import generate_linker_script
from tools.board.manifest import load_board_manifest
from tools.board.validate import BoardValidator

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent


def test_aries_v3_manifest_and_linker(tmp_path: Path):
    manifest = load_board_manifest("aries_v3", repo_root=REPO_ROOT)
    assert manifest.soc == "thejas32"
    assert manifest.cpu == "vega-et1031"
    assert manifest.isa == "rv32im_zicsr"
    assert manifest.protection.model == "NONE"
    assert manifest.boot.execution_model == "sram_resident"

    validator = BoardValidator(manifest)
    assert validator.validate_all() is True

    ld_out = tmp_path / "aries_v3.ld"
    generate_linker_script(manifest, ld_out, repo_root=REPO_ROOT)
    ld_text = ld_out.read_text(encoding="utf-8")
    assert "ORIGIN = 0x00200000, LENGTH = 250K" in ld_text
    assert "__bootrom_reserved_start = 0x0023E800;" in ld_text
    assert "ERROR: Bharat-OS image collides with reserved region bootrom_reserved" in ld_text


def test_aries_v3_rejects_bootrom_overlap(tmp_path: Path):
    src = yaml.safe_load((REPO_ROOT / "platform/boards/aries_v3/board.yaml").read_text(encoding="utf-8"))
    bad = copy.deepcopy(src)
    # Expand usable sram into bootrom_reserved
    bad["memory"]["sram"]["length"] = "256K"
    bad_path = tmp_path / "board.yaml"
    bad_path.write_text(yaml.safe_dump(bad), encoding="utf-8")

    manifest = load_board_manifest(bad_path, repo_root=REPO_ROOT)
    validator = BoardValidator(manifest)
    assert validator.validate_all() is False
    assert any(name == "Flash layout validated" and passed is False for name, passed, _ in validator.results)


def test_aries_v3_rejects_mmio_overlap(tmp_path: Path):
    src = yaml.safe_load((REPO_ROOT / "platform/boards/aries_v3/board.yaml").read_text(encoding="utf-8"))
    bad = copy.deepcopy(src)
    bad["mmio"].append({"name": "bad_mmio", "origin": "0x00210000", "length": "0x100"})
    bad_path = tmp_path / "board.yaml"
    bad_path.write_text(yaml.safe_dump(bad), encoding="utf-8")

    manifest = load_board_manifest(bad_path, repo_root=REPO_ROOT)
    validator = BoardValidator(manifest)
    assert validator.validate_all() is False
    assert any(name == "No MMIO overlap" and passed is False for name, passed, _ in validator.results)
