"""Tests for the agent verifier's verdict and the context map linter."""

import pytest

from tools.agents import check_agent_config, context_pack, verify
from tools.agents.verify import check_cross_core_modified, overall_verdict


@pytest.mark.parametrize("statuses, code", [
    (["PASS", "PASS"], 0),
    (["PASS", "SKIPPED"], 0),
    (["PASS", "BLOCKED"], 2),
    (["BLOCKED", "FAIL"], 1),
    (["PASS", "TIMEOUT"], 1),
    (["PASS", "ERROR"], 1),
    (["SKIPPED"], 2),
    ([], 2),
])
def test_only_executed_gates_can_pass(statuses, code):
    assert overall_verdict(statuses)[1] == code


def test_host_tests_are_blocked_on_native_windows(monkeypatch, capsys):
    monkeypatch.setattr(verify, "run_command", lambda *args, **kwargs: ("PASS", "", 0))
    monkeypatch.setattr("sys.platform", "win32")
    monkeypatch.setattr("sys.argv", ["verify.py", "--host-tests"])
    with pytest.raises(SystemExit) as stopped:
        verify.main()
    assert stopped.value.code == 2
    assert "run in WSL2" in capsys.readouterr().out


def test_cross_core_paths_require_the_smp_gate():
    assert check_cross_core_modified(["core/kernel/src/sched/sched_core.c"])
    assert check_cross_core_modified(["core\\arch\\arm\\arm64\\boot_psci.c"])
    assert not check_cross_core_modified(["core/services/netmgr/main.c", "docs/README.md"])


def test_linter_rejects_invented_tests_and_markers(tmp_path, monkeypatch):
    bad = tmp_path / "context_map.yaml"
    bad.write_text("area:\n  tests: [test_that_was_never_written]\n"
                   "  runtime_markers: [MARKER_NOBODY_EMITS]\n")
    monkeypatch.setattr(check_agent_config, "CONTEXT_MAP_PATH", bad)
    assert len(check_agent_config.check_context_map_evidence()) == 2


def test_skill_frontmatter_without_pyyaml(tmp_path, monkeypatch):
    skills = tmp_path / "skills"
    valid = skills / "example-skill"
    valid.mkdir(parents=True)
    (valid / "SKILL.md").write_text(
        "---\nname: example-skill\ndescription: A valid skill description.\n---\n# Example\n",
        encoding="utf-8",
    )
    monkeypatch.setattr(check_agent_config, "SKILLS_DIR", skills)
    monkeypatch.setattr(check_agent_config, "yaml", None)
    assert check_agent_config.check_skill_frontmatter() == []


def test_skill_frontmatter_without_pyyaml_still_rejects_missing_fields(
        tmp_path, monkeypatch):
    skills = tmp_path / "skills"
    invalid = skills / "example-skill"
    invalid.mkdir(parents=True)
    (invalid / "SKILL.md").write_text(
        "---\nname: wrong-name\ndescription:\n---\n# Example\n",
        encoding="utf-8",
    )
    monkeypatch.setattr(check_agent_config, "SKILLS_DIR", skills)
    monkeypatch.setattr(check_agent_config, "yaml", None)
    errors = check_agent_config.check_skill_frontmatter()
    assert any("name mismatch" in error for error in errors)
    assert any("missing 'description'" in error for error in errors)


def test_undeclared_maturity_is_not_reported_as_verified():
    result = context_pack.find_maturity_for_area("nothing", {"sources": []}, {"implementations": []})
    assert result["maturity"] == "UNDECLARED"
