"""Positive and negative tests for the BH-DEL-003A dry-run image layout planner.

All board layouts and artifacts used here are synthetic test fixtures. They do
not qualify real hardware, produce a real image or prove a boot.
"""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

import pytest
import yaml

from tools.board.manifest import load_board_manifest
from tools.image.layout import (
    ImageLayoutError,
    UINT64_MAX,
    load_product_manifest_artifacts,
    main,
    plan_from_inputs,
)
from tools.nirmaan.commands import image as image_cmd

REPO_ROOT = Path(__file__).resolve().parents[3]
FIXTURE_DIR = REPO_ROOT / "quality" / "tests" / "fixtures" / "image_layout"
BOARD_FIXTURE = FIXTURE_DIR / "synthetic_board.yaml"
ARTIFACTS_FIXTURE = FIXTURE_DIR / "synthetic_artifacts.json"
KERNEL_FIXTURE = FIXTURE_DIR / "artifacts" / "synthetic_kernel.dat"
INIT_FIXTURE = FIXTURE_DIR / "artifacts" / "synthetic_init_module.dat"


def _sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _write_board(tmp_path: Path, mutate=None) -> Path:
    data = yaml.safe_load(BOARD_FIXTURE.read_text(encoding="utf-8"))
    if mutate is not None:
        mutate(data)
    path = tmp_path / "board.yaml"
    path.write_text(yaml.safe_dump(data, sort_keys=False), encoding="utf-8")
    return path


def _write_artifacts(tmp_path: Path, mutate=None, name: str = "artifacts.json") -> Path:
    data = json.loads(ARTIFACTS_FIXTURE.read_text(encoding="utf-8"))
    data["artifacts"] = [dict(item) for item in data["artifacts"]]
    if mutate is not None:
        mutate(data)
    path = tmp_path / name
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    return path


def _raw_plan(board_fixture: Path = BOARD_FIXTURE, artifacts_file: Path = ARTIFACTS_FIXTURE):
    return plan_from_inputs(
        layout_type="raw",
        board_manifest=board_fixture,
        artifacts_file=artifacts_file,
        repo_root=REPO_ROOT,
    )


# ---------------------------------------------------------------------------
# Positive tests
# ---------------------------------------------------------------------------


def test_board_fixture_declares_raw_and_sd_card_layouts():
    manifest = load_board_manifest(BOARD_FIXTURE, repo_root=REPO_ROOT)
    assert manifest.board == "synthetic_del003a_board"
    assert set(manifest.image_layouts) == {"raw", "sd_card"}

    raw = manifest.image_layouts["raw"]
    assert raw.memory_region == "flash"
    assert raw.alignment == 512
    assert [region.name for region in raw.regions] == ["boot", "init_module"]
    assert raw.regions[0].offset == 0
    assert raw.regions[0].size == 2 * 1024 * 1024
    assert raw.regions[0].alignment == 4096

    sd_card = manifest.image_layouts["sd_card"]
    assert sd_card.size == 64 * 1024 * 1024
    assert sd_card.regions[0].offset == 0x00100000
    assert sd_card.regions[1].offset == 0x01100000


def test_fixtures_are_clearly_labelled_synthetic():
    for path in (BOARD_FIXTURE, KERNEL_FIXTURE, INIT_FIXTURE, FIXTURE_DIR / "README.md"):
        assert "SYNTHETIC" in path.read_text(encoding="utf-8").upper()
    data = json.loads(ARTIFACTS_FIXTURE.read_text(encoding="utf-8"))
    assert data["synthetic"] is True
    assert "SYNTHETIC" in data["note"].upper()


def test_raw_plan_is_deterministic_and_contains_required_fields():
    first = _raw_plan()
    second = _raw_plan()
    assert first == second
    assert first["plan_sha256"] == second["plan_sha256"]

    assert first["status"] == "PASS"
    assert first["layout"] == "raw"
    assert first["qualification"] == "DRY_RUN_ONLY"
    assert first["image_generated"] is False
    assert first["flashing"] == "NOT_PERFORMED"
    assert first["hardware_boot"] == "NOT_TESTED"
    assert first["storage"]["kind"] == "memory_region"
    assert first["storage"]["memory_region"] == "flash"
    assert first["storage"]["size_bytes"] == 4 * 1024 * 1024

    placements = first["placements"]
    assert [item["name"] for item in placements] == ["boot", "init_module"]
    assert placements[0]["artifact"] == "kernel_bin"
    assert placements[0]["offset"] == 0
    assert placements[0]["offset_hex"] == "0x0"
    assert placements[0]["length"] == KERNEL_FIXTURE.stat().st_size
    assert placements[0]["alignment"] == 4096
    assert placements[0]["sha256"] == _sha256(KERNEL_FIXTURE)
    assert placements[1]["artifact"] == "init_module"
    assert placements[1]["offset"] == 0x00200000
    assert placements[1]["length"] == INIT_FIXTURE.stat().st_size
    assert placements[1]["sha256"] == _sha256(INIT_FIXTURE)

    expected_required = ((0x00200000 + INIT_FIXTURE.stat().st_size + 511) // 512) * 512
    assert first["required_image_size_bytes"] == expected_required
    assert first["violations"] == []
    assert first["artifacts_not_used"] == []


def test_sd_card_plan_uses_declared_offsets_and_storage_bound():
    plan = plan_from_inputs(
        layout_type="sd_card",
        board_manifest=BOARD_FIXTURE,
        artifacts_file=ARTIFACTS_FIXTURE,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "PASS"
    assert plan["layout"] == "sd_card"
    assert plan["storage"]["kind"] == "explicit_size"
    assert plan["storage"]["size_bytes"] == 64 * 1024 * 1024
    assert [item["offset"] for item in plan["placements"]] == [0x00100000, 0x01100000]
    expected_required = ((0x01100000 + INIT_FIXTURE.stat().st_size + 511) // 512) * 512
    assert plan["required_image_size_bytes"] == expected_required
    assert plan["required_image_size_bytes"] <= 64 * 1024 * 1024


def test_product_manifest_artifacts_are_reused(tmp_path: Path):
    product_manifest = tmp_path / "product-manifest.json"
    product_manifest.write_text(json.dumps({
        "schema_version": 1,
        "product": {
            "name": "Synthetic product",
            "pack": "industrial/monitor",
            "board": "synthetic_del003a_board",
            "architecture": "arm32",
            "memory_model": "MPU_ONLY",
            "target_yaml": "delivery/targets/renode/stm32f4_discovery.yaml",
        },
        "provenance": {"commit": "0" * 40},
        "product_identity_sha256": "1" * 64,
        "artifacts": [
            {
                "kind": "kernel_bin",
                "path": KERNEL_FIXTURE.relative_to(REPO_ROOT).as_posix(),
                "size_bytes": KERNEL_FIXTURE.stat().st_size,
                "sha256": _sha256(KERNEL_FIXTURE),
            },
            {
                "kind": "init_module",
                "path": INIT_FIXTURE.relative_to(REPO_ROOT).as_posix(),
                "size_bytes": INIT_FIXTURE.stat().st_size,
                "sha256": _sha256(INIT_FIXTURE),
            },
        ],
    }), encoding="utf-8")

    artifacts, product = load_product_manifest_artifacts(product_manifest, repo_root=REPO_ROOT)
    assert set(artifacts) == {"kernel_bin", "init_module"}
    assert product["pack"] == "industrial/monitor"
    assert product["source_revision"] == "0" * 40

    plan = plan_from_inputs(
        layout_type="raw",
        board_manifest=BOARD_FIXTURE,
        product_manifest=product_manifest,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "PASS"
    assert plan["product"]["board"] == "synthetic_del003a_board"
    assert plan["placements"][0]["source"].startswith("product_manifest:")
    assert plan["placements"][0]["sha256"] == _sha256(KERNEL_FIXTURE)


def test_product_manifest_board_mismatch_is_rejected(tmp_path: Path):
    product_manifest = tmp_path / "product-manifest.json"
    product_manifest.write_text(json.dumps({
        "schema_version": 1,
        "product": {"name": "Wrong board", "pack": "industrial/monitor", "board": "other_board"},
        "artifacts": [
            {"kind": "kernel_bin", "path": KERNEL_FIXTURE.relative_to(REPO_ROOT).as_posix()},
            {"kind": "init_module", "path": INIT_FIXTURE.relative_to(REPO_ROOT).as_posix()},
        ],
    }), encoding="utf-8")
    plan = plan_from_inputs(
        layout_type="raw",
        board_manifest=BOARD_FIXTURE,
        product_manifest=product_manifest,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "FAIL"
    assert any("does not match board" in item for item in plan["violations"])


def test_cli_json_text_and_output_file(tmp_path: Path, capsys):
    output = tmp_path / "image-plan.json"
    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "raw",
        "--artifacts-file", str(ARTIFACTS_FIXTURE),
        "--format", "json",
        "--output", str(output),
    ])
    assert rc == 0
    stdout_plan = json.loads(capsys.readouterr().out)
    file_plan = json.loads(output.read_text(encoding="utf-8"))
    assert stdout_plan == file_plan
    assert file_plan["status"] == "PASS"
    assert not list(tmp_path.glob("*.img"))

    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "sd_card",
        "--artifacts-file", str(ARTIFACTS_FIXTURE),
        "--format", "text",
    ])
    assert rc == 0
    text = capsys.readouterr().out
    assert "DRY-RUN ONLY" in text
    assert "Required image size:" in text
    assert "0x1100000" in text
    assert _sha256(KERNEL_FIXTURE) in text
    assert "no (dry-run only)" in text


def test_nirmaan_image_plan_cli(tmp_path: Path, capsys):
    assert image_cmd.run([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "sd_card",
        "--artifacts-file", str(ARTIFACTS_FIXTURE),
        "--format", "json",
    ]) == 0
    payload = json.loads(capsys.readouterr().out)
    assert payload["status"] == "PASS"
    assert payload["qualification"] == "DRY_RUN_ONLY"


def test_direct_artifacts_and_expected_hash(tmp_path: Path, capsys):
    expected = _sha256(KERNEL_FIXTURE)
    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "raw",
        "--artifact", f"kernel_bin={KERNEL_FIXTURE}",
        "--artifact", f"init_module={INIT_FIXTURE}",
        "--artifact-sha256", f"kernel_bin={expected}",
        "--format", "json",
    ])
    assert rc == 0
    plan = json.loads(capsys.readouterr().out)
    assert plan["status"] == "PASS"
    assert plan["placements"][0]["source"] == "cli"

    # A wrong expected hash is a stale-hash failure with exit code 1.
    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "raw",
        "--artifact", f"kernel_bin={KERNEL_FIXTURE}",
        "--artifact", f"init_module={INIT_FIXTURE}",
        "--artifact-sha256", f"kernel_bin={'0' * 64}",
        "--format", "json",
    ])
    assert rc == 1
    plan = json.loads(capsys.readouterr().out)
    assert plan["status"] == "FAIL"
    assert any("stale artifact hash" in item for item in plan["violations"])


def test_dry_run_has_no_image_or_disk_side_effects():
    before = sorted(path.name for path in FIXTURE_DIR.rglob("*"))
    plan = _raw_plan()
    after = sorted(path.name for path in FIXTURE_DIR.rglob("*"))
    assert before == after
    assert plan["image_generated"] is False
    assert plan["flashing"] == "NOT_PERFORMED"


# ---------------------------------------------------------------------------
# Negative tests
# ---------------------------------------------------------------------------


def test_overlapping_regions_are_rejected(tmp_path: Path):
    def mutate(data):
        data["image_layouts"]["raw"]["regions"][1]["offset"] = "0x100000"

    plan = _raw_plan(board_fixture=_write_board(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("overlap" in item for item in plan["violations"])


def test_missing_artifact_is_rejected(tmp_path: Path):
    def mutate(data):
        data["artifacts"] = [item for item in data["artifacts"] if item["name"] != "init_module"]

    plan = _raw_plan(artifacts_file=_write_artifacts(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("missing artifact 'init_module'" in item for item in plan["violations"])


def test_missing_artifact_file_is_rejected(tmp_path: Path):
    def mutate(data):
        data["artifacts"][0]["path"] = "quality/tests/fixtures/image_layout/artifacts/does_not_exist.bin"

    plan = _raw_plan(artifacts_file=_write_artifacts(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("file not found" in item for item in plan["violations"])


def test_stale_hash_and_size_are_rejected(tmp_path: Path):
    def mutate(data):
        data["artifacts"][0]["sha256"] = "0" * 64
        data["artifacts"][0]["size_bytes"] = 999999

    plan = _raw_plan(artifacts_file=_write_artifacts(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("stale artifact hash" in item for item in plan["violations"])
    assert any("stale artifact size" in item for item in plan["violations"])


def test_invalid_alignment_and_misaligned_offset_are_rejected(tmp_path: Path):
    def bad_power(data):
        data["image_layouts"]["raw"]["regions"][0]["alignment"] = 3

    plan = _raw_plan(board_fixture=_write_board(tmp_path, bad_power))
    assert plan["status"] == "FAIL"
    assert any("not a positive power of two" in item for item in plan["violations"])

    def misaligned(data):
        data["image_layouts"]["raw"]["regions"][0]["offset"] = "0x100001"

    plan = _raw_plan(board_fixture=_write_board(tmp_path, misaligned))
    assert plan["status"] == "FAIL"
    assert any("is not aligned to 4096" in item for item in plan["violations"])


def test_arithmetic_overflow_is_rejected(tmp_path: Path):
    def mutate(data):
        data["image_layouts"]["sd_card"]["regions"][0]["offset"] = UINT64_MAX - 15
        data["image_layouts"]["sd_card"]["regions"][0]["size"] = 0x100

    plan = plan_from_inputs(
        layout_type="sd_card",
        board_manifest=_write_board(tmp_path, mutate),
        artifacts_file=ARTIFACTS_FIXTURE,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "FAIL"
    assert any("arithmetic overflow" in item for item in plan["violations"])


def test_layout_exceeding_storage_bound_is_rejected(tmp_path: Path):
    def mutate(data):
        data["image_layouts"]["sd_card"]["size"] = "3M"

    plan = plan_from_inputs(
        layout_type="sd_card",
        board_manifest=_write_board(tmp_path, mutate),
        artifacts_file=ARTIFACTS_FIXTURE,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "FAIL"
    assert any("exceeds storage bound" in item for item in plan["violations"])


def test_artifact_larger_than_region_capacity_is_rejected(tmp_path: Path):
    def mutate(data):
        data["image_layouts"]["raw"]["regions"][0]["size"] = 50

    plan = _raw_plan(board_fixture=_write_board(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("exceeds region 'boot' capacity" in item for item in plan["violations"])


def test_duplicate_region_names_are_rejected(tmp_path: Path):
    def mutate(data):
        regions = data["image_layouts"]["raw"]["regions"]
        regions[1]["name"] = regions[0]["name"]

    plan = _raw_plan(board_fixture=_write_board(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("duplicate region name 'boot'" in item for item in plan["violations"])


def test_layout_type_not_declared_returns_blocked(tmp_path: Path):
    def mutate(data):
        del data["image_layouts"]["sd_card"]

    plan = plan_from_inputs(
        layout_type="sd_card",
        board_manifest=_write_board(tmp_path, mutate),
        artifacts_file=ARTIFACTS_FIXTURE,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "BLOCKED"
    assert plan["placements"] == []
    assert any("does not declare a 'sd_card' image layout" in item for item in plan["violations"])
    assert "declared: raw" in plan["violations"][0]


def test_unknown_memory_region_is_rejected(tmp_path: Path):
    def mutate(data):
        data["image_layouts"]["raw"]["memory_region"] = "no_such_region"

    plan = _raw_plan(board_fixture=_write_board(tmp_path, mutate))
    assert plan["status"] == "FAIL"
    assert any("unknown board memory region" in item for item in plan["violations"])


def test_real_boards_without_declaration_are_blocked_not_invented():
    for board_id, layout_type in (
        ("stm32f407_discovery", "raw"),
        ("stm32f407_discovery", "sd_card"),
        ("hifive1_rev_b", "raw"),
    ):
        plan = plan_from_inputs(
            layout_type=layout_type,
            board_id=board_id,
            artifacts_file=ARTIFACTS_FIXTURE,
            repo_root=REPO_ROOT,
        )
        assert plan["status"] == "BLOCKED"
        assert plan["placements"] == []
        assert plan["required_image_size_bytes"] == 0
        assert any("does not declare" in item for item in plan["violations"])
        assert "boot offsets are not invented" in plan["violations"][0]


def test_board_without_manifest_is_blocked():
    plan = plan_from_inputs(
        layout_type="raw",
        board_id="qemu-virt-arm64",
        artifacts_file=ARTIFACTS_FIXTURE,
        repo_root=REPO_ROOT,
    )
    assert plan["status"] == "BLOCKED"
    assert plan["placements"] == []
    assert any("no board manifest" in item for item in plan["violations"])


def test_unknown_board_and_bad_inputs_are_fatal(capsys):
    with pytest.raises(ImageLayoutError, match="unknown board"):
        plan_from_inputs(
            layout_type="raw",
            board_id="no_such_board_003a",
            artifacts_file=ARTIFACTS_FIXTURE,
            repo_root=REPO_ROOT,
        )

    rc = main(["plan", "--board", "no_such_board_003a", "--layout", "raw"])
    assert rc == 2
    assert "ERROR:" in capsys.readouterr().err

    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "raw",
        "--artifact", "bad_format_without_equals",
    ])
    assert rc == 2
    assert "NAME=PATH" in capsys.readouterr().err


def test_failed_cli_plan_returns_exit_code_one(tmp_path: Path, capsys):
    def mutate(data):
        data["artifacts"][0]["sha256"] = "f" * 64

    rc = main([
        "plan",
        "--board-manifest", str(BOARD_FIXTURE),
        "--layout", "raw",
        "--artifacts-file", str(_write_artifacts(tmp_path, mutate)),
        "--format", "json",
    ])
    assert rc == 1
    plan = json.loads(capsys.readouterr().out)
    assert plan["status"] == "FAIL"
    assert plan["violations"]
