"""Tests for the agent verifier's verdict and the context map linter."""

import pytest

from tools.agents import check_agent_config, context_pack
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


def test_undeclared_maturity_is_not_reported_as_verified():
    result = context_pack.find_maturity_for_area("nothing", {"sources": []}, {"implementations": []})
    assert result["maturity"] == "UNDECLARED"
