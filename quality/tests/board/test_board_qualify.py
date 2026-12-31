"""Regression tests for the BH-BSP-006A board qualification runner.

All repositories, artifacts, boards and emulators in this module are synthetic
test fixtures. A PASS here verifies the runner logic only, never hardware.
"""

from __future__ import annotations

import json
import os
import shutil
import stat
from pathlib import Path

import pytest

from tools.board import qualify
from tools.nirmaan.commands import board as board_cmd

REPO_ROOT = Path(__file__).resolve().parents[3]

DEFAULT_MARKERS = [
    "BOOT: kernel_main reached",
    "BOOT_HANDOFF: VALIDATED",
    "RT_PROGRAMS: RUNNING",
    "RT_TIMER: ACTIVE",
    "RT_IRQ: ACTIVE",
]


def _write_elf(path: Path, ei_class: int, e_machine: int) -> None:
    header = bytearray(64)
    header[0:4] = b"\x7fELF"
    header[4] = ei_class
    header[5] = 1
    header[6] = 1
    header[18:20] = e_machine.to_bytes(2, "little")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(header) + b"\x00" * 128)


def _write_contract(repo: Path, target_name: str, required, timeout: int = 1) -> None:
    contract = {
        "version": 1,
        "common": {"forbidden": ["PANIC", "BOOT_FAIL:"]},
        "targets": {
            target_name: {
                "description": "synthetic fixture contract",
                "required": required,
                "forbidden": ["PANIC", "BOOT_FAIL:"],
                "timeout_seconds": timeout,
            }
        },
    }
    path = repo / "quality" / "contracts" / "boot" / "headless_boot_contract.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(contract), encoding="utf-8")


def _make_fake_qemu(bindir: Path, binary_name: str) -> None:
    bindir.mkdir(parents=True, exist_ok=True)
    script = bindir / binary_name
    script.write_text(
        "#!/bin/sh\n"
        'if [ "$1" = "--version" ]; then\n'
        '  echo "QEMU emulator version 99.0 (fixture)"; exit 0\n'
        "fi\n"
        'if [ "$1" = "-machine" ] && [ "$2" = "help" ]; then\n'
        '  echo "Supported machines are:"\n'
        '  echo "fixture-machine synthetic fixture board"; exit 0\n'
        "fi\n"
        'if [ -n "$FAKE_QEMU_BEHAVIOR" ]; then exec /bin/sh "$FAKE_QEMU_BEHAVIOR"; fi\n'
        "exit 1\n",
        encoding="utf-8",
    )
    script.chmod(script.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def _set_behavior(tmp_path: Path, monkeypatch, lines, exit_code: int = 0, sleep_after: bool = False) -> None:
    behavior = tmp_path / "fake_qemu_behavior.sh"
    body = "".join(f"printf '%s\\n' {json.dumps(line)}\n" for line in lines)
    body += f"exit {exit_code}\n"
    if sleep_after:
        body = "".join(f"printf '%s\\n' {json.dumps(line)}\n" for line in lines) + "exec sleep 30\n"
    behavior.write_text("#!/bin/sh\n" + body, encoding="utf-8")
    monkeypatch.setenv("FAKE_QEMU_BEHAVIOR", str(behavior))


def _fixture(
    tmp_path: Path,
    monkeypatch,
    *,
    target_name: str = "fixture_arm32",
    arch: str = "arm32",
    protocol: str = "elf_direct",
    board: str = "fixture_board",
    backend: str = "qemu",
    extra_args=None,
    required=None,
    artifact_arch=(1, 40),
    with_build: bool = True,
    with_artifact: bool = True,
    with_manifest: bool = False,
    target_mtime: float = 1_000_000.0,
    artifact_mtime: float = 1_001_000.0,
) -> dict:
    repo = tmp_path / "repo"
    repo.mkdir(parents=True)
    qemu_subdir = "qemu" if backend in ("qemu", "unknown") else "renode"
    target_yaml = repo / "delivery" / "targets" / qemu_subdir / f"{target_name}.yaml"
    target_yaml.parent.mkdir(parents=True, exist_ok=True)
    target_data = {
        "name": target_name,
        "kind": "qemu_target" if backend != "renode" else "renode_target",
        "arch": arch,
        "board": board,
        "device_profile": "rtos",
        "personality_profile": "native",
        "execution_profile": "rt",
        "userspace": {"runtime_model": "static"},
        "build": {
            "cmake_preset": "fixture-preset",
            "cmake_defs": {
                "BHARAT_ARCH_FAMILY": {"arm32": "ARM32", "riscv32": "RISCV32"}.get(arch, arch.upper())
            },
        },
        "kernel": {"canonical_artifacts": {"elf": "kernel/kernel.elf"}},
        "boot": {"protocol": protocol, "artifact_format": "elf"},
        "package": {"transforms": []},
        "run": {
            "backend": backend,
            "machine": "fixture-machine",
            "memory": "256M",
            "nographic": True,
            "serial": ["stdio"],
            "boot_artifact": "kernel/kernel.elf",
            "extra_args": list(extra_args or []),
        },
    }
    import yaml

    target_yaml.write_text(yaml.safe_dump(target_data, sort_keys=False), encoding="utf-8")
    os.utime(target_yaml, (target_mtime, target_mtime))

    if with_manifest:
        board_dir = repo / "platform" / "boards" / board
        board_dir.mkdir(parents=True)
        shutil.copy(
            REPO_ROOT / "platform/boards/stm32f407_discovery/board.yaml",
            board_dir / "board.yaml",
        )
        schema_dir = repo / "tools" / "schemas"
        schema_dir.mkdir(parents=True)
        shutil.copy(
            REPO_ROOT / "tools/schemas/board.schema.yaml",
            schema_dir / "board.schema.yaml",
        )

    _write_contract(repo, target_name, DEFAULT_MARKERS if required is None else required)

    build_dir = repo / "build" / "fixture-preset"
    manifest_dir = build_dir / "manifests"
    kernel_elf = build_dir / "kernel" / "kernel.elf"
    if with_build:
        manifest_dir.mkdir(parents=True, exist_ok=True)
        if with_artifact:
            _write_elf(kernel_elf, artifact_arch[0], artifact_arch[1])
            os.utime(kernel_elf, (artifact_mtime, artifact_mtime))
        build_manifest = manifest_dir / "build-manifest.json"
        build_manifest.write_text(
            json.dumps(
                {
                    "target_name": target_name,
                    "build_dir": str(build_dir),
                    "artifacts": [
                        {"kind": "kernel_elf", "path": str(kernel_elf), "producer": "fixture"}
                    ],
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        os.utime(build_manifest, (artifact_mtime, artifact_mtime))
        run_manifest = manifest_dir / "run-manifest.json"
        run_manifest.write_text(
            json.dumps(
                {
                    "target_name": target_name,
                    "arch": arch,
                    "board": board,
                    "runner_type": backend,
                    "run_config": target_data["run"] | {"smp": 1, "reboot_policy": "stop"},
                    "artifacts": {
                        "boot_artifact": str(kernel_elf),
                        "canonical_elf": str(kernel_elf),
                    },
                    "boot_contract": {
                        "protocol": protocol,
                        "cmdline": None,
                        "dtb": {"mode": "qemu_generated", "required": False, "path": ""},
                    },
                },
                indent=2,
            ),
            encoding="utf-8",
        )
        os.utime(run_manifest, (artifact_mtime, artifact_mtime))

    bindir = tmp_path / "bin"
    qemu_name = qualify.QEMU_BY_ARCH.get(arch, f"qemu-system-{arch}")
    _make_fake_qemu(bindir, qemu_name)
    monkeypatch.setenv("PATH", f"{bindir}{os.pathsep}{os.environ.get('PATH', '')}")
    _set_behavior(tmp_path, monkeypatch, DEFAULT_MARKERS, exit_code=0, sleep_after=True)

    return {
        "repo": repo,
        "target_name": target_name,
        "target_yaml": target_yaml,
        "kernel_elf": kernel_elf,
        "manifest_dir": manifest_dir,
    }


def _checks(report_target):
    return {check["name"]: check for check in report_target["checks"]}


def test_successful_board_and_target_discovery():
    catalogue = qualify.load_board_catalogue(REPO_ROOT)
    boards = qualify.discovered_boards_summary(catalogue)
    board_ids = {b["board_id"] for b in boards}
    assert {"qemu-virt-arm32", "virt", "mps3-an536", "stm32f407_discovery"}.issubset(board_ids)

    targets = qualify.discover_board_targets(REPO_ROOT, catalogue)
    names = {t["name"] for t in targets}
    assert "arm32_rtos_mpu_headless" in names
    assert "riscv32_rtos_mpu_headless" in names

    arm32_qemu = qualify.select_targets(
        REPO_ROOT, catalogue, arch="arm32", simulator="qemu", target_names=["arm32_rtos_mpu_headless"]
    )
    assert [t["name"] for t in arm32_qemu] == ["arm32_rtos_mpu_headless"]
    rv32 = qualify.select_targets(
        REPO_ROOT, catalogue, arch="riscv32", simulator="qemu", target_names=["riscv32_rtos_mpu_headless"]
    )
    assert [t["name"] for t in rv32] == ["riscv32_rtos_mpu_headless"]


def test_discovery_respects_architecture_and_simulator_filters():
    catalogue = qualify.load_board_catalogue(REPO_ROOT)
    filtered = qualify.select_targets(REPO_ROOT, catalogue, arch="arm64", simulator="qemu")
    assert filtered
    assert all(t["arch"] == "arm64" for t in filtered)
    assert all(t["simulator"] == "qemu" for t in filtered)
    assert all("delivery/targets/qemu/" in t["rel"] for t in filtered)


def test_unsupported_board_is_rejected(tmp_path, monkeypatch, capsys):
    fx = _fixture(tmp_path, monkeypatch)
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx["repo"])
    rc = board_cmd.run(["qualify", "--board", "no_such_board", "--format", "json"])
    assert rc == 1
    payload = json.loads(capsys.readouterr().out)
    assert "Unsupported or unknown board" in payload["error"]
    assert payload["targets"] == []


def test_unknown_simulator_reports_failure_and_blocks_downstream(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, backend="mystery")
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0],
        catalogue,
        fx["repo"],
    )
    checks = _checks(report)
    assert checks["emulator_launch"]["status"] == "FAIL"
    assert "Unsupported simulator backend 'mystery'" in checks["emulator_launch"]["detail"]
    for name in (
        "kernel_boot",
        "console_readiness",
        "timer_evidence",
        "interrupt_evidence",
        "device_runtime_evidence",
    ):
        assert checks[name]["status"] == "NOT_RUN"
    assert report["status"] == "FAIL"


def test_unknown_simulator_cli_filter_returns_error(tmp_path, monkeypatch, capsys):
    fx = _fixture(tmp_path, monkeypatch)
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx["repo"])
    rc = board_cmd.run(["qualify", "--simulator", "not-a-simulator", "--format", "json"])
    assert rc == 1
    payload = json.loads(capsys.readouterr().out)
    assert "No supported qualification targets matched" in payload["error"]


def test_missing_firmware_is_blocked(tmp_path, monkeypatch):
    monkeypatch.setattr(qualify, "OPENSBI_DEFAULT_PATHS", {})
    fx = _fixture(tmp_path, monkeypatch, arch="riscv32", protocol="opensbi_payload", artifact_arch=(1, 243))
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["artifact_verification"]["status"] == "PASS"
    assert checks["emulator_launch"]["status"] == "BLOCKED"
    assert "Missing OpenSBI firmware" in checks["emulator_launch"]["detail"]
    assert checks["kernel_boot"]["status"] == "NOT_RUN"
    assert report["status"] == "BLOCKED"


def test_missing_build_artifacts_are_blocked(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, with_build=False)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["build_verification"]["status"] == "BLOCKED"
    assert "Missing build outputs" in checks["build_verification"]["detail"]
    assert checks["artifact_verification"]["status"] == "NOT_RUN"
    assert checks["emulator_launch"]["status"] == "NOT_RUN"
    assert checks["kernel_boot"]["status"] == "NOT_RUN"
    assert report["status"] == "BLOCKED"


def test_missing_referenced_artifact_fails_verification(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, with_artifact=False)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["build_verification"]["status"] == "PASS"
    assert checks["artifact_verification"]["status"] == "FAIL"
    assert "Artifact missing" in checks["artifact_verification"]["detail"]
    assert checks["emulator_launch"]["status"] == "NOT_RUN"
    assert report["status"] == "FAIL"


def test_stale_artifact_fails_build_verification(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, target_mtime=2_000_000.0, artifact_mtime=1_001_000.0)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["build_verification"]["status"] == "FAIL"
    assert "Stale" in checks["build_verification"]["detail"]
    assert checks["artifact_verification"]["status"] == "NOT_RUN"
    assert report["status"] == "FAIL"


def test_incorrect_artifact_architecture_fails(tmp_path, monkeypatch):
    # AArch64 ELF header for an ARM32 target.
    fx = _fixture(tmp_path, monkeypatch, arch="arm32", artifact_arch=(2, 183))
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["artifact_verification"]["status"] == "FAIL"
    assert "does not match arm32" in checks["artifact_verification"]["detail"]
    assert checks["emulator_launch"]["status"] == "NOT_RUN"
    assert report["status"] == "FAIL"


def test_artifact_checksum_mismatch_fails(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0],
        catalogue,
        fx["repo"],
        expected_sha256="0" * 64,
    )
    checks = _checks(report)
    assert checks["artifact_verification"]["status"] == "FAIL"
    assert "checksum mismatch" in checks["artifact_verification"]["detail"].lower()
    assert checks["emulator_launch"]["status"] == "NOT_RUN"
    assert report["status"] == "FAIL"


def test_missing_required_boot_marker_fails(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch)
    _set_behavior(
        tmp_path,
        monkeypatch,
        ["BOOT: kernel_main reached", "RT_PROGRAMS: RUNNING", "RT_TIMER: ACTIVE", "RT_IRQ: ACTIVE"],
        exit_code=0,
    )
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    checks = _checks(report)
    assert checks["kernel_boot"]["status"] == "FAIL"
    assert "BOOT_HANDOFF: VALIDATED" in checks["kernel_boot"]["detail"]
    assert checks["console_readiness"]["status"] == "PASS"
    assert report["status"] == "FAIL"


def test_emulator_timeout_fails_and_marks_missing_markers(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch)
    _set_behavior(tmp_path, monkeypatch, ["BOOT: kernel_main reached"], sleep_after=True)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=0.3
    )
    checks = _checks(report)
    assert checks["emulator_launch"]["status"] == "PASS"
    assert checks["kernel_boot"]["status"] == "FAIL"
    assert "emulator timeout" in checks["kernel_boot"]["detail"]
    assert "timeout" in (report["failure_reason"] or "").lower()
    assert report["status"] == "FAIL"


def test_unexpected_emulator_exit_fails(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch)
    _set_behavior(tmp_path, monkeypatch, ["BOOT: kernel_main reached"], exit_code=2)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    checks = _checks(report)
    assert checks["emulator_launch"]["status"] == "PASS"
    assert checks["kernel_boot"]["status"] == "FAIL"
    assert "code 2" in checks["kernel_boot"]["detail"] or "exited unexpectedly" in checks["kernel_boot"]["detail"]
    assert "code 2" in (report["failure_reason"] or "")
    assert report["status"] == "FAIL"


def test_successful_partial_qualification_keeps_unexecuted_checks_not_run(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    checks = _checks(report)
    assert checks["manifest_validation"]["status"] == "NOT_RUN"
    assert checks["target_composition"]["status"] == "PASS"
    assert checks["build_verification"]["status"] == "PASS"
    assert checks["artifact_verification"]["status"] == "PASS"
    assert checks["emulator_launch"]["status"] == "PASS"
    assert checks["kernel_boot"]["status"] == "PASS"
    assert checks["console_readiness"]["status"] == "PASS"
    assert checks["timer_evidence"]["status"] == "PASS"
    assert checks["interrupt_evidence"]["status"] == "PASS"
    # No device-specific runtime marker exists in this target's contract.
    assert checks["device_runtime_evidence"]["status"] == "NOT_RUN"
    assert report["status"] == "PASS"
    assert report["partial"] is True
    assert report["serial_capture"]["path"].endswith("fixture_arm32.serial.log")
    # Emulator evidence must never claim physical hardware qualification.
    assert report["evidence_scope"] == qualify.EVIDENCE_SCOPE
    assert "EMULATOR_ONLY" in report["evidence_scope"]


def test_boot_marker_does_not_prove_timer_or_device_runtime(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, required=["BOOT: kernel_main reached"])
    _set_behavior(tmp_path, monkeypatch, ["BOOT: kernel_main reached"], sleep_after=True)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    checks = _checks(report)
    assert checks["kernel_boot"]["status"] == "PASS"
    assert checks["timer_evidence"]["status"] == "NOT_RUN"
    assert checks["interrupt_evidence"]["status"] == "NOT_RUN"
    assert checks["device_runtime_evidence"]["status"] == "NOT_RUN"
    assert checks["console_readiness"]["status"] == "NOT_RUN"


def test_device_runtime_marker_is_reported_separately(tmp_path, monkeypatch):
    required = list(DEFAULT_MARKERS) + ["[ECU_FAN] SCENARIO_COMPLETE: PASS"]
    fx = _fixture(
        tmp_path, monkeypatch, required=required, with_manifest=True, board="stm32f407_discovery"
    )
    _set_behavior(tmp_path, monkeypatch, required, sleep_after=True)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    checks = _checks(report)
    assert checks["device_runtime_evidence"]["status"] == "PASS"
    assert report["status"] == "PASS"
    assert report["partial"] is False


def test_board_manifest_validation_pass_and_fail_propagation(tmp_path, monkeypatch):
    fx = _fixture(tmp_path, monkeypatch, board="stm32f407_discovery", with_manifest=True)
    catalogue = qualify.load_board_catalogue(fx["repo"])
    pass_report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"], timeout=2
    )
    assert _checks(pass_report)["manifest_validation"]["status"] == "PASS"

    manifest_path = fx["repo"] / "platform" / "boards" / "stm32f407_discovery" / "board.yaml"
    text = manifest_path.read_text(encoding="utf-8")
    manifest_path.write_text(text.replace("cpu: cortex-m4", "cpu: cortex-a15"), encoding="utf-8")
    catalogue2 = qualify.load_board_catalogue(fx["repo"])
    fail_report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue2)[0], catalogue2, fx["repo"], timeout=2
    )
    checks = _checks(fail_report)
    assert checks["manifest_validation"]["status"] == "FAIL"
    assert "CPU and compiler ABI compatible" in checks["manifest_validation"]["detail"]
    assert fail_report["status"] == "FAIL"


def test_deterministic_json_report_and_report_file(tmp_path, monkeypatch, capsys):
    fx = _fixture(tmp_path, monkeypatch)
    report_path = tmp_path / "evidence" / "qualification.json"
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx["repo"])
    argv = [
        "qualify",
        "--target",
        fx["target_name"],
        "--format",
        "json",
        "--report",
        str(report_path),
    ]
    rc1 = board_cmd.run(argv)
    out1 = capsys.readouterr().out
    assert rc1 == 0
    first = report_path.read_text(encoding="utf-8")
    assert first == out1

    # Snapshot the serial log mtime-independent bytes, then run again.
    rc2 = board_cmd.run(argv)
    out2 = capsys.readouterr().out
    assert rc2 == 0
    second = report_path.read_text(encoding="utf-8")
    assert second == out2
    assert json.loads(second) == json.loads(first)
    assert second == first


def test_renode_missing_is_blocked(tmp_path, monkeypatch):
    monkeypatch.setattr(qualify, "find_renode_executable", lambda: None)
    fx = _fixture(tmp_path, monkeypatch, backend="renode")
    catalogue = qualify.load_board_catalogue(fx["repo"])
    report = qualify.qualify_target(
        qualify.discover_board_targets(fx["repo"], catalogue)[0], catalogue, fx["repo"]
    )
    checks = _checks(report)
    assert checks["emulator_launch"]["status"] == "BLOCKED"
    assert "Renode executable not found" in checks["emulator_launch"]["detail"]
    assert checks["kernel_boot"]["status"] == "NOT_RUN"
    assert report["status"] == "BLOCKED"


def test_cli_failure_and_blocked_exit_codes(tmp_path, monkeypatch, capsys):
    # Successful partial qualification exits 0.
    fx = _fixture(tmp_path, monkeypatch)
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx["repo"])
    assert board_cmd.run(["qualify", "--target", fx["target_name"], "--format", "json"]) == 0
    capsys.readouterr()

    # Blocked build outputs exit 3.
    fx_blocked = _fixture(tmp_path / "blocked", monkeypatch, with_build=False)
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx_blocked["repo"])
    assert board_cmd.run(["qualify", "--target", fx_blocked["target_name"], "--format", "json"]) == 3
    capsys.readouterr()

    # Artifact architecture failure exits 1.
    fx_fail = _fixture(tmp_path / "failed", monkeypatch, artifact_arch=(2, 183))
    monkeypatch.setattr(board_cmd, "REPO_ROOT", fx_fail["repo"])
    assert board_cmd.run(["qualify", "--target", fx_fail["target_name"], "--format", "json"]) == 1
    capsys.readouterr()
