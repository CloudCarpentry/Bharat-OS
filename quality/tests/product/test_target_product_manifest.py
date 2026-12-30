"""Tests for target-bound product manifests (FB-007G)."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from tools.product.manifest import generate_target_product_manifest
from tools.verify.generate_product_sbom import _product_identity_sha256

TARGET_REL = "delivery/targets/qemu/demo_target.yaml"


def _write_build_outputs(
    repo: Path,
    *,
    header: str = "#define BHARAT_PROFILE_MPU_ONLY 1\n#define BHARAT_ENABLE_MPU 1\n",
    with_kernel: bool = True,
    with_init_module: bool = True,
) -> Path:
    build_dir = repo / "build" / "demo-preset"
    manifest_dir = build_dir / "manifests"
    (build_dir / "generated" / "include").mkdir(parents=True, exist_ok=True)
    manifest_dir.mkdir(parents=True, exist_ok=True)
    (build_dir / "packaged").mkdir(parents=True, exist_ok=True)
    (build_dir / "kernel").mkdir(parents=True, exist_ok=True)
    (build_dir / "CMakeCache.txt").write_text("BHARAT_UI_LVGL:BOOL=OFF\n", encoding="utf-8")
    (build_dir / "generated" / "include" / "bharat_config.h").write_text(header, encoding="utf-8")
    (build_dir / "generated" / "build-configuration.json").write_text(
        json.dumps(
            {
                "schema_version": 1,
                "functional": {
                    "scheduler_profile": "RT",
                    "personality": "NATIVE",
                    "userspace_runtime_model": "STATIC",
                },
            }
        ),
        encoding="utf-8",
    )

    build_artifacts = []
    if with_kernel:
        kernel = build_dir / "kernel" / "kernel.elf"
        kernel.write_bytes(b"\x7fELF" + b"\x00" * 32)
        build_artifacts.append({"kind": "kernel_elf", "path": kernel.relative_to(repo).as_posix()})
    (manifest_dir / "build-manifest.json").write_text(
        json.dumps(
            {
                "target_name": "demo_target",
                "build_dir": build_dir.relative_to(repo).as_posix(),
                "artifacts": build_artifacts,
            }
        ),
        encoding="utf-8",
    )
    run_arts = {}
    if with_kernel:
        run_arts["canonical_elf"] = build_dir.joinpath("kernel", "kernel.elf").relative_to(repo).as_posix()
    if with_init_module:
        init_mod = build_dir / "packaged" / "init_module.bin"
        init_mod.write_bytes(b"DEMOMODULE")
        run_arts["init_module"] = init_mod.relative_to(repo).as_posix()
    (manifest_dir / "run-manifest.json").write_text(
        json.dumps(
            {
                "target_name": "demo_target",
                "arch": "riscv32",
                "board": "virt",
                "artifacts": run_arts,
            }
        ),
        encoding="utf-8",
    )
    (manifest_dir / "footprint-report.json").write_text(
        json.dumps({"status": "REPORT_ONLY", "target": "demo_target"}), encoding="utf-8"
    )
    return build_dir


def _write_target(repo: Path) -> Path:
    target = repo / TARGET_REL
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(
        "name: demo_target\n"
        "kind: qemu_target\n"
        "arch: riscv32\n"
        "board: virt\n"
        "device_profile: rtos\n"
        "personality_profile: native\n"
        "execution_profile: rt\n"
        "userspace:\n"
        "  runtime_model: static\n"
        "build:\n"
        "  cmake_preset: demo-preset\n"
        "run:\n"
        "  backend: qemu\n",
        encoding="utf-8",
    )
    os_release = repo / "delivery" / "release" / "manifest" / "os-release.json"
    os_release.parent.mkdir(parents=True, exist_ok=True)
    os_release.write_text(json.dumps({"product": {"version": "9.9.9"}}), encoding="utf-8")
    return target


def test_target_manifest_reuses_real_target_outputs(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    _write_target(repo)
    _write_build_outputs(repo)

    path = generate_target_product_manifest(TARGET_REL, repo_root=repo, smoke_status="PASS")
    manifest = json.loads(path.read_text(encoding="utf-8"))

    assert manifest["schema_version"] == 1
    product = manifest["product"]
    assert product["pack"] == TARGET_REL
    assert product["target_yaml"] == TARGET_REL
    assert product["target_name"] == "demo_target"
    assert product["architecture"] == "riscv32"
    assert product["memory_model"] == "MPU_ONLY"
    assert product["execution_profile"] == "RT"
    assert product["personality"] == "NATIVE"
    assert product["runtime_model"] == "static"
    assert product["version"] == "9.9.9"
    assert manifest["provenance"]["target_sha256"] == manifest["provenance"]["pack_sha256"]
    assert manifest["qualification"]["compatibility"] == "NOT_APPLICABLE_TARGET_ONLY"
    assert manifest["qualification"]["build"] == "PASS"
    assert manifest["qualification"]["package"] == "PASS"
    assert manifest["qualification"]["emulator"] == "PASS"
    assert manifest["qualification"]["hardware"] == "NOT_TESTED"
    assert manifest["product_identity_sha256"] == _product_identity_sha256(manifest)
    kinds = {a["kind"] for a in manifest["artifacts"]}
    assert {"kernel_elf", "init_module", "run_manifest", "build_manifest"} <= kinds


def test_target_manifest_marks_missing_packaged_module_failed(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    _write_target(repo)
    _write_build_outputs(repo, with_init_module=False)

    path = generate_target_product_manifest(TARGET_REL, repo_root=repo)
    manifest = json.loads(path.read_text(encoding="utf-8"))
    assert manifest["qualification"]["package"] == "FAIL"
    assert manifest["qualification"]["build"] == "PASS"
    assert manifest["qualification"]["emulator"] == "NOT_RUN"


def test_target_manifest_derives_mmu_full_from_header(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    _write_target(repo)
    _write_build_outputs(repo, header="#define BHARAT_ENABLE_MMU 1\n")

    path = generate_target_product_manifest(TARGET_REL, repo_root=repo)
    manifest = json.loads(path.read_text(encoding="utf-8"))
    assert manifest["product"]["memory_model"] == "MMU_FULL"


def test_target_manifest_rejects_missing_or_escaping_target(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    with pytest.raises(FileNotFoundError):
        generate_target_product_manifest("delivery/targets/qemu/missing.yaml", repo_root=repo)
    with pytest.raises(ValueError):
        generate_target_product_manifest(tmp_path / "outside.yaml", repo_root=repo)
    _write_target(repo)
    with pytest.raises(FileNotFoundError):
        generate_target_product_manifest(TARGET_REL, repo_root=repo)
