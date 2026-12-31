import hashlib
import json
from pathlib import Path

import yaml

from tools.build.boot_image_layout import validate_boot_program_image
from tools.build.product_resource_report import main as resource_cli
from tools.build.resource_reporting import build_product_resource_report


REGION = {
    "name": "init-module",
    "origin": 0x801E0000,
    "length": 0x20000,
    "alignment": 0x1000,
    "next_region": "device-tree",
}


def _write_fixture(tmp_path: Path, *, boot_region: dict | None = None):
    elf = tmp_path / "kernel.elf"
    elf.write_bytes(b"fixture-elf")
    module = tmp_path / "init_module.bin"
    module.write_bytes(b"module")
    digest = hashlib.sha256(elf.read_bytes()).hexdigest()
    measurement = {
        "artifact": str(elf),
        "sha256": digest,
        "packaged_file_bytes": elf.stat().st_size,
        "flash_storage_bytes": 100,
        "physically_occupied_ram_bytes": 200,
        "static_lower_bound_ram_bytes": 250,
        "sections_breakdown": {
            "text_bytes": 80,
            "rodata_bytes": 20,
            "data_bytes": 30,
            "bss_bytes": 70,
        },
        "configured_reservations": {
            "per_cpu_storage_bytes": None,
            "kernel_stack_bytes": 64,
            "heap_reservation_bytes": None,
            "boot_modules_bytes": None,
            "dma_reserved_bytes": None,
            "firmware_reserved_bytes": None,
        },
        "observed_runtime_allocations": None,
        "configuration": {
            "board": "virt",
            "target": "compact",
            "memory_profile": "MPU_ONLY",
            "personality_profile": "NATIVE",
            "cpu_count": 1,
            "compiler": "Clang 18",
            "toolchain": "riscv32-clang.cmake sha256:abc",
            "build_options": {"CMAKE_BUILD_TYPE": "Release"},
        },
    }
    footprint = {
        "target": "compact",
        "arch": "riscv32",
        "provenance": {"revision": "a" * 40},
        "elf_measurement": measurement,
        "region_validation": {
            "ram_budget_bytes": 3840 * 1024,
            "flash_budget_bytes": None,
        },
    }
    target = {
        "name": "compact",
        "arch": "riscv32",
        "board": "virt",
        "run": {"memory": "3840K"},
        "boot": {"init_module_region": boot_region},
    }
    run_manifest = {"target_name": "compact", "artifacts": {"init_module": str(module)}}
    if boot_region:
        validation = validate_boot_program_image(
            target_name="compact",
            artifact_path=module,
            region=boot_region,
        )
        run_manifest["boot_image_validation"] = {
            **validation,
            "region": boot_region,
        }

    footprint_path = tmp_path / "footprint-report.json"
    manifest_path = tmp_path / "run-manifest.json"
    target_path = tmp_path / "target.yaml"
    footprint_path.write_text(json.dumps(footprint), encoding="utf-8")
    manifest_path.write_text(json.dumps(run_manifest), encoding="utf-8")
    target_path.write_text(yaml.safe_dump(target), encoding="utf-8")
    return footprint_path, manifest_path, target_path, module


def test_resource_report_preserves_unknown_runtime_and_reservations(tmp_path):
    footprint, manifest, target, module = _write_fixture(tmp_path)

    report = build_product_resource_report(footprint, manifest, target)

    assert report["status"] == "REPORT_ONLY"
    assert report["metrics"]["observed_runtime_allocations_bytes"] is None
    reservations = report["metrics"]["configured_static_reservations"]
    assert reservations["known_subtotal_bytes"] == 64
    assert reservations["total_bytes"] is None
    assert reservations["unknown_components"] == [
        "boot_modules_bytes",
        "dma_reserved_bytes",
        "firmware_reserved_bytes",
        "heap_reservation_bytes",
        "per_cpu_storage_bytes",
    ]
    boot = report["artifacts"]["boot_program"]
    assert boot["status"] == "NOT_CONFIGURED"
    assert boot["artifact_size_bytes"] == module.stat().st_size
    assert boot["artifact_sha256"] == hashlib.sha256(module.read_bytes()).hexdigest()
    assert report["metrics"]["configured_run_ram_bytes"] == 3840 * 1024
    assert report["metrics"]["flash_capacity_bytes"] is None
    assert report["metrics"]["flash_utilization_percent"] is None


def test_boot_alignment_and_capacity_headroom_are_reported(tmp_path):
    footprint, manifest, target, _module = _write_fixture(tmp_path, boot_region=REGION)

    report = build_product_resource_report(
        footprint,
        manifest,
        target,
        low_boot_headroom_bytes=126976,
    )

    boot = report["artifacts"]["boot_program"]
    assert boot["status"] == "PASS"
    assert boot["artifact_size_bytes"] == 6
    assert boot["aligned_artifact_bytes"] == 4096
    assert boot["slot_capacity_bytes"] == 131072
    assert boot["remaining_headroom_bytes"] == 126976
    assert report["metrics"]["boot_image_slot_utilization_percent"] == 3.12
    assert report["metrics"]["boot_image_alignment_overhead_bytes"] == 4090
    assert report["warnings"] == [
        "Boot-image headroom is 126976 bytes (warning threshold 126976)"
    ]


def test_exact_boot_slot_capacity_reports_exhausted_headroom(tmp_path):
    footprint_path, manifest_path, target_path, module = _write_fixture(
        tmp_path, boot_region=REGION
    )
    module.write_bytes(b"x" * REGION["length"])
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["boot_image_validation"] = {
        **validate_boot_program_image(
            target_name="compact",
            artifact_path=module,
            region=REGION,
        ),
        "region": REGION,
    }
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")

    report = build_product_resource_report(footprint_path, manifest_path, target_path)

    assert report["artifacts"]["boot_program"]["status"] == "PASS"
    assert report["artifacts"]["boot_program"]["remaining_headroom_bytes"] == 0
    assert report["metrics"]["boot_image_slot_utilization_percent"] == 100.0
    assert report["warnings"] == []


def test_stale_boot_artifact_is_reported_as_failure(tmp_path):
    footprint, manifest, target, module = _write_fixture(
        tmp_path, boot_region=REGION
    )
    module.write_bytes(b"stale")

    report = build_product_resource_report(footprint, manifest, target)

    assert report["status"] == "FAIL"
    assert report["artifacts"]["boot_program"]["status"] == "FAIL"


def test_stale_elf_artifact_blocks_resource_report(tmp_path):
    footprint, manifest, target, _module = _write_fixture(tmp_path)
    elf = tmp_path / "kernel.elf"
    elf.write_bytes(b"changed")

    report = build_product_resource_report(footprint, manifest, target)

    assert report["status"] == "BLOCKED"
    assert report["artifacts"]["kernel_elf"]["status"] == "BLOCKED"


def test_missing_capacities_remain_unknown_not_zero(tmp_path):
    footprint_path, manifest_path, target_path, _module = _write_fixture(tmp_path)
    footprint = json.loads(footprint_path.read_text(encoding="utf-8"))
    footprint["region_validation"] = {
        "ram_budget_bytes": None,
        "flash_budget_bytes": None,
    }
    footprint_path.write_text(json.dumps(footprint), encoding="utf-8")
    target = yaml.safe_load(target_path.read_text(encoding="utf-8"))
    target["run"]["memory"] = None
    target_path.write_text(yaml.safe_dump(target), encoding="utf-8")

    report = build_product_resource_report(footprint_path, manifest_path, target_path)

    assert report["metrics"]["ram_headroom_bytes"] is None
    assert report["metrics"]["physically_occupied_ram_utilization_percent"] is None
    assert report["metrics"]["flash_headroom_bytes"] is None
    assert report["metrics"]["flash_utilization_percent"] is None


def test_missing_build_configuration_blocks_resource_report(tmp_path):
    footprint_path, manifest_path, target_path, _module = _write_fixture(tmp_path)
    footprint = json.loads(footprint_path.read_text(encoding="utf-8"))
    footprint["elf_measurement"].pop("configuration")
    footprint_path.write_text(json.dumps(footprint), encoding="utf-8")

    try:
        build_product_resource_report(footprint_path, manifest_path, target_path)
    except ValueError as exc:
        assert "configuration evidence is missing" in str(exc)
    else:
        raise AssertionError("Missing configuration metadata was accepted")


def test_missing_section_measurement_blocks_resource_report(tmp_path):
    footprint_path, manifest_path, target_path, _module = _write_fixture(tmp_path)
    footprint = json.loads(footprint_path.read_text(encoding="utf-8"))
    footprint["elf_measurement"]["sections_breakdown"].pop("bss_bytes")
    footprint_path.write_text(json.dumps(footprint), encoding="utf-8")

    try:
        build_product_resource_report(footprint_path, manifest_path, target_path)
    except ValueError as exc:
        assert "sections_breakdown.bss_bytes" in str(exc)
    else:
        raise AssertionError("Missing section measurement was accepted")


def test_resource_cli_is_deterministic_and_returns_blocked_exit_status(
    tmp_path, capsys
):
    footprint, manifest, target, _module = _write_fixture(tmp_path)
    args = [
        "--footprint-report",
        str(footprint),
        "--run-manifest",
        str(manifest),
        "--target-yaml",
        str(target),
        "--format",
        "json",
    ]

    assert resource_cli(args) == 0
    first = capsys.readouterr().out
    assert resource_cli(args) == 0
    second = capsys.readouterr().out
    assert first == second

    footprint.unlink()
    assert resource_cli(args) == 2
    assert json.loads(capsys.readouterr().out)["status"] == "BLOCKED"
