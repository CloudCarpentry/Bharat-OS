"""Tests for bounded product qualification helpers (FB-007G)."""

from __future__ import annotations

import json
from pathlib import Path

from tools.verify.qualify_product_evidence import (
    _resolve_inside_repo,
    build_supplemental_evidence,
    classify_qemu_evidence,
)


def _manifest(artifacts):
    return {"schema_version": 1, "artifacts": artifacts}


def test_supplemental_evidence_proves_exclusions_and_map(tmp_path: Path):
    repo = tmp_path / "repo"
    build_dir = repo / "build" / "preset"
    (build_dir / "kernel").mkdir(parents=True)
    (build_dir / "kernel" / "kernel.map").write_text("map\n", encoding="utf-8")
    (build_dir / "CMakeCache.txt").write_text("BHARAT_UI_LVGL:BOOL=OFF\n", encoding="utf-8")
    (build_dir / "compile_commands.json").write_text(
        json.dumps(
            [
                {"file": "core/kernel/src/main.c", "command": "clang -c core/kernel/src/main.c"},
                {"file": "build/preset/phony", "command": ""},
            ]
        ),
        encoding="utf-8",
    )
    manifest = _manifest(
        [
            {"kind": "kernel_elf", "path": "build/preset/kernel/kernel.elf"},
            {"kind": "init_module", "path": "build/preset/packaged/init_module.bin"},
        ]
    )

    evidence = build_supplemental_evidence(repo, manifest, build_dir)
    assert evidence["synthetic_fixture"] is False
    assert evidence["linker_maps"] == [
        {"path": "build/preset/kernel/kernel.map", "artifact": "build/preset/kernel/kernel.elf"}
    ]
    selection = {item["component"]: item for item in evidence["component_selection"]}
    assert selection["third_party/lvgl"]["status"] == "EXCLUDED"
    assert selection["third_party/lvgl"]["switch"] == "BHARAT_UI_LVGL"
    assert selection["third_party/tf-psa-crypto"]["status"] == "EXCLUDED"


def test_supplemental_evidence_skips_declared_map_and_enabled_lvgl(tmp_path: Path):
    repo = tmp_path / "repo"
    build_dir = repo / "build" / "preset"
    (build_dir / "kernel").mkdir(parents=True)
    (build_dir / "kernel" / "kernel.map").write_text("map\n", encoding="utf-8")
    (build_dir / "CMakeCache.txt").write_text("BHARAT_UI_LVGL:BOOL=ON\n", encoding="utf-8")
    (build_dir / "compile_commands.json").write_text(
        json.dumps([{"file": "third_party/lvgl/upstream/src/core/lv_obj.c", "command": "clang -c lv_obj.c"}]),
        encoding="utf-8",
    )
    gen_script = repo / "third_party" / "tf-psa-crypto" / "upstream" / "scripts" / "generate_driver_wrappers.py"
    gen_script.parent.mkdir(parents=True)
    gen_script.write_text("# present\n", encoding="utf-8")
    manifest = _manifest(
        [
            {"kind": "kernel_elf", "path": "build/preset/kernel/kernel.elf"},
            {"kind": "kernel_map", "path": "build/preset/kernel/kernel.map"},
        ]
    )

    evidence = build_supplemental_evidence(repo, manifest, build_dir)
    assert evidence["linker_maps"] == []
    assert evidence["component_selection"] == []


def test_classify_qemu_evidence_statuses(tmp_path: Path):
    repo = tmp_path / "repo"
    (repo / "build" / "evidence").mkdir(parents=True)
    log_ok = repo / "build" / "ok.log"
    log_ok.write_text("RT_RUNTIME: STABLE\n", encoding="utf-8")
    ok_path = repo / "build" / "evidence" / "ok_evidence.json"
    ok_path.write_text(
        json.dumps(
            {
                "final_classification": "PASS",
                "runtime_result": "PASS",
                "observed_markers": ["a", "b"],
                "required_markers": ["a", "b"],
                "qemu_version": "QEMU test",
                "log_artifact_path": str(log_ok),
            }
        ),
        encoding="utf-8",
    )
    ok_doc, extra = classify_qemu_evidence(ok_path, repo)
    assert extra is None
    assert ok_doc["qemu_testing"]["status"] == "PASS"
    assert ok_doc["host_testing"]["status"] == "NOT_RUN"
    assert ok_doc["real_hardware_testing"]["status"] == "NOT_TESTED"

    log_blocked = repo / "build" / "blocked.log"
    log_blocked.write_text("qemu-system-x86_64: Display 'gtk' is not available.\n", encoding="utf-8")
    blocked_path = repo / "build" / "evidence" / "blocked_evidence.json"
    blocked_path.write_text(
        json.dumps(
            {
                "final_classification": "QEMU process exited early with code 1",
                "runtime_result": "FAIL",
                "observed_markers": [],
                "required_markers": ["a"],
                "log_artifact_path": str(log_blocked),
            }
        ),
        encoding="utf-8",
    )
    blocked_doc, _ = classify_qemu_evidence(blocked_path, repo)
    assert blocked_doc["qemu_testing"]["status"] == "BLOCKED"

    missing_doc, _ = classify_qemu_evidence(repo / "build" / "evidence" / "missing.json", repo)
    assert missing_doc["qemu_testing"]["status"] == "NOT_RUN"


def test_resolve_inside_repo_rejects_escape(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    outside = tmp_path / "outside.yaml"
    outside.write_text("name: x\n", encoding="utf-8")
    try:
        _resolve_inside_repo(str(outside), repo, "--target")
    except ValueError as exc:
        assert "inside repository root" in str(exc)
    else:
        raise AssertionError("path outside repository was accepted")
