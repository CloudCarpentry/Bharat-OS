# SPDX-License-Identifier: MIT
"""Focused offline tests for BH-RT-ADMISSION-001E rt_config_check.py.

Synthetic target mappings are created in memory or in temp directories and are
labelled synthetic.  The repository audit fixture reads the real target YAML
files without running CMake, compiling, or starting an emulator.
"""

from __future__ import annotations

import copy
import json
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.verify import rt_config_check as rt

KNOWN_MODULES = rt.discover_known_boot_modules(REPO_ROOT)
DEFAULT_MODULE_LIST = ["services/namesvc", "services/process_manager"]


def make_target(
    *,
    name: str = "synthetic_target",
    kind: str = "qemu_target",
    arch: str = "arm64",
    profile: str = "rt",
    device_profile: str | None = None,
    personality: str = "native",
    strict: bool | str | None = True,
    reservation: object | None = "0",
    period: object | None = None,
    modules: object | None = None,
    smp: object | None = 4,
    required_online: object | None = None,
    max_cores: object | None = None,
    logical_cpus: object | None = None,
    defs: dict | None = None,
    services: dict | None = None,
    run_extra: dict | None = None,
) -> dict:
    if device_profile is None:
        device_profile = {"rt": "rtos", "mix": "edge", "gp": "desktop"}[profile]
    execution = {"rt": "rt", "mix": "mix", "gp": "gp"}[profile]
    raw_defs: dict = {
        "BHARAT_DEVICE_PROFILE": device_profile.upper(),
    }
    if strict is not None:
        raw_defs["BHARAT_SCHED_BUDGET_REQUIRED"] = "ON" if strict is True else (
            "OFF" if strict is False else strict
        )
    if reservation is not None:
        raw_defs["BHARAT_SCHED_SYSTEM_BUDGET_US"] = reservation
    if period is not None:
        raw_defs["BHARAT_SCHED_SYSTEM_PERIOD_US"] = period
    if modules is not None:
        raw_defs["BHARAT_SCHED_SYSTEM_MODULES"] = modules
    if max_cores is not None:
        raw_defs["BHARAT_MAX_CORES"] = max_cores
    if logical_cpus is not None:
        raw_defs["BHARAT_LOGICAL_CPU_COUNT"] = logical_cpus
    if defs:
        raw_defs.update(defs)
    raw: dict = {
        "name": name,
        "kind": kind,
        "arch": arch,
        "board": "synthetic-board",
        "device_profile": device_profile,
        "personality_profile": personality,
        "execution_profile": execution,
        "userspace": {"runtime_model": "static"},
        "build": {"cmake_preset": "synthetic", "cmake_defs": raw_defs},
        "run": {"backend": "qemu"},
        "services": services or {},
    }
    if smp is not None:
        raw["run"]["smp"] = smp
    if required_online is not None:
        raw["run"]["required_online_cpus"] = required_online
    if run_extra:
        raw["run"].update(run_extra)
    return raw


def evaluate(raw: dict) -> dict:
    return rt.evaluate_target(raw, repo_root=REPO_ROOT, known_boot_modules=KNOWN_MODULES)


def finding_codes(target: dict, severity: str | None = None) -> list[str]:
    return sorted(
        f["code"]
        for f in target["findings"]
        if severity is None or f["severity"] == severity
    )


def has_finding(target: dict, code: str, severity: str | None = None) -> bool:
    return any(
        f["code"] == code and (severity is None or f["severity"] == severity)
        for f in target["findings"]
    )


@pytest.fixture(scope="module")
def repo_report() -> dict:
    return rt.audit_repository(REPO_ROOT)


# ---------------------------------------------------------------------------
# Strict policy and GP rules
# ---------------------------------------------------------------------------


def test_gp_with_strict_budget_is_violation():
    target = evaluate(make_target(profile="gp", strict=True, reservation="0"))
    assert has_finding(target, "strict_budget_on_gp", rt.SEVERITY_VIOLATION)
    assert target["status"] == rt.STATUS_INVALID


def test_gp_with_nonzero_reservation_is_violation():
    target = evaluate(make_target(profile="gp", strict=False, reservation="1000"))
    assert has_finding(target, "system_reservation_on_gp", rt.SEVERITY_VIOLATION)
    assert target["status"] == rt.STATUS_INVALID


def test_gp_with_zero_reservation_and_strict_off_is_valid():
    target = evaluate(make_target(profile="gp", strict=False, reservation="0"))
    assert target["violation_count"] == 0
    assert not has_finding(target, "strict_budget_not_enabled")
    assert target["status"] == rt.STATUS_VALID


def test_rt_without_strict_is_rollout_advisory_not_violation():
    target = evaluate(make_target(profile="rt", strict=False, reservation="0"))
    assert has_finding(target, "strict_budget_not_enabled", rt.SEVERITY_ADVISORY)
    assert target["violation_count"] == 0
    assert target["status"] == rt.STATUS_VALID


def test_mix_without_strict_is_rollout_advisory_not_violation():
    target = evaluate(make_target(profile="mix", strict=False, reservation="0"))
    assert has_finding(target, "strict_budget_not_enabled", rt.SEVERITY_ADVISORY)
    assert target["violation_count"] == 0
    assert target["status"] == rt.STATUS_VALID


def test_system_reservation_without_strict_is_advisory():
    target = evaluate(make_target(profile="rt", strict=False, reservation="1000"))
    assert has_finding(target, "system_reservation_without_strict_policy", rt.SEVERITY_ADVISORY)
    assert not has_finding(target, "system_reservation_without_strict_policy", rt.SEVERITY_VIOLATION)
    assert target["status"] == rt.STATUS_VALID


def test_malformed_budget_required_is_violation():
    target = evaluate(make_target(strict="MAYBE"))
    assert has_finding(target, "malformed_budget_required", rt.SEVERITY_VIOLATION)
    assert target["strict_budget_enforcement"]["valid"] is False


# ---------------------------------------------------------------------------
# Reservation list and period bounds
# ---------------------------------------------------------------------------


def test_negative_reservation_is_violation():
    target = evaluate(make_target(reservation="-1"))
    assert has_finding(target, "malformed_reservation_list", rt.SEVERITY_VIOLATION)


def test_non_numeric_reservation_is_violation():
    target = evaluate(make_target(reservation="1000us"))
    assert has_finding(target, "malformed_reservation_list", rt.SEVERITY_VIOLATION)


def test_empty_reservation_list_is_violation():
    target = evaluate(make_target(reservation=""))
    assert has_finding(target, "malformed_reservation_list", rt.SEVERITY_VIOLATION)


def test_empty_entry_in_reservation_list_is_violation():
    target = evaluate(make_target(reservation="0;;1000"))
    assert has_finding(target, "malformed_reservation_list", rt.SEVERITY_VIOLATION)


def test_reservation_equal_to_period_is_violation():
    target = evaluate(make_target(reservation="10000", period="10000"))
    assert has_finding(target, "reservation_not_below_period", rt.SEVERITY_VIOLATION)


def test_reservation_above_period_is_violation():
    target = evaluate(make_target(reservation="12000", period="10000"))
    assert has_finding(target, "reservation_not_below_period", rt.SEVERITY_VIOLATION)


def test_period_below_min_is_violation():
    target = evaluate(make_target(reservation="100", period="3999"))
    assert has_finding(target, "system_period_out_of_range", rt.SEVERITY_VIOLATION)


def test_period_above_max_is_violation():
    target = evaluate(make_target(reservation="1000", period="10000001"))
    assert has_finding(target, "system_period_out_of_range", rt.SEVERITY_VIOLATION)


def test_period_zero_and_malformed_is_violation():
    target = evaluate(make_target(period="0"))
    assert has_finding(target, "malformed_system_period", rt.SEVERITY_VIOLATION)
    target = evaluate(make_target(period="ten"))
    assert has_finding(target, "malformed_system_period", rt.SEVERITY_VIOLATION)


def test_period_boundaries_are_accepted():
    low = evaluate(make_target(reservation="0", period="4000"))
    high = evaluate(make_target(reservation="0", period="10000000"))
    assert not has_finding(low, "system_period_out_of_range")
    assert not has_finding(high, "system_period_out_of_range")
    assert low["system_reservation_period_us"]["value"] == 4000
    assert high["system_reservation_period_us"]["value"] == 10000000


def test_unused_reservation_entries_are_advisory():
    target = evaluate(make_target(smp=2, reservation="0;1000;2000"))
    assert has_finding(target, "unused_reservation_entries", rt.SEVERITY_ADVISORY)
    finding = next(f for f in target["findings"] if f["code"] == "unused_reservation_entries")
    assert "2" in finding["message"]


# ---------------------------------------------------------------------------
# Defaults and source classification
# ---------------------------------------------------------------------------


def test_defaults_are_inherited_default():
    raw = make_target(
        strict=None,
        reservation=None,
        period=None,
        modules=None,
        max_cores=None,
        smp=None,
    )
    target = evaluate(raw)
    assert target["strict_budget_enforcement"] == {
        "value": False, "source": "inherited_default", "valid": True,
    }
    assert target["system_reservation_period_us"] == {
        "value": 10000, "source": "inherited_default", "raw": 10000, "valid": True,
    }
    assert target["system_reservations_us"]["raw"] == "0"
    assert target["system_reservations_us"]["entries"] == [0]
    assert target["system_reservations_us"]["source"] == "inherited_default"
    assert target["trusted_system_modules"]["entries"] == DEFAULT_MODULE_LIST
    assert target["trusted_system_modules"]["source"] == "inherited_default"
    assert target["cpu"]["requested"]["value"] == 1
    assert target["cpu"]["requested"]["source"] == "inherited_default"
    assert target["cpu"]["max_supported"]["value"] == 8
    assert target["cpu"]["max_supported"]["source"] == "inherited_default"


def test_explicit_values_have_explicit_source():
    target = evaluate(make_target(
        strict=True,
        reservation="1000",
        period="20000",
        modules="services/namesvc",
        max_cores=4,
        smp=4,
    ))
    assert target["strict_budget_enforcement"]["source"] == "explicit"
    assert target["system_reservation_period_us"]["source"] == "explicit"
    assert target["system_reservations_us"]["source"] == "explicit"
    assert target["trusted_system_modules"]["source"] == "explicit"
    assert target["cpu"]["max_supported"]["source"] == "explicit"
    assert target["cpu"]["requested"]["source"] == "explicit"


# ---------------------------------------------------------------------------
# Per-CPU reservation expansion and partitions
# ---------------------------------------------------------------------------


def test_last_reservation_entry_applies_to_subsequent_cpus():
    target = evaluate(make_target(smp=4, reservation="0;1000"))
    cpus = target["partition"]["cpus"]
    assert [c["configured_system_reservation_us"] for c in cpus] == [0, 1000, 1000, 1000]
    assert "explicit:BHARAT_SCHED_SYSTEM_BUDGET_US[0]" == cpus[0]["reservation_source"]
    assert "[last]" in cpus[1]["reservation_source"]
    assert "applies to later CPUs" in cpus[2]["reservation_source"]
    assert target["system_reservations_us"]["expanded"] == [0, 1000, 1000, 1000]


def test_single_reservation_entry_applies_to_all_cpus():
    target = evaluate(make_target(smp=4, reservation="1000"))
    assert [c["configured_system_reservation_us"] for c in target["partition"]["cpus"]] == [1000] * 4


def test_cpu0_of_two_rt_takes_rt_programs():
    target = evaluate(make_target(smp=2, profile="rt", reservation="0"))
    cpus = target["partition"]["cpus"]
    assert target["partition"]["strategy"] == "SPATIAL"
    assert cpus[0]["role"] == "SYSTEM"
    assert cpus[0]["takes_real_time_programs"] is True
    assert cpus[1]["role"] == "REALTIME"


def test_three_cpu_rt_partition_has_spare_cpu():
    target = evaluate(make_target(smp=3, profile="rt", reservation="0"))
    assert [c["role"] for c in target["partition"]["cpus"]] == [
        "SYSTEM", "REALTIME", "SPARE",
    ]
    assert target["partition"]["cpus"][2]["allowed_sched_classes"] == []


def test_four_cpu_mix_partition_has_system_rt_best_effort():
    target = evaluate(make_target(smp=4, profile="mix", reservation="0"))
    assert [c["role"] for c in target["partition"]["cpus"]] == [
        "SYSTEM", "REALTIME", "REALTIME", "BEST_EFFORT",
    ]
    assert target["partition"]["cpus"][3]["allowed_sched_classes"] == ["FAIR"]


def test_four_cpu_rt_partition_has_no_rt_cpu0():
    target = evaluate(make_target(smp=4, profile="rt", reservation="0"))
    cpus = target["partition"]["cpus"]
    assert cpus[0]["role"] == "SYSTEM"
    assert cpus[0]["takes_real_time_programs"] is False
    assert cpus[0]["allowed_sched_classes"] == ["SYSTEM"]
    assert all(c["role"] == "REALTIME" for c in cpus[1:])


def test_gp_partition_roles_use_gp_classes():
    target = evaluate(make_target(smp=4, profile="gp", strict=False, reservation="0"))
    cpus = target["partition"]["cpus"]
    assert all(c["role"] == "SYSTEM" for c in cpus)
    assert all(c["allowed_sched_classes"] == ["SYSTEM", "FIFO_RT", "FAIR"] for c in cpus)


def test_single_cpu_partition_is_temporal_with_all_classes():
    target = evaluate(make_target(smp=1, profile="rt", reservation="0"))
    assert target["partition"]["strategy"] == "TEMPORAL"
    cpu0 = target["partition"]["cpus"][0]
    assert cpu0["role"] == "SYSTEM"
    assert cpu0["allowed_sched_classes"] == ["SYSTEM", "FIFO_RT", "DEADLINE_RT", "FAIR"]


# ---------------------------------------------------------------------------
# CPU count validation and unknown evidence
# ---------------------------------------------------------------------------


def test_qemu_without_smp_uses_runner_default_one_cpu():
    target = evaluate(make_target(kind="qemu_target", smp=None, profile="rt"))
    assert target["cpu"]["requested"]["value"] == 1
    assert target["cpu"]["requested"]["source"] == "inherited_default"
    assert len(target["partition"]["cpus"]) == 1


def test_renode_without_smp_leaves_cpu_count_unknown():
    target = evaluate(make_target(kind="renode_target", smp=None, profile="rt"))
    assert target["cpu"]["effective"]["value"] is None
    assert target["partition"]["cpus"] == []
    assert "cpu_count" in target["missing_evidence"]
    assert has_finding(target, "cpu_count_unknown", rt.SEVERITY_UNSUPPORTED)
    assert target["status"] == rt.STATUS_UNRESOLVED


def test_required_online_cpus_above_smp_is_violation():
    target = evaluate(make_target(smp=2, required_online=4))
    assert has_finding(target, "cpu_count_inconsistent", rt.SEVERITY_VIOLATION)


def test_smp_above_max_cores_is_violation():
    target = evaluate(make_target(smp=4, max_cores=2))
    assert has_finding(target, "cpu_count_inconsistent", rt.SEVERITY_VIOLATION)


def test_logical_cpu_count_above_max_is_violation():
    target = evaluate(make_target(smp=2, max_cores=2, logical_cpus=4))
    assert has_finding(target, "cpu_count_inconsistent", rt.SEVERITY_VIOLATION)


def test_logical_cpu_count_difference_is_advisory():
    target = evaluate(make_target(smp=4, max_cores=8, logical_cpus=2))
    assert has_finding(target, "logical_cpu_count_differs_from_requested", rt.SEVERITY_ADVISORY)
    assert target["status"] == rt.STATUS_VALID


def test_malformed_smp_is_violation():
    target_zero = evaluate(make_target(smp=0))
    target_string = evaluate(make_target(smp="many"))
    assert has_finding(target_zero, "invalid_cpu_count", rt.SEVERITY_VIOLATION)
    assert has_finding(target_string, "invalid_cpu_count", rt.SEVERITY_VIOLATION)


def test_malformed_max_cores_is_violation():
    target = evaluate(make_target(max_cores=64))
    malformed = evaluate(make_target(max_cores="lots"))
    assert has_finding(target, "invalid_cpu_count", rt.SEVERITY_VIOLATION)
    assert has_finding(malformed, "invalid_cpu_count", rt.SEVERITY_VIOLATION)


def test_execution_profile_mismatch_is_violation():
    raw = make_target(profile="mix", device_profile="small")
    raw["execution_profile"] = "mix"
    target = evaluate(raw)
    assert has_finding(target, "execution_profile_mismatch", rt.SEVERITY_VIOLATION)
    assert target["execution_profile"]["resolved"]["value"] == "GP"


@pytest.mark.parametrize(
    ("device_profile", "expected"),
    [
        ("rtos", "RT"),
        ("drone", "RT"),
        ("robot", "RT"),
        ("automotive_ecu", "RT"),
        ("edge", "MIX"),
        ("mobile", "MIX"),
        ("automotive_infotainment", "MIX"),
        ("desktop", "GP"),
        ("datacenter", "GP"),
        ("small", "GP"),
    ],
)
def test_device_profile_execution_resolution_mapping(device_profile, expected):
    raw = make_target(profile={"RT": "rt", "MIX": "mix", "GP": "gp"}[expected],
                      device_profile=device_profile)
    target = evaluate(raw)
    assert target["execution_profile"]["resolved"]["value"] == expected


def test_unknown_architecture_is_unsupported():
    raw = make_target(arch="mips64")
    target = evaluate(raw)
    assert has_finding(target, "unknown_architecture", rt.SEVERITY_UNSUPPORTED)
    assert "architecture" in target["missing_evidence"]
    assert target["status"] == rt.STATUS_UNRESOLVED


def test_missing_fields_do_not_crash():
    target = evaluate({"name": "empty", "build": {}, "run": {}})
    assert target["status"] in (rt.STATUS_VALID, rt.STATUS_UNRESOLVED, rt.STATUS_INVALID)
    assert "architecture" in target["unknown_fields"]


# ---------------------------------------------------------------------------
# Memory model checks
# ---------------------------------------------------------------------------


def test_32bit_mmu_full_is_violation():
    raw = make_target(arch="riscv32", profile="mix", device_profile="edge", defs={
        "BHARAT_PROFILE_MMU_FULL": "ON",
        "BHARAT_PROFILE_MMU_LITE": "OFF",
        "BHARAT_PROFILE_MPU_ONLY": "OFF",
    })
    target = evaluate(raw)
    assert has_finding(target, "unsupported_memory_model_for_arch", rt.SEVERITY_VIOLATION)


def test_conflicting_memory_switches_is_violation():
    raw = make_target(profile="gp", defs={
        "BHARAT_PROFILE_MMU_FULL": "ON",
        "BHARAT_PROFILE_MMU_LITE": "ON",
    })
    target = evaluate(raw)
    assert has_finding(target, "conflicting_memory_model", rt.SEVERITY_VIOLATION)


def test_malformed_memory_switch_is_violation():
    raw = make_target(profile="gp", defs={
        "BHARAT_PROFILE_MPU_ONLY": "MAYBE",
    })
    target = evaluate(raw)
    assert has_finding(target, "malformed_memory_switch", rt.SEVERITY_VIOLATION)


# ---------------------------------------------------------------------------
# Trusted system module declarations
# ---------------------------------------------------------------------------


def test_default_trusted_modules_are_valid():
    target = evaluate(make_target(strict=True))
    assert target["trusted_system_modules"]["valid"] is True
    assert target["trusted_system_modules"]["unknown_entries"] == []
    assert not has_finding(target, "unknown_trusted_module")


def test_unknown_trusted_module_is_violation():
    target = evaluate(make_target(strict=True, modules="services/namesvc;services/does_not_exist"))
    assert has_finding(target, "unknown_trusted_module", rt.SEVERITY_VIOLATION)
    assert target["trusted_system_modules"]["unknown_entries"] == ["services/does_not_exist"]


def test_malformed_trusted_modules_empty_entry_is_violation():
    target = evaluate(make_target(strict=True, modules="services/namesvc;;services/process_manager"))
    assert has_finding(target, "malformed_trusted_modules", rt.SEVERITY_VIOLATION)


def test_trusted_modules_without_strict_is_advisory():
    target = evaluate(make_target(strict=False, modules="services/namesvc"))
    assert has_finding(target, "trusted_modules_ignored_without_strict_policy", rt.SEVERITY_ADVISORY)
    assert not has_finding(target, "trusted_modules_ignored_without_strict_policy", rt.SEVERITY_VIOLATION)


def test_empty_trusted_modules_with_strict_is_advisory():
    target = evaluate(make_target(strict=True, modules=""))
    assert has_finding(target, "no_trusted_system_modules", rt.SEVERITY_ADVISORY)
    assert target["trusted_system_modules"]["entries"] == []


def test_trusted_module_not_in_target_services_is_advisory():
    target = evaluate(make_target(
        strict=True,
        modules="services/vm_manager",
        services={"namesvc": {"state": "required"}},
    ))
    assert has_finding(target, "trusted_module_not_in_target_services", rt.SEVERITY_ADVISORY)


# ---------------------------------------------------------------------------
# Per-CPU report content
# ---------------------------------------------------------------------------


def test_per_cpu_report_fields_and_disclaimer():
    target = evaluate(make_target(smp=4, reservation="0;1000", period="10000"))
    cpu0 = target["partition"]["cpus"][0]
    cpu1 = target["partition"]["cpus"][1]
    assert cpu0["configured_system_reservation_us"] == 0
    assert cpu1["configured_system_reservation_us"] == 1000
    assert cpu1["unreserved_capacity_us"] == 9000
    assert cpu1["reservation_percent"] == 10.0
    assert cpu1["system_reservation_period_us"] == 10000
    assert "not guaranteed" in cpu1["unreserved_capacity_note"]
    assert "home CPU" in cpu1["home_cpu_budget_note"]
    assert "not guaranteed" in target["partition"]["unreserved_capacity_note"]
    # No invented schedulability or application demand fields.
    for key in ("schedulability", "deadline_us", "application_demand_us",
                "interrupt_interference_us", "guaranteed_rt_us"):
        assert key not in cpu1


def test_per_cpu_warnings_include_applicable_advisories():
    target = evaluate(make_target(profile="rt", strict=False, reservation="0"))
    assert all("strict_budget_not_enabled" in c["warnings"] for c in target["partition"]["cpus"])


def test_malformed_reservation_leaves_cpu_values_unknown():
    target = evaluate(make_target(smp=2, reservation="bad"))
    cpus = target["partition"]["cpus"]
    assert len(cpus) == 2
    assert all(c["configured_system_reservation_us"] is None for c in cpus)
    assert all(c["unreserved_capacity_us"] is None for c in cpus)
    assert all("system_reservation" in c["missing_evidence"] for c in cpus)


# ---------------------------------------------------------------------------
# Deterministic reports and CLI
# ---------------------------------------------------------------------------


def test_json_csv_markdown_are_deterministic(tmp_path):
    raw = make_target(smp=4, reservation="0;1000")
    target = rt.evaluate_target(raw, repo_root=REPO_ROOT, known_boot_modules=KNOWN_MODULES)
    report_a = rt.build_report([target], selection="explicit", selected_paths=[target["path"]])
    report_b = rt.build_report([copy.deepcopy(target)], selection="explicit",
                               selected_paths=[target["path"]])
    assert rt.render_json(report_a) == rt.render_json(report_b)
    assert rt.render_markdown(report_a) == rt.render_markdown(report_b)
    assert rt.render_target_csv(report_a) == rt.render_target_csv(report_b)
    assert rt.render_cpu_csv(report_a) == rt.render_cpu_csv(report_b)

    dir_a, dir_b = tmp_path / "a", tmp_path / "b"
    paths_a = rt.write_reports(report_a, dir_a)
    paths_b = rt.write_reports(report_b, dir_b)
    for path_a, path_b in zip(paths_a, paths_b):
        assert path_a.name == path_b.name
        assert path_a.read_bytes() == path_b.read_bytes()

    csv_text = rt.render_target_csv(report_a)
    assert csv_text.splitlines()[0] == ",".join(rt.TARGET_CSV_COLUMNS)
    cpu_csv_text = rt.render_cpu_csv(report_a)
    assert cpu_csv_text.splitlines()[0] == ",".join(rt.CPU_CSV_COLUMNS)
    assert len(cpu_csv_text.splitlines()) == 5  # header + 4 CPUs


def test_rendered_markdown_has_disclaimer_and_home_cpu_note(tmp_path):
    raw = make_target(smp=2, reservation="0;1000")
    target = rt.evaluate_target(raw, repo_root=REPO_ROOT, known_boot_modules=KNOWN_MODULES)
    report = rt.build_report([target], selection="explicit", selected_paths=[target["path"]])
    markdown = rt.render_markdown(report)
    assert "static configuration preflight" in markdown
    assert "not guaranteed real-time" in markdown
    assert "Home-CPU budget requirement" in markdown
    assert "home CPU" in markdown


def test_cli_target_yaml_writes_reports(tmp_path):
    target_path = "delivery/targets/qemu/arm64_rtos_mmu_lite_smp_budget_headless.yaml"
    out = tmp_path / "out"
    rc = rt.main([
        "--target-yaml", target_path,
        "--repo-root", str(REPO_ROOT),
        "--output-dir", str(out),
        "--strict",
    ])
    assert rc == 0
    for name in (
        rt.REPORT_JSON_NAME, rt.REPORT_MARKDOWN_NAME,
        rt.REPORT_TARGET_CSV_NAME, rt.REPORT_CPU_CSV_NAME,
    ):
        assert (out / name).is_file()
    report = json.loads((out / rt.REPORT_JSON_NAME).read_text(encoding="utf-8"))
    assert report["summary"]["total_targets"] == 1
    assert report["targets"][0]["status"] == rt.STATUS_VALID


def test_cli_all_uses_repository_audit(tmp_path, monkeypatch, repo_report):
    monkeypatch.setattr(rt, "audit_repository", lambda repo_root: repo_report)
    out = tmp_path / "all-out"
    captured: list[str] = []
    original_write = rt.write_reports

    def capture_write(report, output_dir):
        paths = original_write(report, output_dir)
        captured.extend(p.as_posix() for p in paths)
        return paths

    monkeypatch.setattr(rt, "write_reports", capture_write)
    rc = rt.main(["--all", "--repo-root", str(REPO_ROOT), "--output-dir", str(out)])
    assert rc == 0
    assert len(captured) == 4
    report = json.loads((out / rt.REPORT_JSON_NAME).read_text(encoding="utf-8"))
    assert report["summary"]["total_targets"] == repo_report["summary"]["total_targets"]


def test_cli_strict_synthetic_invalid_target(tmp_path):
    source = REPO_ROOT / "delivery/targets/qemu/arm64_rtos_mmu_lite_budget_headless.yaml"
    raw = yaml.safe_load(source.read_text(encoding="utf-8"))
    raw["name"] = "synthetic_gp_strict_invalid"
    raw["device_profile"] = "desktop"
    raw["execution_profile"] = "gp"
    defs = raw["build"]["cmake_defs"]
    defs["BHARAT_DEVICE_PROFILE"] = "DESKTOP"
    defs["BHARAT_SCHED_BUDGET_REQUIRED"] = "ON"
    defs["BHARAT_SCHED_SYSTEM_BUDGET_US"] = "0"
    path = tmp_path / "synthetic_gp_strict_invalid.yaml"
    path.write_text(yaml.safe_dump(raw, sort_keys=False), encoding="utf-8")

    out = tmp_path / "bad-out"
    assert rt.main(["--target-yaml", str(path), "--repo-root", str(REPO_ROOT),
                    "--output-dir", str(out), "--strict"]) == 1
    report = json.loads((out / rt.REPORT_JSON_NAME).read_text(encoding="utf-8"))
    codes = {f["code"] for f in report["targets"][0]["findings"]}
    assert "strict_budget_on_gp" in codes
    assert rt.main(["--target-yaml", str(path), "--repo-root", str(REPO_ROOT),
                    "--json"]) == 0


def test_cli_advisory_only_target_passes_strict(tmp_path):
    source = REPO_ROOT / "delivery/targets/qemu/arm64_rtos_mmu_lite_budget_headless.yaml"
    raw = yaml.safe_load(source.read_text(encoding="utf-8"))
    raw["name"] = "synthetic_rt_advisory_only"
    defs = raw["build"]["cmake_defs"]
    defs["BHARAT_SCHED_BUDGET_REQUIRED"] = "OFF"
    defs["BHARAT_SCHED_SYSTEM_BUDGET_US"] = "0"
    defs["BHARAT_SCHED_LOCK_BUDGET_US"] = "0"
    path = tmp_path / "synthetic_rt_advisory_only.yaml"
    path.write_text(yaml.safe_dump(raw, sort_keys=False), encoding="utf-8")
    out = tmp_path / "advisory-out"
    rc = rt.main(["--target-yaml", str(path), "--repo-root", str(REPO_ROOT),
                  "--output-dir", str(out), "--strict"])
    assert rc == 0
    report = json.loads((out / rt.REPORT_JSON_NAME).read_text(encoding="utf-8"))
    target = report["targets"][0]
    assert target["status"] == rt.STATUS_VALID
    assert target["violation_count"] == 0
    assert target["advisory_count"] >= 1


def test_cli_missing_target_returns_input_error(tmp_path):
    rc = rt.main(["--target-yaml", str(tmp_path / "missing.yaml"), "--repo-root", str(REPO_ROOT)])
    assert rc == 2


def test_malformed_yaml_file_is_reported_invalid(tmp_path):
    bad = tmp_path / "broken.yaml"
    bad.write_text("name: [unclosed\n", encoding="utf-8")
    target = rt.evaluate_target_file(bad, repo_root=REPO_ROOT, rel_path="delivery/targets/qemu/broken.yaml")
    assert target["status"] == rt.STATUS_INVALID
    assert has_finding(target, "malformed_yaml", rt.SEVERITY_VIOLATION)
    assert target["partition"]["cpus"] == []
    out = tmp_path / "broken-out"
    assert rt.main(["--target-yaml", str(bad), "--repo-root", str(REPO_ROOT),
                    "--output-dir", str(out), "--strict"]) == 1
    report = json.loads((out / rt.REPORT_JSON_NAME).read_text(encoding="utf-8"))
    assert report["targets"][0]["findings"][0]["code"] == "malformed_yaml"


# ---------------------------------------------------------------------------
# Real repository targets and audit
# ---------------------------------------------------------------------------


def test_real_repo_audit_discovers_all_targets_and_groups(repo_report):
    summary = repo_report["summary"]
    total = summary["total_targets"]
    assert total >= 100
    assert repo_report["scope"]["selection"] == "all"
    assert all(t["path"].startswith("delivery/targets/") for t in repo_report["targets"])
    groups = summary["groups"]
    assert set(groups["architecture"]) == set(rt.ARCHITECTURES)
    assert sum(groups["architecture"].values()) == total
    assert set(groups["execution_profile"]) == set(rt.EXECUTION_PROFILES)
    assert sum(groups["execution_profile"].values()) == total
    assert set(groups["memory_model"]) == {"MPU", "MMU_LITE", "MMU_FULL"}
    assert sum(groups["memory_model"].values()) == total
    assert set(groups["cpu_scale"]) == {"SINGLE_CORE", "SMP", "UNKNOWN"}
    assert sum(groups["cpu_scale"].values()) == total
    assert sum(groups["native_linux"].values()) == total
    assert groups["native_linux"]["native"] > 0
    assert groups["native_linux"]["linux"] > 0


def reservation_list(defs: dict, kind: str) -> list[int]:
    return [int(v) for v in str(defs.get(f"BHARAT_SCHED_{kind}_BUDGET_US", "0")).split(";")]


def test_real_repo_budget_targets_report_what_their_yaml_says(repo_report):
    """A product may change its numbers. The report has to follow the target, not this test."""
    checked = 0
    for target in repo_report["targets"]:
        if target["strict_budget_enforcement"]["value"] is not True:
            continue
        raw = yaml.safe_load((REPO_ROOT / target["path"]).read_text(encoding="utf-8"))
        defs = raw["build"]["cmake_defs"]
        system, lock = reservation_list(defs, "SYSTEM"), reservation_list(defs, "LOCK")
        assert target["status"] == rt.STATUS_VALID, target["name"]
        assert target["system_reservations_us"]["entries"] == system, target["name"]
        assert target["lock_reservations_us"]["entries"] == lock, target["name"]
        period = target["system_reservation_period_us"]["value"]
        assert period == int(defs.get("BHARAT_SCHED_SYSTEM_PERIOD_US", 10000))
        for cpu, row in enumerate(target["partition"]["cpus"]):
            kept = (system[min(cpu, len(system) - 1)], lock[min(cpu, len(lock) - 1)])
            assert (row["configured_system_reservation_us"],
                    row["configured_lock_reservation_us"]) == kept, (target["name"], cpu)
            assert row["unreserved_capacity_us"] == period - sum(kept), (target["name"], cpu)
        checked += 1
    assert checked >= 8


def test_real_repo_budget_targets_have_expected_partitions(repo_report):
    by_name = {t["name"]: t for t in repo_report["targets"]}
    one_cpu = by_name["arm64_rtos_mmu_lite_budget_headless"]["partition"]["cpus"]
    assert [c["role"] for c in one_cpu] == ["SYSTEM"]
    assert one_cpu[0]["allowed_sched_classes"] == ["SYSTEM", "FIFO_RT", "DEADLINE_RT", "FAIR"]
    mix = by_name["riscv32_mmu_lite_smp_budget_headless"]["partition"]["cpus"]
    assert [c["role"] for c in mix] == ["SYSTEM", "REALTIME", "REALTIME", "BEST_EFFORT"]


def lock_target(lock: object, **options) -> dict:
    return evaluate(make_target(defs={"BHARAT_SCHED_LOCK_BUDGET_US": lock}, **options))


def test_lock_reservation_reduces_unreserved_capacity():
    target = lock_target("0;500", reservation="1000;250")
    assert target["status"] == rt.STATUS_VALID
    cpus = target["partition"]["cpus"]
    assert [c["configured_lock_reservation_us"] for c in cpus] == [0, 500, 500, 500]
    assert [c["unreserved_capacity_us"] for c in cpus] == [9000, 9250, 9250, 9250]
    assert [c["reservation_percent"] for c in cpus] == [10.0, 7.5, 7.5, 7.5]


@pytest.mark.parametrize("lock, options, code", [
    ("", {}, "malformed_lock_reservation_list"),
    ("500;-1", {}, "malformed_lock_reservation_list"),
    ("10000", {}, "lock_reservation_not_below_period"),
    ("500", {"strict": False}, "lock_reservation_without_strict_policy"),
    ("4000", {"reservation": "0;6000"}, "reservations_leave_no_time"),
])
def test_lock_reservation_rules_of_cmake_are_violations(lock, options, code):
    target = lock_target(lock, **options)
    assert target["status"] == rt.STATUS_INVALID
    assert has_finding(target, code, rt.SEVERITY_VIOLATION)


def test_unused_lock_reservation_entries_are_advisory():
    target = lock_target("0;500", smp=1)
    assert target["status"] == rt.STATUS_VALID
    assert has_finding(target, "unused_lock_reservation_entries", rt.SEVERITY_ADVISORY)


def test_real_repo_audit_finds_execution_profile_mismatches(repo_report):
    assert repo_report["invalid_targets"] == [
        "arm32_micro",
        "arm32_small",
        "arm64_renode_ecu_fan",
        "riscv32_micro",
        "riscv32_small",
        "stm32f4_discovery",
    ]
    by_name = {t["name"]: t for t in repo_report["targets"]}
    for name in repo_report["invalid_targets"]:
        assert by_name[name]["status"] == rt.STATUS_INVALID
        assert has_finding(by_name[name], "execution_profile_mismatch", rt.SEVERITY_VIOLATION)


def test_real_repo_audit_migration_candidates(repo_report):
    by_name = {t["name"]: t for t in repo_report["targets"]}
    candidates = repo_report["product_migration_candidates"]
    expected = sorted(
        name for name, target in by_name.items()
        if target["execution_profile"]["resolved"]["value"] in ("RT", "MIX")
        and target["strict_budget_enforcement"]["value"] is False
    )
    assert candidates == expected
    # How many there are changes with every product that moves
    strict = [n for n, t in by_name.items() if t["strict_budget_enforcement"]["value"] is True]
    assert sorted(repo_report["strict_budget_enabled_targets"]) == sorted(strict)
    assert len(strict) >= 8
    assert "arm64_rtos_mmu_lite_smp_budget_headless" not in candidates
    assert "riscv32_mmu_lite_smp_budget_headless" not in candidates
    keeps_time = [
        n for n, t in by_name.items() if any(v > 0 for v in t["system_reservations_us"]["entries"])
    ]
    assert sorted(repo_report["system_reservation_enabled_targets"]) == sorted(keeps_time)
    assert len(keeps_time) >= 4


def test_real_repo_unresolved_metadata_is_reported(repo_report):
    unresolved = [
        t for t in repo_report["targets"]
        if t["status"] == rt.STATUS_UNRESOLVED or t["missing_evidence"]
    ]
    names = {t["name"] for t in unresolved}
    assert "arm64_renode_ecu_fan" in names
    assert "stm32f4_discovery" in names
    for target in unresolved:
        if target["kind"] == "renode_target":
            assert "cpu_count" in target["missing_evidence"]
            assert has_finding(target, "cpu_count_unknown", rt.SEVERITY_UNSUPPORTED)


def test_real_repo_pack_target_uses_resolved_services(repo_report):
    by_name = {t["name"]: t for t in repo_report["targets"]}
    target = by_name["arm64_industrial_conveyor_headless"]
    assert target["resolution"]["resolved"] is True
    services = {s["name"] for s in target["configured_services"]}
    assert "conveyor_simulator" in services
    assert "sensor_hub" in services
    assert target["runtime_model"]["value"] == "static"


def test_real_repo_targets_are_not_modified(tmp_path):
    relative = "delivery/targets/qemu/arm64_rtos_mmu_lite_smp_budget_headless.yaml"
    path = REPO_ROOT / relative
    before = path.read_bytes()
    out = tmp_path / "readonly-out"
    rc = rt.main(["--target-yaml", relative, "--repo-root", str(REPO_ROOT),
                  "--output-dir", str(out)])
    assert rc == 0
    assert path.read_bytes() == before
