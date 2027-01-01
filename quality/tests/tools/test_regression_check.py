"""Focused host-only tests for the offline performance regression checker.

All benchmark numbers in this file and in fixtures/performance_regression/ are
SYNTHETIC TEST VALUES. They are not Bharat-OS performance measurements. Where
possible the fixtures use the real report schema, config identifiers and
operation names produced by tools/bench/run_arch_comparison.py.
"""

from __future__ import annotations

import copy
import json
from pathlib import Path

import pytest

import tools.bench.regression_check as rc
from tools.bench.run_arch_comparison import (
    CONFIG_BY_ID,
    EXPECTED_LINUX_METRICS,
)
from tools.bench.run_bench_diff import compare as bench_diff_compare
from tools.bench.run_bench_diff import judge as bench_diff_judge
from tools.bench.run_bench_diff import ratio_of as bench_diff_ratio_of

REPO = Path(__file__).resolve().parents[3]
FIXTURES = Path(__file__).resolve().parent / "fixtures" / "performance_regression"
BASELINE_PATH = FIXTURES / "synthetic_arch_baseline.json"
SAME_PATH = FIXTURES / "synthetic_arch_candidate_same.json"
REGRESSION_PATH = FIXTURES / "synthetic_arch_candidate_regression.json"
POLICY_PATH = FIXTURES / "synthetic_policy.json"
EXAMPLE_POLICY_PATH = REPO / "quality/benchmarks/performance-regression-policy.example.json"

BASE = json.loads(BASELINE_PATH.read_text(encoding="utf-8"))
SYNTH_POLICY = json.loads(POLICY_PATH.read_text(encoding="utf-8"))
TARGET = "x86_64-mmu-full"
PHASE = "actual-linux"


def candidate() -> dict:
    doc = copy.deepcopy(BASE)
    doc["commit"] = "2" * 40
    return doc


def scope(doc: dict, phase: str = PHASE, target: str = TARGET) -> dict:
    section = {
        "actual-linux": "actual_linux",
        "native": "bharat_native",
        "bharat-linux": "bharat_linux_personality",
        "rtos": "rtos_comparison",
    }[phase]
    return doc[section][target]


def policy(**overrides) -> dict:
    doc = copy.deepcopy(SYNTH_POLICY)
    doc.update(overrides)
    return doc


def write_json(path: Path, value) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(value, str):
        path.write_text(value, encoding="utf-8")
    else:
        path.write_text(
            json.dumps(value, indent=2, allow_nan=True) + "\n", encoding="utf-8"
        )
    return path


def run_pair(
    tmp_path: Path,
    baseline: dict,
    cand: dict,
    policy_obj: dict | None = None,
    name: str = "case",
) -> tuple[dict, int]:
    baseline_path = write_json(tmp_path / f"{name}-baseline.json", baseline)
    cand_path = write_json(tmp_path / f"{name}-candidate.json", cand)
    policy_path = write_json(
        tmp_path / f"{name}-policy.json",
        policy_obj if policy_obj is not None else SYNTH_POLICY,
    )
    return rc.run_check(baseline_path, cand_path, policy_path)


def metric_record(
    report: dict, metric: str, *, phase: str = PHASE, target: str = TARGET
) -> dict:
    matches = [
        record for record in report["metrics"]
        if record["metric"] == metric
        and record["phase"] == phase
        and record["target"] == target
    ]
    assert len(matches) == 1, (metric, matches)
    return matches[0]


def findings(report: dict, category: str | None = None) -> list[dict]:
    items = report.get("scope_findings", [])
    if category is not None:
        items = [item for item in items if item["category"] == category]
    return items


def set_metric(
    doc: dict,
    name: str,
    value: float,
    *,
    per_boot: list | None = None,
    update_stats: bool = True,
    phase: str = PHASE,
) -> None:
    entry = scope(doc, phase)
    entry["metrics"][name] = value
    if update_stats:
        samples = per_boot if per_boot is not None else [value, value, value]
        clean = [item for item in samples if isinstance(item, (int, float)) and item == item]
        minimum = min(clean) if clean else value
        maximum = max(clean) if clean else value
        entry.setdefault("metric_stats", {})[name] = {
            "boots": len(samples),
            "min": minimum,
            "median": value,
            "p95": maximum,
            "p99": maximum,
            "max": maximum,
            "per_boot": samples,
        }


def add_flat_metric(doc: dict, name: str, value: float, unit: str | None = None) -> None:
    entry = scope(doc)
    entry["metrics"][name] = value
    if unit:
        entry.setdefault("units", {})[name] = unit


def test_successful_comparison_and_different_commits_allowed(tmp_path):
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), candidate(), name="pass")
    assert code == 0
    assert report["summary"]["overall_verdict"] == "PASS"
    assert report["summary"]["changed_commits"] is True
    assert report["summary"]["strict_blocking_findings"] == 0
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "PASS"
    assert record["comparison_mode"] == "boot_samples_noise_aware"
    assert record["reason"]
    assert any("offline" in note.lower() for note in report["limitations"])


def test_detected_performance_regression(tmp_path):
    cand = candidate()
    set_metric(cand, "syscall.getpid", 12.0, per_boot=[12.0, 12.0, 12.0])
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="regression")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "REGRESSION"
    assert record["absolute_change"] == pytest.approx(2.0)
    assert record["percentage_change"] == pytest.approx(20.0)
    assert report["summary"]["overall_verdict"] == "REGRESSION"
    assert code == 1
    assert any("run_bench_diff.judge" in item for item in [record["reason"]])


def test_performance_improvement(tmp_path):
    cand = candidate()
    set_metric(cand, "syscall.getpid", 8.0, per_boot=[8.0, 8.0, 8.0])
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="improved")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "IMPROVED"
    assert record["percentage_change"] == pytest.approx(-20.0)
    assert code == 0


def test_boundary_threshold_values(tmp_path):
    base = copy.deepcopy(BASE)
    for doc in (base, candidate()):
        scope(doc)["metric_stats"].pop("syscall.getpid", None)
    pol = policy(metrics={"syscall.getpid": {"max_regression_pct": 10.0}})

    cand_at = candidate()
    scope(cand_at)["metric_stats"].pop("syscall.getpid", None)
    set_metric(cand_at, "syscall.getpid", 11.0, update_stats=False)
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand_at, pol, name="boundary-at")
    assert metric_record(report, "syscall.getpid")["verdict"] == "REGRESSION"
    assert code == 1

    cand_below = candidate()
    scope(cand_below)["metric_stats"].pop("syscall.getpid", None)
    set_metric(cand_below, "syscall.getpid", 10.99, update_stats=False)
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand_below, pol, name="boundary-below")
    assert metric_record(report, "syscall.getpid")["verdict"] == "PASS"
    assert code == 0

    cand_imp = candidate()
    scope(cand_imp)["metric_stats"].pop("syscall.getpid", None)
    set_metric(cand_imp, "syscall.getpid", 9.0, update_stats=False)
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand_imp, pol, name="boundary-imp")
    assert metric_record(report, "syscall.getpid")["verdict"] == "IMPROVED"
    assert code == 0


def test_deleted_required_operation_prevents_false_pass(tmp_path):
    cand = candidate()
    entry = scope(cand)
    entry["metrics"].pop("syscall.getpid")
    entry["metric_stats"].pop("syscall.getpid")
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="deleted-required")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "MISSING_EVIDENCE"
    assert record["required"] is True
    assert "missing" in record["reason"].lower()
    assert report["summary"]["overall_verdict"] != "PASS"
    assert report["summary"]["strict_blocking_findings"] >= 1
    assert code == 1
    removed = [item["metric"] for item in report["removed_metrics"]]
    assert "syscall.getpid" in removed


def test_new_operation_only_in_candidate_is_reported(tmp_path):
    cand = candidate()
    add_flat_metric(cand, "new.operation", 5.0)
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="added")
    assert [item["metric"] for item in report["added_metrics"]] == ["new.operation"]
    record = metric_record(report, "new.operation")
    assert record["verdict"] == "NOT_MEASURED"
    assert record["required"] is False
    assert record["baseline"]["value"] is None
    assert code == 0


def test_missing_baseline_measurement_for_required_candidate_operation(tmp_path):
    cand = candidate()
    add_flat_metric(cand, "new.required", 5.0)
    pol = policy(required_operations=list(SYNTH_POLICY["required_operations"]) + [
        {"target": "*", "phase": "actual-linux", "metric": "new.required"}
    ])
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, pol, name="added-required")
    record = metric_record(report, "new.required")
    assert record["verdict"] == "MISSING_EVIDENCE"
    assert record["required"] is True
    assert report["summary"]["overall_verdict"] == "MISSING_EVIDENCE"
    assert code == 1


def test_zero_denominator_is_invalid(tmp_path):
    base = copy.deepcopy(BASE)
    set_metric(base, "syscall.getpid", 0.0, per_boot=[0.0, 0.0, 0.0])
    cand = candidate()
    set_metric(cand, "syscall.getpid", 5.0, per_boot=[5.0, 5.0, 5.0])
    report, code = run_pair(tmp_path, base, cand, name="zero-denominator")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "zero" in record["reason"].lower()
    assert code == 1


def test_negative_latency_is_invalid(tmp_path):
    cand = candidate()
    set_metric(cand, "syscall.getpid", -1.0, update_stats=False)
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="negative")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "negative" in record["reason"].lower()
    assert code == 1


@pytest.mark.parametrize("bad", [float("nan"), float("inf")], ids=["nan", "inf"])
def test_nan_and_infinity_are_invalid(tmp_path, bad):
    cand = candidate()
    set_metric(cand, "syscall.getpid", bad, update_stats=False)
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name=f"nonfinite-{bad}")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "non-finite" in record["reason"].lower() or "missing" in record["reason"].lower()
    assert code == 1


def test_invalid_json_report_and_strict_exit(tmp_path):
    baseline_path = write_json(tmp_path / "baseline.json", copy.deepcopy(BASE))
    cand_path = tmp_path / "candidate.json"
    cand_path.write_text("{not valid json", encoding="utf-8")
    policy_path = write_json(tmp_path / "policy.json", SYNTH_POLICY)
    output = tmp_path / "out-invalid"
    exit_code = rc.main([
        "--baseline", str(baseline_path), "--candidate", str(cand_path),
        "--policy", str(policy_path), "--output", str(output), "--strict",
    ])
    assert exit_code == 1
    report = json.loads((output / "regression_report.json").read_text(encoding="utf-8"))
    assert report["summary"]["overall_verdict"] == "INVALID_EVIDENCE"
    assert any(item["code"] == "invalid_json" for item in report["scope_findings"])
    assert (output / "regression_report.md").is_file()
    assert (output / "regression_report.csv").is_file()


def test_duplicate_operation_identifiers_are_invalid(tmp_path):
    cand = candidate()
    text = json.dumps(cand, indent=2)
    needle = '"syscall.getpid": 10.0,'
    assert text.count(needle) == 1
    text = text.replace(needle, '"syscall.getpid": 10.0, "syscall.getpid": 11.0,', 1)
    report, code = run_pair(
        tmp_path, copy.deepcopy(BASE), text, name="duplicate"
    )
    assert report["summary"]["overall_verdict"] == "INVALID_EVIDENCE"
    assert any(
        item["code"] == "duplicate_operation_id"
        for item in report["scope_findings"]
    )
    assert code == 1


def test_different_measurement_units_are_incomparable(tmp_path):
    cand = candidate()
    scope(cand)["units"] = {"syscall.getpid": "ms"}
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="units")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INCOMPARABLE"
    assert "units differ" in record["reason"]
    assert report["summary"]["overall_verdict"] == "INCOMPARABLE"
    assert code == 1


def test_incompatible_architecture_is_incomparable(tmp_path):
    cand = candidate()
    entry = scope(cand)
    entry["arch"] = "arm64"
    entry["metadata"]["architecture"] = "arm64"
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="arch")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INCOMPARABLE"
    assert any(
        item["code"] == "architecture_mismatch" for item in findings(report)
    )
    assert code == 1


def test_different_cpu_count_is_incomparable(tmp_path):
    cand = candidate()
    entry = scope(cand)
    entry["cpus"] = 2
    entry["metadata"]["cpus_requested"] = 2
    entry["metadata"]["cpus_observed"] = 2
    entry["runtime"]["cpus_online"] = 2
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="cpus")
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(item["code"] == "cpu_count_mismatch" for item in findings(report))
    assert code == 1


def test_different_qemu_cpu_model_is_incomparable(tmp_path):
    cand = candidate()
    scope(cand)["metadata"]["cpu_model"] = "max"
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="cpu-model")
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(item["code"] == "cpu_model_mismatch" for item in findings(report))
    assert code == 1


def test_different_qemu_version_is_incomparable(tmp_path):
    cand = candidate()
    cand["qemu"] = "QEMU emulator version 9.3.0 (synthetic fixture)"
    scope(cand)["metadata"]["qemu_version"] = cand["qemu"]
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="qemu-version")
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(item["code"] == "qemu_version_mismatch" for item in findings(report))
    assert code == 1


@pytest.mark.parametrize("kind", ["guest_ram", "memory_model"])
def test_different_memory_profiles_are_incomparable(tmp_path, kind):
    cand = candidate()
    entry = scope(cand)
    if kind == "guest_ram":
        entry["metadata"]["guest_ram"] = "1024M"
        expected = "guest_ram_mismatch"
    else:
        entry["memory_model"] = "mmu-lite"
        entry["metadata"]["memory_model"]["bharat"] = "mmu-lite"
        expected = "memory_model_mismatch"
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name=kind)
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(item["code"] == expected for item in findings(report))
    assert code == 1


@pytest.mark.parametrize("mode", ["scope_metadata", "top_level_qemu"])
def test_missing_environment_metadata_is_incomparable(tmp_path, mode):
    cand = candidate()
    if mode == "scope_metadata":
        scope(cand).pop("metadata", None)
    else:
        cand.pop("qemu", None)
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name=mode)
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(
        item["code"] == "missing_provenance" for item in findings(report)
    )
    assert report["comparability"][0]["environment_match"] != "EXACT"
    assert code == 1


@pytest.mark.parametrize(
    "status",
    ["PARTIAL", "FAIL_BOOT", "FAIL_BENCHMARK", "TIMEOUT", "BLOCKED_TOOLCHAIN", "NOT_RUN"],
)
def test_partial_and_failed_benchmark_runs_are_invalid(tmp_path, status):
    cand = candidate()
    scope(cand)["status"] = status
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name=f"status-{status}")
    assert report["summary"]["overall_verdict"] == "INVALID_EVIDENCE"
    assert any(
        item["category"] == "INVALID_EVIDENCE" and item["code"] == "benchmark_status"
        for item in findings(report)
    )
    assert metric_record(report, "syscall.getpid")["verdict"] == "INVALID_EVIDENCE"
    assert code == 1


def test_insufficient_samples_are_invalid(tmp_path):
    cand = candidate()
    scope(cand)["tails"]["thread_start_and_join"]["samples"] = 100
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="samples")
    record = metric_record(report, "thread_start_and_join")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "insufficient samples" in record["reason"]
    tail = metric_record(report, "tail.p99.thread_start_and_join")
    assert tail["verdict"] == "INVALID_EVIDENCE"
    assert "insufficient samples" in tail["reason"]
    assert code == 1


def test_insufficient_boots_are_invalid(tmp_path):
    cand = candidate()
    entry = scope(cand)
    entry["boots"] = 1
    for stats in entry["metric_stats"].values():
        stats["boots"] = 1
        stats["per_boot"] = stats["per_boot"][:1]
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="boots")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "insufficient boots" in record["reason"]
    assert code == 1


def test_invalid_percentile_ordering_is_invalid(tmp_path):
    cand = candidate()
    scope(cand)["tails"]["thread_start_and_join"].update(
        {"p50": 130.0, "p95": 100.0, "p99": 120.0}
    )
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="percentiles")
    tail = metric_record(report, "tail.p50.thread_start_and_join")
    assert tail["verdict"] == "INVALID_EVIDENCE"
    assert "contradictory percentile ordering" in tail["reason"]
    assert any(
        item["category"] == "INVALID_EVIDENCE" and item["code"] == "invalid_percentiles"
        for item in findings(report)
    )
    assert code == 1


def test_contradictory_metric_stats_ordering_is_invalid(tmp_path):
    cand = candidate()
    scope(cand)["metric_stats"]["syscall.getpid"].update({"median": 15.0, "p95": 14.0})
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="stats-order")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "contradictory metric_stats ordering" in record["reason"]
    assert code == 1


def test_kernel_image_size_regression(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    scope(base)["kernel_image_bytes"] = 1_000_000
    scope(cand)["kernel_image_bytes"] = 1_200_000
    pol = policy(metrics={"kernel_image_bytes": {"max_regression_pct": 5.0}})
    report, code = run_pair(tmp_path, base, cand, pol, name="kernel-size")
    record = metric_record(report, "kernel_image_bytes")
    assert record["verdict"] == "REGRESSION"
    assert record["unit"] == "bytes"
    assert record["percentage_change"] == pytest.approx(20.0)
    assert code == 1


def test_memory_consumption_regression(tmp_path):
    cand = candidate()
    scope(cand)["most_memory_kib"] = 2560
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="memory")
    record = metric_record(report, "most_memory_kib")
    assert record["verdict"] == "REGRESSION"
    assert record["absolute_change"] == pytest.approx(512.0)
    assert "absolute worsening" in record["reason"]
    assert code == 1


def test_budget_max_value_exceeded(tmp_path):
    cand = candidate()
    scope(cand)["most_memory_kib"] = 2560
    pol = policy(
        metrics={},
        budgets={"most_memory_kib": {
            "max_value": 2500, "max_absolute_change": 10000, "max_regression_pct": 100.0,
        }},
    )
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, pol, name="budget-max")
    record = metric_record(report, "most_memory_kib")
    assert record["verdict"] == "REGRESSION"
    assert "exceeds max_value budget" in record["reason"]
    assert code == 1


def test_higher_is_better_throughput_regression_and_improvement(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    add_flat_metric(base, "throughput.ops_per_second", 1000.0, unit="ops/s")
    add_flat_metric(cand, "throughput.ops_per_second", 900.0, unit="ops/s")
    pol = policy(metrics={
        "throughput.ops_per_second": {
            "direction": "higher_is_better", "max_regression_pct": 5.0,
        }
    })
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand, pol, name="throughput-down")
    record = metric_record(report, "throughput.ops_per_second")
    assert record["direction"] == "higher_is_better"
    assert record["verdict"] == "REGRESSION"
    assert record["percentage_change"] == pytest.approx(-10.0)
    assert code == 1

    cand_up = candidate()
    add_flat_metric(cand_up, "throughput.ops_per_second", 1100.0, unit="ops/s")
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand_up, pol, name="throughput-up")
    record = metric_record(report, "throughput.ops_per_second")
    assert record["verdict"] == "IMPROVED"
    assert code == 0


def test_deadline_miss_checks(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    scope(base)["missed"] = {"quiet": 0, "loaded": 0}
    scope(cand)["missed"] = {"quiet": 0, "loaded": 2}
    pol = policy(deadline_misses={
        "required": True,
        "metrics": ["missed", "missed.*", "deadline_misses"],
        "max_regression_pct": 0.0,
        "max_absolute_change": 0.0,
    })
    report, code = run_pair(tmp_path, base, cand, pol, name="deadline")
    record = metric_record(report, "missed.loaded")
    assert record["verdict"] == "REGRESSION"
    assert record["baseline"]["value"] == pytest.approx(0.0)
    assert metric_record(report, "missed.quiet")["verdict"] == "PASS"
    assert code == 1


def test_aggregate_comparison_does_not_claim_confidence(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    scope(base)["metric_stats"].pop("syscall.getpid")
    scope(cand)["metric_stats"].pop("syscall.getpid")
    set_metric(cand, "syscall.getpid", 12.0, update_stats=False)
    report, code = run_pair(tmp_path, base, cand, name="aggregate")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "REGRESSION"
    assert record["comparison_mode"] == "aggregate"
    assert record["statistical_confidence_claimed"] is False
    assert "aggregate comparison only" in record["reason"]
    assert "no statistical confidence claimed" in record["reason"]
    assert code == 1


def test_noise_aware_judge_uses_per_boot_samples(tmp_path):
    cand = candidate()
    set_metric(cand, "syscall.getpid", 12.0, per_boot=[9.5, 12.0, 13.0])
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="noise-overlap")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "PASS"
    assert record["comparison_mode"] == "boot_samples_noise_aware"
    assert "no threshold-separated change" in record["reason"]
    assert code == 0


def test_response_bench_report_is_ingested_but_missing_provenance_is_reported(tmp_path):
    response = {
        "scope": "synthetic response fixture, not Bharat-OS evidence",
        "commit": "a" * 40,
        "host": "x86_64",
        "cpu_model": "neoverse-v1",
        "results": [{
            "target": "arm64_rt_response_bench",
            "profile": "RT",
            "cpus": 4,
            "boots": 3,
            "loaded_cpus": [1, 2, 3],
            "operations": {
                "program_on_cpu1.wake.quiet": {
                    "min_ns": 100, "median_ns": 200,
                    "median_of_boots_ns": [200, 200, 200], "max_ns": 300,
                }
            },
            "tails": {
                "program_on_cpu1.wake.quiet": {
                    "samples": 1000, "p50_ns": 200, "p95_ns": 250, "p99_ns": 300,
                }
            },
            "missed": {"quiet": 0, "loaded": 0},
        }],
    }
    cand = copy.deepcopy(response)
    cand["commit"] = "b" * 40
    report, code = run_pair(tmp_path, response, cand, name="response")
    assert any(item["phase"] == "response" for item in report["comparability"])
    record = metric_record(
        report, "program_on_cpu1.wake.quiet",
        phase="response", target="arm64_rt_response_bench",
    )
    assert record["verdict"] == "INCOMPARABLE"
    assert any(
        item["code"] == "missing_provenance" for item in findings(report)
    )
    assert code == 1


def test_unsupported_schema_is_invalid(tmp_path):
    cand = candidate()
    cand["schema_version"] = 3
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="schema")
    assert report["summary"]["overall_verdict"] == "INVALID_EVIDENCE"
    assert any(
        item["code"] == "unsupported_schema" for item in report["scope_findings"]
    )
    assert code == 1


def test_target_specific_threshold_override(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    scope(base)["metric_stats"].pop("syscall.getpid")
    scope(cand)["metric_stats"].pop("syscall.getpid")
    set_metric(cand, "syscall.getpid", 11.0, update_stats=False)
    pol = policy(
        metrics={"syscall.getpid": {"max_regression_pct": 10.0}},
        targets={TARGET: {"metrics": {"syscall.getpid": {"max_regression_pct": 20.0}}}},
    )
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand, pol, name="target-override")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "PASS"
    assert record["threshold"]["max_regression_pct"] == 20.0
    assert code == 0


def test_absolute_threshold_triggers_below_percentage_threshold(tmp_path):
    base = copy.deepcopy(BASE)
    cand = candidate()
    scope(base)["metric_stats"].pop("syscall.getpid")
    scope(cand)["metric_stats"].pop("syscall.getpid")
    set_metric(cand, "syscall.getpid", 10.5, update_stats=False)
    pol = policy(metrics={
        "syscall.getpid": {"max_regression_pct": 10.0, "max_absolute_change": 0.4}
    })
    report, code = run_pair(tmp_path, copy.deepcopy(base), cand, pol, name="absolute")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "REGRESSION"
    assert "absolute worsening" in record["reason"]
    assert code == 1


def test_policy_validation_rejects_bad_values():
    bad = copy.deepcopy(SYNTH_POLICY)
    bad["default"]["direction"] = "sideways"
    with pytest.raises(rc.PolicyError):
        rc.validate_policy(bad)
    bad = copy.deepcopy(SYNTH_POLICY)
    bad["default"]["max_regression_pct"] = -1
    with pytest.raises(rc.PolicyError):
        rc.validate_policy(bad)
    bad = copy.deepcopy(SYNTH_POLICY)
    bad["unknown"] = True
    with pytest.raises(rc.PolicyError):
        rc.validate_policy(bad)


def test_example_policy_is_labelled_as_example_and_loads():
    loaded = rc.load_policy(EXAMPLE_POLICY_PATH)
    assert "EXAMPLE ONLY" in loaded["description"]
    assert loaded["schema_version"] == 1
    assert loaded["required_operations"]
    assert "x86_64-mmu-full" in loaded["targets"]


def test_synthetic_fixtures_are_labelled_as_synthetic():
    for path in (BASELINE_PATH, SAME_PATH, REGRESSION_PATH):
        doc = json.loads(path.read_text(encoding="utf-8"))
        assert "SYNTHETIC FIXTURE" in doc["_fixture_note"]
    assert "SYNTHETIC TEST POLICY" in SYNTH_POLICY["description"]


def test_existing_bench_diff_gaps_are_reproduced():
    # WP1 finding 1: operations missing from one side (or one boot) are omitted.
    compared = bench_diff_compare(
        [{"kept": 1.0, "gone": 1.0}], [{"kept": 2.0, "new": 1.0}], 1.3
    )
    assert list(compared) == ["kept"]
    assert "gone" not in compared and "new" not in compared
    # WP1 finding 2: zero baseline produces a neutral ratio and neutral verdict.
    assert bench_diff_ratio_of([0.0], [5.0]) == 1.0
    assert bench_diff_judge([0.0], [5.0], 1.3) == ""


def test_operation_missing_from_one_boot_is_not_omitted(tmp_path):
    cand = candidate()
    stats = scope(cand)["metric_stats"]["syscall.getpid"]
    stats["boots"] = 2
    stats["per_boot"] = [10.0, 10.0]
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name="missing-boot")
    record = metric_record(report, "syscall.getpid")
    assert record["verdict"] == "INVALID_EVIDENCE"
    assert "only 2 of 3 boots" in record["reason"]
    assert code == 1


@pytest.mark.parametrize("mode", ["metadata", "runtime"])
def test_incompatible_workload_configuration_is_incomparable(tmp_path, mode):
    cand = candidate()
    entry = scope(cand)
    if mode == "metadata":
        entry["metadata"]["workload"]["batches"] = 10
    else:
        entry["runtime"]["batches"] = 10
    report, code = run_pair(tmp_path, copy.deepcopy(BASE), cand, name=f"workload-{mode}")
    assert metric_record(report, "syscall.getpid")["verdict"] == "INCOMPARABLE"
    assert any(item["code"] == "workload_mismatch" for item in findings(report))
    assert code == 1


def test_canonical_repository_config_and_metric_names_are_accepted(tmp_path):
    # SYNTHETIC VALUES placed on the real x86_64 config id and real operation names.
    assert TARGET in CONFIG_BY_ID
    base = copy.deepcopy(BASE)
    cand = candidate()
    for doc in (base, cand):
        entry = scope(doc)
        entry["metrics"] = {name: 50.0 for name in EXPECTED_LINUX_METRICS}
        entry["metric_stats"] = {}
        entry["tails"] = {}
        entry.pop("units", None)
    report, code = run_pair(tmp_path, base, cand, name="canonical-names")
    metric_names = {record["metric"] for record in report["metrics"]}
    assert set(EXPECTED_LINUX_METRICS).issubset(metric_names)
    assert code == 0
    assert report["summary"]["overall_verdict"] == "PASS"


def test_strict_mode_exit_status_and_output_files(tmp_path, capsys):
    baseline_path = write_json(tmp_path / "baseline.json", copy.deepcopy(BASE))
    same_path = write_json(tmp_path / "same.json", candidate())
    regression_doc = candidate()
    set_metric(regression_doc, "syscall.getpid", 12.0, per_boot=[12.0, 12.0, 12.0])
    regression_path = write_json(tmp_path / "regression.json", regression_doc)
    policy_path = write_json(tmp_path / "policy.json", SYNTH_POLICY)

    def call(cand_path: Path, out: Path, strict: bool) -> int:
        argv = [
            "--baseline", str(baseline_path), "--candidate", str(cand_path),
            "--policy", str(policy_path), "--output", str(out),
        ]
        if strict:
            argv.append("--strict")
        return rc.main(argv)

    assert call(same_path, tmp_path / "same-strict", True) == 0
    assert call(same_path, tmp_path / "same-loose", False) == 0
    assert call(regression_path, tmp_path / "reg-strict", True) == 1
    assert call(regression_path, tmp_path / "reg-loose", False) == 0
    for name in ("reg-strict", "same-strict"):
        for filename in (
            "regression_report.json", "regression_report.md", "regression_report.csv"
        ):
            assert (tmp_path / name / filename).is_file()
    bad_policy = tmp_path / "bad-policy.json"
    bad_policy.write_text("{broken", encoding="utf-8")
    assert rc.main([
        "--baseline", str(baseline_path), "--candidate", str(same_path),
        "--policy", str(bad_policy), "--output", str(tmp_path / "bad"), "--strict",
    ]) == 2
    captured = capsys.readouterr()
    assert "Performance regression check:" in captured.out


def test_deterministic_output_for_identical_inputs(tmp_path):
    baseline_path = write_json(tmp_path / "baseline.json", copy.deepcopy(BASE))
    cand_path = write_json(tmp_path / "candidate.json", json.loads(REGRESSION_PATH.read_text()))
    policy_path = write_json(tmp_path / "policy.json", SYNTH_POLICY)
    outputs = []
    for name in ("run-one", "run-two"):
        out = tmp_path / name
        code = rc.main([
            "--baseline", str(baseline_path), "--candidate", str(cand_path),
            "--policy", str(policy_path), "--output", str(out), "--strict",
        ])
        assert code == 1
        outputs.append(out)
    for filename in (
        "regression_report.json", "regression_report.md", "regression_report.csv"
    ):
        first = (outputs[0] / filename).read_bytes()
        second = (outputs[1] / filename).read_bytes()
        assert first == second, filename
    csv_text = (outputs[0] / "regression_report.csv").read_text(encoding="utf-8")
    assert csv_text.splitlines()[0] == ",".join(rc.CSV_COLUMNS)
    assert "syscall.getpid" in csv_text
