"""Synthetic host fixtures for Gate 4 qualification report generation."""

from __future__ import annotations

import json
import shutil
import subprocess
from html.parser import HTMLParser
from pathlib import Path

import yaml

from tools.qualification import report


REVISION = "a" * 40


class DocumentParser(HTMLParser):
    def __init__(self) -> None:
        super().__init__()
        self.tags = []

    def handle_starttag(self, tag, attrs):
        self.tags.append(tag)


def _write_json(path: Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


def _target(root: Path, name: str, arch: str = "riscv32", cpus: int = 1) -> str:
    relative = f"delivery/targets/qemu/{name}.yaml"
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        yaml.safe_dump(
            {
                "name": name,
                "arch": arch,
                "board": "virt",
                "device_profile": "rtos",
                "personality_profile": "native",
                "execution_profile": "rt",
                "build": {
                    "cmake_defs": {
                        "BHARAT_PROFILE_MPU_ONLY": "ON",
                        "BHARAT_PROFILE_MMU_LITE": "OFF",
                        "BHARAT_PROFILE_MMU_FULL": "OFF",
                    }
                },
                "run": {"smp": cpus, "required_online_cpus": cpus if cpus > 1 else None},
            }
        ),
        encoding="utf-8",
    )
    return relative


def _fixture_repo(tmp_path: Path, *, cpus: int = 1) -> tuple[Path, list[str]]:
    root = tmp_path / "repo"
    targets = [
        _target(root, "riscv32_mpu_target", cpus=cpus),
        _target(root, "x86_64_target", "x86_64"),
        _target(root, "arm64_pr_target", "arm64"),
    ]
    (root / "quality/ci").mkdir(parents=True)
    (root / "quality/ci/nightly-qualification-targets.yaml").write_text(
        yaml.safe_dump({"targets": targets[:2]}), encoding="utf-8"
    )
    (root / "quality/ci/pr-fast-targets.yaml").write_text(
        yaml.safe_dump({"targets": [targets[0], targets[2]]}), encoding="utf-8"
    )
    return root, targets


def _footprint(
    target: str,
    revision: str = REVISION,
    *,
    arch: str = "riscv32",
    cpus: int = 1,
    compiler: str = "clang 18",
) -> dict:
    return {
        "target": target,
        "arch": arch,
        "status": "REPORT_ONLY",
        "provenance": {"revision": revision},
        "elf_measurement": {
            "architecture": arch,
            "sha256": "b" * 64,
            "packaged_file_bytes": 1000,
            "flash_storage_bytes": 1000,
            "physically_occupied_ram_bytes": 800,
            "static_lower_bound_ram_bytes": 900,
            "observed_runtime_allocations": None,
            "sections_breakdown": {
                "text_bytes": 400,
                "rodata_bytes": 100,
                "data_bytes": 100,
                "bss_bytes": 200,
            },
            "configured_reservations": {
                "per_cpu_storage_bytes": None,
                "kernel_stack_bytes": None,
                "heap_reservation_bytes": None,
                "boot_modules_bytes": 0,
                "dma_reserved_bytes": None,
                "firmware_reserved_bytes": None,
            },
            "configuration": {
                "board": "virt",
                "target": target,
                "memory_profile": "MPU_ONLY",
                "personality_profile": "native",
                "cpu_count": cpus,
                "compiler": compiler,
                "toolchain": "riscv32-elf.cmake sha256:fixture",
                "build_options": {"CMAKE_BUILD_TYPE": "Release"},
            },
        },
    }


def _qemu_evidence(target: str, revision: str = REVISION, cpus: int = 1) -> dict:
    arch = "x86_64" if target.startswith("x86_64") else "riscv32"
    return {
        "git_sha": revision,
        "target_name": target,
        "architecture": arch,
        "qemu_version": "QEMU 9.0.0",
        "requested_cpu_count": cpus,
        "online_cpu_count": cpus,
        "final_classification": "PASS",
        "required_markers": ["BOOT: success"],
        "observed_markers": ["BOOT: success"],
    }


def _stage_target(
    artifacts: Path,
    target: str,
    *,
    revision: str = REVISION,
    cpus: int = 1,
    result: str = "PASS",
    malformed_qemu: bool = False,
) -> Path:
    directory = artifacts / f"gate4-evidence-qemu-{target}"
    directory.mkdir(parents=True, exist_ok=True)
    _write_json(
        directory / "job-evidence.json",
        {
            "job": "qualification-qemu",
            "result": result,
            "revision": revision,
            "target_name": target,
            "target_yaml": f"delivery/targets/qemu/{target}.yaml",
        },
    )
    if malformed_qemu:
        (directory / "qemu-evidence.json").write_text("{malformed", encoding="utf-8")
    else:
        _write_json(directory / "qemu-evidence.json", _qemu_evidence(target, revision, cpus))
    (directory / "boot.log").write_text(
        "SMP_FAILED_MASK: 0000000000000000\n", encoding="utf-8"
    )
    arch = "x86_64" if target.startswith("x86_64") else "riscv32"
    _write_json(
        directory / "footprint-report.json",
        _footprint(target, revision, arch=arch, cpus=cpus),
    )
    _write_json(
        directory / "run-manifest.json",
        {"boot_image_validation": {"status": "PASS", "remaining_headroom_bytes": 512}},
    )
    _write_json(
        directory / "product-resource-report.json",
        {
            "status": "REPORT_ONLY",
            "target": target,
            "architecture": arch,
            "revision": revision,
            "metrics": {
                "configured_run_ram_bytes": 4096,
                "region_ram_capacity_bytes": 4096,
                "flash_capacity_bytes": None,
                "ram_headroom_bytes": 3296,
                "flash_headroom_bytes": None,
                "per_cpu_storage_bytes": None,
            },
            "artifacts": {
                "boot_program": {
                    "status": "PASS",
                    "remaining_headroom_bytes": 512,
                }
            },
        },
    )
    return directory


def _stage_gate_jobs(artifacts: Path, *, result: str = "PASS", hmem: str = "PASS") -> None:
    values = {
        "reproducibility-check": {"reproducibility": result},
        "performance-gate": {"hmem": hmem, "smp": result},
        "host-sanitizers-and-valgrind": {"asan": result, "valgrind": result},
    }
    for job, steps in values.items():
        directory = artifacts / f"gate4-evidence-{job}"
        directory.mkdir(parents=True, exist_ok=True)
        _write_json(
            directory / "job-evidence.json",
            {"job": job, "result": result, "steps": steps, "revision": REVISION},
        )
        if job == "reproducibility-check":
            _write_json(
                directory / "reproducibility.json",
                {
                    "status": result,
                    "artifacts": [
                        {"build": "build_a", "sha256": "c" * 64},
                        {"build": "build_b", "sha256": "c" * 64},
                    ],
                },
            )
        elif job == "performance-gate":
            _write_json(directory / "hmem_bench.json", {"results": []})
            _write_json(
                directory / "smp_bench.json", {"commit": REVISION, "results": []}
            )
        elif job == "host-sanitizers-and-valgrind":
            suite = '<testsuite tests="4" failures="0" errors="0" skipped="0" time="1.25"/>'
            (directory / "asan-results.xml").write_text(suite, encoding="utf-8")
            (directory / "valgrind-results.xml").write_text(suite, encoding="utf-8")


def _make_success_fixture(tmp_path: Path) -> tuple[Path, Path, Path]:
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)
    return repo, artifacts, tmp_path / "output"


def _metadata(**overrides):
    result = {
        "run_id": "123",
        "run_attempt": "1",
        "branch": "developer",
        "revision": REVISION,
        "started_at": "2026-01-02T03:04:05Z",
        "duration_seconds": 10,
        "evidence_origin": "synthetic host-test fixtures",
    }
    result.update(overrides)
    return result


def test_complete_success_builds_deterministic_standalone_reports(tmp_path):
    repo, artifacts, output = _make_success_fixture(tmp_path)

    first = report.generate(repo, artifacts, output, _metadata())
    first_json = (output / "qualification-report.json").read_bytes()
    second = report.generate(repo, artifacts, output, _metadata())

    assert first["overall_status"] == "PASS"
    assert second["overall_status"] == "PASS"
    assert first["expected_target_count"] == 2
    assert first["observed_target_count"] == 2
    assert first["coverage"]["memory_profile"][0]["name"] == "MPU"
    assert first_json == (output / "qualification-report.json").read_bytes()
    riscv = next(
        row for row in first["coverage"]["targets"]
        if row["target_name"] == "riscv32_mpu_target"
    )
    assert riscv["resource_usage"]["per_cpu_storage_bytes"] is None

    html_path = output / "qualification-report.html"
    parser = DocumentParser()
    parser.feed(html_path.read_text(encoding="utf-8"))
    assert "table" in parser.tags
    assert "script" not in parser.tags
    html_text = html_path.read_text(encoding="utf-8")
    assert "https://" not in html_text
    assert (output / "qualification-summary.json").is_file()
    assert (output / "site/index.html").is_file()
    assert "Qualification history" in (output / "site/index.html").read_text(
        encoding="utf-8"
    )
    assert "Qualification summary" in report._actions_summary(first)


def test_failed_qemu_target_is_reported_without_blocking_report_generation(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target", result="FAIL")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    assert generated["overall_status"] == "FAIL"
    failed = next(row for row in generated["coverage"]["targets"] if row["status"] == "FAIL")
    assert failed["target_name"] == "riscv32_mpu_target"
    assert (tmp_path / "out/qualification-report.html").is_file()


def test_missing_target_artifact_and_missing_job_are_blocked(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    assert generated["overall_status"] == "BLOCKED"
    assert generated["observed_target_count"] == 0
    assert generated["counts"]["BLOCKED"] >= 3


def test_duplicate_target_evidence_is_blocked(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    shutil.copytree(
        artifacts / "gate4-evidence-qemu-riscv32_mpu_target",
        artifacts / "gate4-evidence-qemu-duplicate",
    )
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    row = next(item for item in generated["coverage"]["targets"] if item["target_name"] == "riscv32_mpu_target")
    assert row["status"] == "BLOCKED"
    assert any("Duplicate" in issue for issue in row["limitations"])


def test_symlinked_artifact_is_not_copied_into_report(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)
    host = artifacts / "gate4-evidence-host-sanitizers-and-valgrind"
    (host / "external.log").symlink_to(tmp_path / "outside.log")
    (tmp_path / "outside.log").write_text("private fixture", encoding="utf-8")

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    assert generated["overall_status"] == "BLOCKED"
    assert any("symlinked evidence" in item for item in generated["limitations"])
    assert not (tmp_path / "out/evidence/gate4-evidence-host-sanitizers-and-valgrind").exists()
    assert "private fixture" not in (tmp_path / "out/qualification-report.html").read_text(
        encoding="utf-8"
    )


def test_malformed_and_stale_qemu_evidence_cannot_pass(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target", malformed_qemu=True)
    _stage_target(artifacts, "x86_64_target", revision="d" * 40)
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    rows = {item["target_name"]: item for item in generated["coverage"]["targets"]}
    assert rows["riscv32_mpu_target"]["status"] == "BLOCKED"
    assert rows["x86_64_target"]["status"] == "BLOCKED"


def test_missing_or_unknown_resource_measurements_block_target(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    missing = _stage_target(artifacts, "riscv32_mpu_target")
    footprint_path = missing / "footprint-report.json"
    footprint = json.loads(footprint_path.read_text())
    del footprint["elf_measurement"]["sections_breakdown"]["text_bytes"]
    _write_json(footprint_path, footprint)
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())
    row = next(
        item
        for item in generated["coverage"]["targets"]
        if item["target_name"] == "riscv32_mpu_target"
    )

    assert row["status"] == "BLOCKED"
    assert any("measurements are unknown" in issue for issue in row["limitations"])
    assert generated["overall_status"] == "BLOCKED"


def test_unverified_footprint_budget_is_report_only_not_an_invented_pass(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    directory = _stage_target(artifacts, "riscv32_mpu_target")
    footprint_path = directory / "footprint-report.json"
    footprint = json.loads(footprint_path.read_text())
    footprint["status"] = "NOT_VERIFIED"
    _write_json(footprint_path, footprint)
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())
    row = next(
        item
        for item in generated["coverage"]["targets"]
        if item["target_name"] == "riscv32_mpu_target"
    )

    assert row["status"] == "PASS"
    assert row["resource_usage"]["status"] == "REPORT_ONLY"
    assert any("budget was not verified" in issue for issue in row["limitations"])


def test_single_cpu_target_does_not_claim_smp_failure_qualification(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())
    row = next(
        item
        for item in generated["coverage"]["targets"]
        if item["target_name"] == "riscv32_mpu_target"
    )
    assert row["smp_failure_status"] == "NOT_RUN"
    assert not any(
        check["name"] == "smp-failed-mask:riscv32_mpu_target"
        for check in generated["checks"]
    )


def test_requested_and_observed_cpu_mismatch_fails_target(tmp_path):
    repo, _paths = _fixture_repo(tmp_path, cpus=2)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target", cpus=1)
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())
    row = next(item for item in generated["coverage"]["targets"] if item["target_name"] == "riscv32_mpu_target")

    assert generated["overall_status"] == "FAIL"
    assert row["cpu_status"] == "FAIL"


def test_failed_mandatory_job_and_skipped_required_test_are_not_pass(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)
    host = artifacts / "gate4-evidence-host-sanitizers-and-valgrind" / "job-evidence.json"
    job = json.loads(host.read_text())
    job["result"] = "FAIL"
    job["steps"]["valgrind"] = "NOT_RUN"
    _write_json(host, job)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())

    assert generated["overall_status"] == "FAIL"
    checks = {item["name"]: item for item in generated["checks"]}
    assert checks["valgrind"]["status"] == "BLOCKED"
    assert checks["asan"]["status"] == "FAIL"


def test_failed_workflow_job_stays_failed_when_its_artifact_is_missing(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    generated = report.generate(
        repo,
        artifacts,
        tmp_path / "out",
        _metadata(workflow_results={"performance-gate": "failure"}),
    )

    check = next(
        item
        for item in generated["checks"]
        if item["name"] == "workflow:performance-gate"
    )
    assert check["status"] == "FAIL"
    assert generated["overall_status"] == "FAIL"


def test_generate_cli_writes_outputs_and_preserves_workflow_results(tmp_path, monkeypatch):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    output = tmp_path / "out"
    github_output = tmp_path / "github-output"
    monkeypatch.setenv("GITHUB_OUTPUT", str(github_output))

    result = report.main(
        [
            "generate",
            "--repo-root",
            str(repo),
            "--artifacts",
            str(artifacts),
            "--output",
            str(output),
            "--run-id",
            "123",
            "--run-attempt",
            "1",
            "--branch",
            "developer",
            "--revision",
            REVISION,
            "--started-at",
            "2026-01-02T03:04:05Z",
            "--workflow-result",
            "performance-gate=failure",
        ]
    )

    assert result == 0
    assert json.loads((output / "qualification-report.json").read_text())[
        "overall_status"
    ] == "FAIL"
    assert "report_ready=true" in github_output.read_text()


def test_unavailable_previous_report_is_not_mislabeled_as_initial_baseline(
    tmp_path, monkeypatch
):
    results = [
        subprocess.CompletedProcess(
            ["gh", "run", "list"],
            0,
            stdout=json.dumps(
                [{"databaseId": 456, "headSha": "c" * 40, "createdAt": "2026-01-01"}]
            ),
            stderr="",
        ),
        subprocess.CompletedProcess(
            ["gh", "run", "download"], 1, stdout="", stderr="artifact unavailable"
        ),
    ]
    monkeypatch.setattr(report.subprocess, "run", lambda *args, **kwargs: results.pop(0))

    manifest = report.download_history(tmp_path / "history", "123", "owner/repo", 10)

    assert manifest["status"] == "BLOCKED"
    assert any("no retained report was downloadable" in reason for reason in manifest["reasons"])


def test_host_suite_with_only_skipped_tests_is_blocked(tmp_path):
    results = tmp_path / "asan-results.xml"
    results.write_text(
        '<testsuite tests="3" failures="0" errors="0" skipped="3" time="0"/>',
        encoding="utf-8",
    )
    assert report._read_test_results(results)["status"] == "BLOCKED"
    results.write_text(
        '<testsuite tests="4" failures="0" errors="0" skipped="1" time="1.25"/>',
        encoding="utf-8",
    )
    assert report._read_test_results(results)["status"] == "BLOCKED"


def test_historical_comparison_blocks_incompatible_builds_and_reports_initial_run(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    _stage_target(artifacts, "riscv32_mpu_target")
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)
    output = tmp_path / "current"
    initial = report.generate(repo, artifacts, output, _metadata())
    assert initial["historical_comparison"]["status"] == "INITIAL_BASELINE"

    previous = json.loads((output / "qualification-report.json").read_text())
    previous["run"]["revision"] = "e" * 40
    old_target = next(
        row for row in previous["coverage"]["targets"]
        if row["target_name"] == "riscv32_mpu_target"
    )
    old_target["qemu_version"] = "QEMU 9.0.0"
    old_target["resource_usage"]["configuration"]["compiler"] = "gcc 13"
    previous_path = tmp_path / "history/qualification-report.json"
    _write_json(previous_path, previous)

    compared = report.generate(
        repo, artifacts, tmp_path / "current2", _metadata(), previous_path
    )
    comparison = next(
        row for row in compared["historical_comparison"]["targets"]
        if row["target"] == "riscv32_mpu_target"
    )

    assert comparison["status"] == "BLOCKED"
    assert any("compiler mismatch" in item for item in comparison["blocked"])


def test_untrusted_boot_failure_text_is_escaped_in_html(tmp_path):
    repo, _paths = _fixture_repo(tmp_path)
    artifacts = tmp_path / "artifacts"
    artifacts.mkdir()
    bad = _stage_target(artifacts, "riscv32_mpu_target")
    evidence_path = bad / "qemu-evidence.json"
    evidence = json.loads(evidence_path.read_text())
    evidence["final_classification"] = "<script>alert(1)</script>"
    _write_json(evidence_path, evidence)
    _stage_target(artifacts, "x86_64_target")
    _stage_gate_jobs(artifacts)

    generated = report.generate(repo, artifacts, tmp_path / "out", _metadata())
    page = (tmp_path / "out/qualification-report.html").read_text(encoding="utf-8")

    assert generated["overall_status"] == "FAIL"
    assert "<script>alert(1)</script>" not in page
    assert "&lt;script&gt;alert(1)&lt;/script&gt;" in page


def test_emulator_and_benchmark_settings_gate_historical_comparison(tmp_path):
    current = tmp_path / "current"
    previous = tmp_path / "previous"
    for root in (current, previous):
        _write_json(
            root / "emulator-versions.json",
            {"qemu_versions": {"riscv32": "QEMU 9.0.0"}},
        )
        _write_json(
            root / "smp_bench.json",
            {
                "host": "x86_64",
                "instructions": False,
                "scope": "same-run",
                "results": [
                    {
                        "target": "riscv32_rtos_mpu_smp_bench",
                        "commit": REVISION,
                        "cpus": 4,
                        "boots": 2,
                        "operations": {
                            "kernel.ipc": {
                                "median_ns": 200,
                                "median_of_boots_ns": [190, 210],
                            }
                        },
                    }
                ],
            },
        )
    compared = report._bench_comparisons(current, previous)
    assert compared[0]["status"] == "REPORT_ONLY"
    assert compared[0]["operations"]["kernel.ipc"]["ratio"] == 1
    revision_mismatch = report._bench_comparisons(
        current, previous, REVISION, "e" * 40
    )
    assert revision_mismatch[0]["status"] == "BLOCKED"
    assert "commit" in revision_mismatch[0]["reason"]

    (current / "emulator-versions.json").write_text(
        json.dumps({"qemu_versions": {"riscv32": "QEMU 9.1.0"}}),
        encoding="utf-8",
    )
    incompatible = report._bench_comparisons(current, previous)
    assert incompatible[0]["status"] == "BLOCKED"
    assert "QEMU version" in incompatible[0]["reason"]
