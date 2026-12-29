"""Tests for board-pack compatibility checking and Nirmaan pack CLI (BH-DEL-001)."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from tools.nirmaan.commands import pack as pack_cmd
from tools.pack_resolver.compat import list_packs, validate_pack_for_board
from tools.pack_resolver.resolver import BLOCKED, REFUSED, RESOLVED

REPO_ROOT = Path(__file__).resolve().parents[3]


def test_industrial_monitor_resolves_on_qemu_virt_arm64():
    report = validate_pack_for_board("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert report["result"] == RESOLVED
    assert report["production_ready"] is True
    assert report["board"] == "qemu-virt-arm64"
    assert report["refused_because"] == []
    assert report["blocked_because"] == []
    assert report["compatibility_checks"]["architecture"]["status"] == "PASS"
    assert report["compatibility_checks"]["memory_model"]["status"] == "PASS"
    assert report["compatibility_checks"]["ram_budget"]["status"] == "PASS"


def test_automotive_gateway_blocked_with_actionable_missing_items():
    report = validate_pack_for_board("automotive/gateway", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert report["result"] == BLOCKED
    assert report["production_ready"] is False
    assert report["refused_because"] == []
    blockers = "\n".join(report["blocked_because"])
    assert "can_manager" in blockers
    assert "trusted_boot" in blockers
    assert "uds" in blockers


def test_insufficient_ram_and_wrong_arch_and_memory_refused_on_stm32():
    report = validate_pack_for_board(
        "industrial/monitor", board_id="stm32f407_discovery", repo_root=REPO_ROOT
    )
    assert report["result"] == REFUSED
    assert report["production_ready"] is False
    reasons = "\n".join(report["refused_because"])
    assert "128 KiB RAM" in reasons
    assert "MPU_ONLY" in reasons
    assert "arm32" in reasons
    assert report["compatibility_checks"]["architecture"]["status"] == "FAIL"
    assert report["compatibility_checks"]["memory_model"]["status"] == "FAIL"
    assert report["compatibility_checks"]["ram_budget"]["status"] == "FAIL"


def test_insufficient_ram_refused_on_hifive1():
    report = validate_pack_for_board(
        "industrial/monitor", board_id="hifive1_rev_b", repo_root=REPO_ROOT
    )
    assert report["result"] == REFUSED
    reasons = "\n".join(report["refused_because"])
    assert "16 KiB RAM" in reasons
    assert "PMP_ONLY" in reasons


def test_x86_64_pack_compatibility_on_qemu_virt_x86_64():
    # x86_64 smartphone pack evaluated on qemu-virt-x86_64 passes board checks
    # and honestly blocks only on missing runtime boot evidence
    report = validate_pack_for_board(
        "mobile/smartphone_x86_64", board_id="qemu-virt-x86_64", repo_root=REPO_ROOT
    )
    assert report["board"] == "qemu-virt-x86_64"
    assert report["architecture"] == "x86_64"
    assert report["result"] == BLOCKED
    assert report["compatibility_checks"]["architecture"]["status"] == "PASS"
    assert report["compatibility_checks"]["memory_model"]["status"] == "PASS"
    assert report["compatibility_checks"]["ram_budget"]["status"] == "PASS"

    # Cross-architecture refusal: arm64 pack rejected on x86_64 board
    mismatch = validate_pack_for_board(
        "industrial/monitor", board_id="qemu-virt-x86_64", repo_root=REPO_ROOT
    )
    assert mismatch["result"] == REFUSED
    assert mismatch["compatibility_checks"]["architecture"]["status"] == "FAIL"


def test_unsupported_memory_model_override_and_unknown_board_refused():
    bad_mem = validate_pack_for_board(
        "industrial/monitor",
        board_id="qemu-virt-arm64",
        memory_override="MPU_ONLY",
        repo_root=REPO_ROOT,
    )
    assert bad_mem["result"] == REFUSED
    assert bad_mem["compatibility_checks"]["memory_model"]["status"] == "FAIL"

    unknown_board = validate_pack_for_board(
        "industrial/monitor", board_id="nonexistent-board-99", repo_root=REPO_ROOT
    )
    assert unknown_board["result"] == REFUSED
    assert any("unknown board" in r for r in unknown_board["refused_because"])


def test_missing_hardware_refused_on_minimal_board():
    # automotive/gateway requires 'network'; mps3-an536 only has serial/timer/interrupt_controller
    report = validate_pack_for_board(
        "automotive/gateway", board_id="mps3-an536", repo_root=REPO_ROOT
    )
    assert report["result"] == REFUSED
    assert report["compatibility_checks"]["hardware_capabilities"]["status"] == "FAIL"
    assert any("network" in r for r in report["refused_because"])
    assert report["compatibility_checks"]["cpu_count"]["status"] == "FAIL"


def test_compatibility_result_is_deterministic():
    first = validate_pack_for_board("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    second = validate_pack_for_board("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert first == second
    assert first["result_sha256"] == second["result_sha256"]


def test_nirmaan_pack_cli_list_info_validate(capsys):
    rc = pack_cmd.run(["list", "--format", "json"])
    assert rc == 0
    listed = json.loads(capsys.readouterr().out)
    assert listed["count"] >= 8
    pack_ids = {p["pack"] for p in listed["packs"]}
    assert "industrial/monitor" in pack_ids
    assert "automotive/gateway" in pack_ids

    rc = pack_cmd.run(["info", "industrial/monitor", "--format", "json"])
    assert rc == 0
    info = json.loads(capsys.readouterr().out)
    assert info["result"] == RESOLVED

    rc = pack_cmd.run(["validate", "industrial/monitor", "--board", "qemu-virt-arm64", "--format", "json"])
    assert rc == 0
    val_ok = json.loads(capsys.readouterr().out)
    assert val_ok["result"] == RESOLVED

    rc = pack_cmd.run(["validate", "automotive/gateway", "--board", "qemu-virt-arm64"])
    assert rc == 3
    out_blocked = capsys.readouterr().out
    assert "BLOCKED" in out_blocked
    assert "No production-ready image generated." in out_blocked

    rc = pack_cmd.run(["validate", "industrial/monitor", "--board", "stm32f407_discovery"])
    assert rc == 1
    out_refused = capsys.readouterr().out
    assert "REFUSED" in out_refused
