import json
import subprocess

from tools.build import compare_build_revisions as revisions


def test_normalized_evidence_digest_ignores_temporary_worktree_path(tmp_path):
    report_digests = []
    for name in ("worktree-a", "worktree-b"):
        worktree = tmp_path / name
        worktree.mkdir()
        report = tmp_path / f"{name}.json"
        report.write_text(
            json.dumps(
                {
                    "artifact": str(worktree / "build/kernel.elf"),
                    "revision": "a" * 40,
                }
            ),
            encoding="utf-8",
        )
        report_digests.append(revisions._normalized_evidence_sha256(report, worktree))

    assert report_digests[0] == report_digests[1]


def test_comparison_json_and_markdown_are_deterministic(tmp_path):
    first = tmp_path / "first.json"
    second = tmp_path / "second.json"
    revisions._write_json(first, {"z": 1, "a": {"b": 2}})
    revisions._write_json(second, {"a": {"b": 2}, "z": 1})
    result = {
        "status": "REPORT_ONLY",
        "target": "compact",
        "thresholds": {},
        "blocked": [],
    }
    reversed_result = {
        "blocked": [],
        "thresholds": {},
        "target": "compact",
        "status": "REPORT_ONLY",
    }

    assert first.read_text(encoding="utf-8") == second.read_text(encoding="utf-8")
    assert revisions._markdown(result) == revisions._markdown(reversed_result)


def test_qualification_exit_codes_keep_report_only_non_failing():
    assert revisions._exit_code("REPORT_ONLY") == 0
    assert revisions._exit_code("PASS") == 0
    assert revisions._exit_code("FAIL") == 1
    assert revisions._exit_code("BLOCKED") == 2


def test_missing_toolchain_classifies_build_as_blocked():
    assert revisions._build_failure_is_blocked("No CMAKE_C_COMPILER could be found")
    assert not revisions._build_failure_is_blocked("source compilation failed")


def test_smoke_evidence_requires_matching_revision_and_boot_markers(tmp_path):
    log = tmp_path / "boot.log"
    log.write_text("BOOT: success\n", encoding="utf-8")
    evidence_path = tmp_path / "evidence.json"
    evidence_path.write_text(
        json.dumps(
            {
                "git_sha": "a" * 40,
                "target_name": "compact",
                "build_result": "PASS",
                "package_result": "PASS",
                "runtime_result": "PASS",
                "final_classification": "PASS",
                "qemu_version": "QEMU 8.2.2",
                "required_markers": ["BOOT: success"],
                "observed_markers": ["BOOT: success"],
                "online_cpu_count": 1,
                "log_artifact_path": str(log),
            }
        ),
        encoding="utf-8",
    )

    result = revisions._validate_smoke_evidence(evidence_path, "a" * 40, "compact")

    assert result["status"] == "PASS"
    assert result["required_marker_count"] == 1
    assert result["qemu_version"] == "QEMU 8.2.2"


def test_stale_smoke_evidence_is_blocked(tmp_path):
    evidence_path = tmp_path / "evidence.json"
    evidence_path.write_text("{}", encoding="utf-8")

    try:
        revisions._validate_smoke_evidence(evidence_path, "a" * 40, "compact")
    except revisions.QualificationBlocked as exc:
        assert "revision or target" in str(exc)
    else:
        raise AssertionError("Mismatched smoke evidence was accepted")


def test_comparison_markdown_labels_unavailable_capacity_as_unknown():
    resources = {
        "metrics": {},
        "artifacts": {
            "boot_program": {
                "status": "NOT_CONFIGURED",
                "artifact_size_bytes": 4,
                "aligned_artifact_bytes": None,
                "slot_capacity_bytes": None,
                "remaining_headroom_bytes": None,
            }
        },
    }

    markdown = revisions._markdown(
        {
            "status": "REPORT_ONLY",
            "baseline_resources": resources,
            "candidate_resources": resources,
        }
    )

    assert "4 bytes file size, unknown bytes aligned" in markdown
    assert "None bytes" not in markdown


def _repository(path):
    subprocess.run(["git", "init", "-q", str(path)], check=True)
    subprocess.run(
        ["git", "-C", str(path), "config", "user.email", "test@example.invalid"],
        check=True,
    )
    subprocess.run(
        ["git", "-C", str(path), "config", "user.name", "Test"],
        check=True,
    )
    (path / "tracked.txt").write_text("fixture\n", encoding="utf-8")
    subprocess.run(["git", "-C", str(path), "add", "tracked.txt"], check=True)
    subprocess.run(["git", "-C", str(path), "commit", "-qm", "fixture"], check=True)
    return subprocess.check_output(
        ["git", "-C", str(path), "rev-parse", "HEAD"], text=True
    ).strip()


def test_identical_revisions_are_blocked_without_creating_worktrees(tmp_path, monkeypatch):
    repo = tmp_path / "repo"
    repo.mkdir()
    revision = _repository(repo)
    monkeypatch.setattr(revisions, "REPO_ROOT", repo)
    output = tmp_path / "report"

    status = revisions.main(
        [
            "--baseline-revision",
            revision,
            "--candidate-revision",
            revision,
            "--target",
            "riscv32_rtos_mpu_small_headless",
            "--output-dir",
            str(output),
        ]
    )

    assert status == 2
    result = json.loads((output / "comparison.json").read_text(encoding="utf-8"))
    assert result["status"] == "BLOCKED"
    assert "must be different" in result["blocked"][0]
    worktrees = subprocess.check_output(
        ["git", "-C", str(repo), "worktree", "list", "--porcelain"],
        text=True,
    )
    assert worktrees.count("worktree ") == 1


def test_invalid_revision_returns_blocked_output(tmp_path, monkeypatch):
    repo = tmp_path / "repo"
    repo.mkdir()
    _repository(repo)
    monkeypatch.setattr(revisions, "REPO_ROOT", repo)
    output = tmp_path / "report"

    status = revisions.main(
        [
            "--baseline-revision",
            "missing-ref",
            "--candidate-revision",
            "HEAD",
            "--target",
            "riscv32_rtos_mpu_small_headless",
            "--output-dir",
            str(output),
        ]
    )

    assert status == 2
    result = json.loads((output / "comparison.json").read_text(encoding="utf-8"))
    assert result["status"] == "BLOCKED"
