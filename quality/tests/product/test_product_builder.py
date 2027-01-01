"""Negative, positive, and regression tests for Nirmaan Product Builder & Manifests (BH-HWP-001C / BH-DEL-002)."""

from __future__ import annotations

import json
from pathlib import Path
from unittest.mock import patch

import pytest

from tools.nirmaan.commands import product as product_cmd
from tools.pack_resolver.resolver import BLOCKED, REFUSED, RESOLVED
from tools.product.builder import build_product
from tools.product.manifest import (
    compute_configuration_sha256,
    generate_product_manifest,
    sha256_file,
    verify_product_manifest,
)
from tools.product.planner import build_product_plan
from tools.product.target_selector import STATUS_AMBIGUOUS, STATUS_MISMATCH, STATUS_MISSING, STATUS_SELECTED

REPO_ROOT = Path(__file__).resolve().parents[3]


def _make_fake_elf(path: Path, ei_class: int = 2, e_machine: int = 183) -> None:
    """Write a minimal valid ELF header (default: AArch64)."""
    header = bytearray(64)
    header[0:4] = b"\x7fELF"
    header[4] = ei_class
    header[5] = 1  # little endian
    header[6] = 1  # EI_VERSION
    header[18:20] = e_machine.to_bytes(2, "little")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(header) + b"\x00" * 128)


def _create_fake_product_build(tmp_path: Path, plan: dict, smoke_passed: bool = False) -> tuple[Path, Path]:
    build_dir = tmp_path / "build" / "arm64-edge"
    manifest_dir = build_dir / "manifests"
    packaged_dir = build_dir / "packaged"
    (build_dir / "kernel").mkdir(parents=True, exist_ok=True)
    (build_dir / "generated" / "include").mkdir(parents=True, exist_ok=True)
    manifest_dir.mkdir(parents=True, exist_ok=True)
    packaged_dir.mkdir(parents=True, exist_ok=True)

    kernel_elf = build_dir / "kernel" / "kernel.elf"
    kernel_bin = build_dir / "kernel" / "kernel.bin"
    kernel_map = build_dir / "kernel" / "kernel.map"
    init_mod = packaged_dir / "init_module.bin"
    _make_fake_elf(kernel_elf, ei_class=2, e_machine=183)
    kernel_bin.write_bytes(b"ARM64BIN" + b"\x00" * 64)
    kernel_map.write_text(".text 0x0 0x100\n", encoding="utf-8")
    init_mod.write_bytes(b"INITMOD" + b"\x00" * 64)

    (build_dir / "CMakeCache.txt").write_text("BHARAT_ARCH_FAMILY:STRING=ARM64\n", encoding="utf-8")
    (build_dir / "generated" / "include" / "bharat_config.h").write_text("#define BHARAT_PROFILE_MMU_LITE 1\n", encoding="utf-8")

    (manifest_dir / "build-manifest.json").write_text(json.dumps({
        "target_name": plan["target_selection"]["target_name"],
        "build_dir": str(build_dir),
        "artifacts": [
            {"kind": "kernel_elf", "path": str(kernel_elf), "producer": "test"},
            {"kind": "kernel_map", "path": str(kernel_map), "producer": "test"},
        ],
    }), encoding="utf-8")

    (manifest_dir / "run-manifest.json").write_text(json.dumps({
        "target_name": plan["target_selection"]["target_name"],
        "arch": plan["architecture"],
        "board": plan["board"]["board_id"],
        "artifacts": {
            "boot_artifact": str(kernel_bin),
            "canonical_elf": str(kernel_elf),
            "init_module": str(init_mod),
        },
    }), encoding="utf-8")

    (manifest_dir / "pack-report.json").write_text(json.dumps({
        "target": plan["target_selection"]["target_name"],
        "pack": plan["product"]["pack"],
        "problems": [],
        "simulation_status": "PASSED" if smoke_passed else "NOT_RUN",
        "memory": {"kernel_image_bytes": 192, "kernel_ram_bytes": 192},
    }), encoding="utf-8")

    manifest_path = generate_product_manifest(
        plan=plan,
        build_dir=build_dir,
        manifest_dir=manifest_dir,
        build_mode="release",
        repo_root=REPO_ROOT,
        smoke_executed=smoke_passed,
        smoke_passed=smoke_passed,
        output_path=manifest_dir / "product-manifest.json",
    )
    return build_dir, manifest_path


def test_plan_industrial_monitor_is_deterministic_and_ready():
    plan1 = build_product_plan("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    plan2 = build_product_plan("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert plan1 == plan2
    assert plan1["plan_sha256"] == plan2["plan_sha256"]
    assert plan1["compatibility"]["result"] == RESOLVED
    assert plan1["target_selection"]["status"] == STATUS_SELECTED
    assert plan1["target_selection"]["selected_target"] == "delivery/targets/qemu/arm64_industrial_monitor_headless.yaml"
    assert plan1["plan_ready"] is True
    assert plan1["boot_protocol"] == "linux_arm64"
    assert "raw_bin" in plan1["packaging_format"]
    assert "rt_task" in plan1["services"]["resolved_services"]


def test_plan_industrial_conveyor_resolves_and_selects_target():
    plan = build_product_plan("industrial/conveyor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert plan["compatibility"]["result"] == RESOLVED
    assert plan["target_selection"]["status"] == STATUS_SELECTED
    assert plan["target_selection"]["selected_target"] == "delivery/targets/qemu/arm64_industrial_conveyor_headless.yaml"
    assert plan["plan_ready"] is True


def test_plan_unknown_board_and_unknown_pack():
    plan_bad_board = build_product_plan("industrial/monitor", board_id="no-such-board-42", repo_root=REPO_ROOT)
    assert plan_bad_board["compatibility"]["result"] == REFUSED
    assert plan_bad_board["plan_ready"] is False

    with pytest.raises(FileNotFoundError):
        build_product_plan("nonexistent/pack", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)


def test_plan_incompatible_board_insufficient_memory_and_arch():
    plan_stm32 = build_product_plan("industrial/monitor", board_id="stm32f407_discovery", repo_root=REPO_ROOT)
    assert plan_stm32["compatibility"]["result"] == REFUSED
    assert plan_stm32["plan_ready"] is False
    reasons = "\n".join(plan_stm32["compatibility"]["refused_because"])
    assert "128 KiB RAM" in reasons
    assert "MPU_ONLY" in reasons

    plan_x86 = build_product_plan("industrial/monitor", board_id="qemu-virt-x86_64", repo_root=REPO_ROOT)
    assert plan_x86["compatibility"]["result"] == REFUSED
    assert plan_x86["plan_ready"] is False


def test_plan_blocked_automotive_pack_and_build_refuses():
    plan = build_product_plan("automotive/gateway", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert plan["compatibility"]["result"] == BLOCKED
    assert plan["plan_ready"] is False
    assert plan["target_selection"]["status"] == STATUS_MISSING

    code, res = build_product("automotive/gateway", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    assert code == 3
    assert res["status"] == BLOCKED
    assert res["manifest_path"] is None


def test_plan_explicit_target_mismatch_and_ambiguous_selection(tmp_path):
    # Explicit target that belongs to another pack/board/arch must be rejected
    plan_mismatch = build_product_plan(
        "industrial/monitor",
        board_id="qemu-virt-arm64",
        explicit_target="delivery/targets/qemu/x86_64_desktop_headless.yaml",
        repo_root=REPO_ROOT,
    )
    assert plan_mismatch["target_selection"]["status"] == STATUS_MISMATCH
    assert plan_mismatch["plan_ready"] is False

    # Ambiguous target selection when 2 targets match
    t1 = "delivery/targets/qemu/arm64_industrial_monitor_headless.yaml"
    t2 = "delivery/targets/qemu/arm64_industrial_monitor_alt.yaml"
    raw = {
        "name": "arm64_industrial_monitor_alt",
        "arch": "arm64",
        "board": "qemu-virt-arm64",
        "pack": "industrial/monitor",
        "execution_profile": "rt",
        "personality_profile": "native",
        "userspace": {"runtime_model": "static"},
        "build": {
            "cmake_defs": {
                "BHARAT_PROFILE_MMU_LITE": "ON",
                "BHARAT_PROFILE_MMU_FULL": "OFF",
                "BHARAT_PROFILE_MPU_ONLY": "OFF",
            }
        },
        "run": {"smp": 1, "memory": "64M", "backend": "qemu"},
        "boot": {"protocol": "linux_arm64", "artifact_format": "raw_bin"},
    }
    import yaml
    orig_raw = yaml.safe_load((REPO_ROOT / t1).read_text(encoding="utf-8"))
    with patch("tools.product.target_selector.discover_target_yamls", return_value=[(t1, orig_raw), (t2, raw)]):
        plan_ambig = build_product_plan("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
        assert plan_ambig["target_selection"]["status"] == STATUS_AMBIGUOUS
        assert plan_ambig["plan_ready"] is False


def test_manifest_verification_detects_tampering_and_staleness(tmp_path):
    plan = build_product_plan("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
    build_dir, manifest_path = _create_fake_product_build(tmp_path, plan, smoke_passed=False)

    # 1. Valid manifest passes artifact verification, but emulator remains NOT_RUN
    res = verify_product_manifest(manifest_path, repo_root=REPO_ROOT)
    assert res["passed"] is True
    assert res["artifact_verification"] == "PASS"
    assert res["emulator_qualification"] == "NOT_RUN"

    # Require emulator fails when smoke wasn't run
    res_req_emu = verify_product_manifest(manifest_path, repo_root=REPO_ROOT, require_emulator=True)
    assert res_req_emu["passed"] is False

    # 2. Modified artifact is detected
    kernel_bin = build_dir / "kernel" / "kernel.bin"
    orig_bytes = kernel_bin.read_bytes()
    kernel_bin.write_bytes(b"TAMPERED" + orig_bytes[8:])
    res_mod = verify_product_manifest(manifest_path, repo_root=REPO_ROOT)
    assert res_mod["passed"] is False
    assert any("checksum mismatch" in e for e in res_mod["errors"])
    kernel_bin.write_bytes(orig_bytes)

    # 3. Missing artifact is detected
    kernel_bin.unlink()
    res_miss = verify_product_manifest(manifest_path, repo_root=REPO_ROOT)
    assert res_miss["passed"] is False
    assert any("missing artifact" in e for e in res_miss["errors"])
    kernel_bin.write_bytes(orig_bytes)

    # 4. Stale build (reconfigured CMakeCache) is detected
    (build_dir / "CMakeCache.txt").write_text("BHARAT_ARCH_FAMILY:STRING=X86_64\n", encoding="utf-8")
    res_stale = verify_product_manifest(manifest_path, repo_root=REPO_ROOT)
    assert res_stale["passed"] is False
    assert any("stale build" in e for e in res_stale["errors"])

    # 5. Wrong architecture ELF is detected
    (build_dir / "CMakeCache.txt").write_text("BHARAT_ARCH_FAMILY:STRING=ARM64\n", encoding="utf-8")
    _make_fake_elf(build_dir / "kernel" / "kernel.elf", ei_class=2, e_machine=62)  # x86_64 ELF
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    for art in data["artifacts"]:
        if art["kind"] == "kernel_elf":
            art["sha256"] = sha256_file(build_dir / "kernel" / "kernel.elf")
            art["size_bytes"] = (build_dir / "kernel" / "kernel.elf").stat().st_size
    manifest_path.write_text(json.dumps(data, indent=2), encoding="utf-8")
    res_arch = verify_product_manifest(manifest_path, repo_root=REPO_ROOT)
    assert res_arch["passed"] is False
    assert any("does not match arm64" in e for e in res_arch["errors"])


def test_build_failure_and_package_failure_propagate():
    class FailProc:
        returncode = 2

    with patch("tools.product.builder.subprocess.run", return_value=FailProc()):
        code, res = build_product("industrial/monitor", board_id="qemu-virt-arm64", repo_root=REPO_ROOT)
        assert code == 2
        assert res["status"] == "BUILD_OR_RUN_FAILED"
        assert res["manifest_path"] is None


def test_nirmaan_product_cli_plan_json(capsys):
    rc = product_cmd.run(["plan", "--pack", "industrial/monitor", "--board", "qemu-virt-arm64", "--format", "json"])
    assert rc == 0
    payload = json.loads(capsys.readouterr().out)
    assert payload["product"]["pack"] == "industrial/monitor"
    assert payload["plan_ready"] is True
