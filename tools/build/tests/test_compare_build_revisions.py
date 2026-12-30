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


def test_qualification_exit_codes_keep_report_only_non_failing():
    assert revisions._exit_code("REPORT_ONLY") == 0
    assert revisions._exit_code("PASS") == 0
    assert revisions._exit_code("FAIL") == 1
    assert revisions._exit_code("BLOCKED") == 2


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
