from __future__ import annotations

import json
from pathlib import Path

import pytest
import yaml

from tools.build.boot_image_layout import boot_image_summary, main, validate_run_manifest_boot_image
from tools.build.boot_image_layout import validate_boot_program_image
from tools.build.manifest_writer import write_run_manifest
from tools.build.models import ArtifactRecord, PackageOutputs
from tools.build.target_resolver import resolve_yaml_target
from tools.run import runner_qemu


REGION = {
    "name": "qemu-initrd-boot-programs",
    "origin": 0x801E0000,
    "length": 0x20000,
    "alignment": 0x1000,
    "next_region": "device-tree",
}


def _write_image(path: Path, size: int) -> Path:
    path.write_bytes(b"\xA5" * size)
    return path


def test_compact_boot_image_fits_with_aligned_headroom(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 126884)

    result = validate_boot_program_image(
        target_name="riscv32_rtos_mpu_small_headless",
        artifact_path=artifact,
        region=REGION,
    )

    assert result["status"] == "PASS"
    assert result["artifact_size_bytes"] == 126884
    assert result["aligned_artifact_bytes"] == 126976
    assert result["available_region_bytes"] == 131072
    assert result["remaining_headroom_bytes"] == 4096
    assert result["artifact_sha256"]


def test_image_exactly_filling_slot_is_valid(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", REGION["length"])

    result = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=REGION,
    )

    assert result["status"] == "PASS"
    assert result["remaining_headroom_bytes"] == 0


def test_image_one_byte_over_slot_is_rejected_with_overlap_reason(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", REGION["length"] + 1)

    result = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=REGION,
    )

    assert result["status"] == "FAIL"
    assert result["artifact_size_bytes"] == REGION["length"] + 1
    assert result["overflow_bytes"] == 4096
    assert any("overlap device-tree at 0x80200000" in item for item in result["violations"])


def test_alignment_padding_can_overflow_a_non_aligned_region(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 131070)
    region = {**REGION, "length": 131070}

    result = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=region,
    )

    assert result["status"] == "FAIL"
    assert result["artifact_size_bytes"] == 131070
    assert result["aligned_artifact_bytes"] == 131072
    assert result["overflow_bytes"] == 2


def test_previous_oversized_image_is_rejected(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 132192)

    result = validate_boot_program_image(
        target_name="riscv32_rtos_mpu_small_headless",
        artifact_path=artifact,
        region=REGION,
    )

    assert result["status"] == "FAIL"
    assert result["overflow_bytes"] == 4096
    assert any("132192 bytes" in item for item in result["violations"])


def test_missing_layout_evidence_is_blocked(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 12)

    result = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region={"name": "missing", "origin": None, "length": None, "alignment": None},
    )

    assert result["status"] == "BLOCKED"
    assert "layout evidence is missing or invalid" in result["violations"][0]


def test_missing_artifact_is_blocked(tmp_path: Path) -> None:
    result = validate_boot_program_image(
        target_name="compact",
        artifact_path=tmp_path / "missing-init-module.bin",
        region=REGION,
    )

    assert result["status"] == "BLOCKED"
    assert "artifact is missing" in result["violations"][0]


def test_stale_size_or_hash_is_rejected(tmp_path: Path) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 64)
    actual = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=REGION,
    )

    wrong_size = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=REGION,
        expected_size_bytes=65,
        expected_sha256=actual["artifact_sha256"],
    )
    wrong_hash = validate_boot_program_image(
        target_name="compact",
        artifact_path=artifact,
        region=REGION,
        expected_size_bytes=64,
        expected_sha256="0" * 64,
    )

    assert wrong_size["status"] == "FAIL"
    assert any("stale boot artifact size" in item for item in wrong_size["violations"])
    assert wrong_hash["status"] == "FAIL"
    assert any("stale boot artifact hash" in item for item in wrong_hash["violations"])


def test_run_manifest_rechecks_boot_module_freshness_before_launch(tmp_path: Path, monkeypatch, capsys) -> None:
    repo_root = Path(__file__).resolve().parents[3]
    target = resolve_yaml_target(
        repo_root / "delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml"
    )
    artifact = _write_image(tmp_path / "init_module.bin", 126884)
    outputs = PackageOutputs(
        target=target,
        artifacts=[
            ArtifactRecord(
                kind="init_module",
                path=artifact,
                producer="test",
                metadata={"module_name": "services/rt-supervisor"},
            )
        ],
    )
    run_manifest_path = tmp_path / "run-manifest.json"
    write_run_manifest(target, outputs, run_manifest_path)
    manifest = json.loads(run_manifest_path.read_text(encoding="utf-8"))
    assert manifest["boot_image_validation"]["status"] == "PASS"

    artifact.write_bytes(b"stale")
    monkeypatch.setattr(
        runner_qemu,
        "build_qemu_command",
        lambda *_args, **_kwargs: (_ for _ in ()).throw(AssertionError("QEMU must not launch")),
    )

    assert runner_qemu.run_qemu(run_manifest_path, mode_override="smoke") == 1
    assert "stale boot artifact size" in capsys.readouterr().out


def test_packaging_refuses_the_reported_oversized_regression(tmp_path: Path) -> None:
    repo_root = Path(__file__).resolve().parents[3]
    target = resolve_yaml_target(
        repo_root / "delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml"
    )
    artifact = _write_image(tmp_path / "init_module.bin", 132192)
    outputs = PackageOutputs(
        target=target,
        artifacts=[
            ArtifactRecord(
                kind="init_module",
                path=artifact,
                producer="test",
                metadata={"module_name": "services/rt-supervisor"},
            )
        ],
    )

    with pytest.raises(RuntimeError, match="exceeding the 131072-byte.*by 4096 bytes"):
        write_run_manifest(target, outputs, tmp_path / "run-manifest.json")
    assert not (tmp_path / "run-manifest.json").exists()


def test_run_manifest_with_missing_layout_is_blocked() -> None:
    result = validate_run_manifest_boot_image(
        {
            "target_name": "compact",
            "artifacts": {"init_module": "/missing/init_module.bin"},
            "boot_image_validation": {"status": "PASS"},
        }
    )

    assert result is not None
    assert result["status"] == "BLOCKED"
    assert "region evidence is missing" in result["violations"][0]


def test_run_manifest_with_missing_expected_hash_is_blocked() -> None:
    result = validate_run_manifest_boot_image(
        {
            "target_name": "compact",
            "artifacts": {"init_module": "/missing/init_module.bin"},
            "boot_image_validation": {
                "status": "PASS",
                "artifact_size_bytes": 64,
                "region": REGION,
            },
        }
    )

    assert result is not None
    assert result["status"] == "BLOCKED"
    assert "evidence is incomplete or invalid" in result["violations"][0]


ROOT = Path(__file__).resolve().parents[3]
RV32_RAM_START = 0x80000000
SMALL_RAM = 4 * 1024 * 1024


def _ram_bytes(target: dict) -> int:
    memory = str(target["run"]["memory"])
    return int(memory[:-1]) * {"K": 1024, "M": 1024**2, "G": 1024**3}[memory[-1]]


def _small_rv32_targets() -> list[Path]:
    """QEMU puts the boot programs in the middle of a small RAM, whatever lies behind them there."""
    found = []
    for path in sorted((ROOT / "delivery/targets/qemu").glob("*.yaml")):
        target = yaml.safe_load(path.read_text(encoding="utf-8"))
        if target.get("arch") == "riscv32" and "memory" in target.get("run", {}):
            if _ram_bytes(target) < SMALL_RAM:
                found.append(path)
    return found


def test_small_targets_are_found() -> None:
    assert len(_small_rv32_targets()) >= 3


@pytest.mark.parametrize("path", _small_rv32_targets(), ids=lambda path: path.stem)
def test_small_target_declares_a_slot_that_touches_nothing_else(path: Path) -> None:
    target = yaml.safe_load(path.read_text(encoding="utf-8"))
    region = target["boot"].get("init_module_region")
    assert region, "without it nothing notices when the boot programs grow into what follows"
    ram = _ram_bytes(target)
    start, end = region["origin"], region["origin"] + region["length"]
    defs = target["build"]["cmake_defs"]
    window = int(defs["BHARAT_USER_IMAGE_BASE"], 0)
    window_end = window + int(defs["BHARAT_MPU_USER_SIZE"], 0)

    assert start == RV32_RAM_START + ram // 2
    assert end <= window or window_end <= start
    assert end <= RV32_RAM_START + ram and window_end <= RV32_RAM_START + ram


@pytest.mark.parametrize("path", _small_rv32_targets(), ids=lambda path: path.stem)
def test_small_target_is_qualified(path: Path) -> None:
    listed = yaml.safe_load((ROOT / "quality/ci/nightly-qualification-targets.yaml").read_text())
    assert path.relative_to(ROOT).as_posix() in listed["targets"]


def test_summary_names_the_room_that_is_left(tmp_path: Path, capsys) -> None:
    artifact = _write_image(tmp_path / "init_module.bin", 128296)
    evidence = validate_boot_program_image(
        target_name="compact", artifact_path=artifact, region=REGION
    )
    manifest = tmp_path / "run-manifest.json"
    manifest.write_text(json.dumps({"boot_image_validation": evidence}))

    assert main([str(manifest), str(tmp_path / "missing.json")]) == 0
    assert capsys.readouterr().out == (
        "- compact: boot image 128,296 of 131,072 bytes, 2,776 left (less than one aligned block)\n"
    )
    assert boot_image_summary({"target_name": "large"}) is None
    evidence["remaining_headroom_bytes"] = 4096
    assert boot_image_summary({"boot_image_validation": evidence}).endswith("left")
