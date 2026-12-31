"""Tests for the product portfolio matrix and dependency analysis (BH-DEL-015A).

Unit scenarios use small synthetic fixtures (packs, boards, in-memory registry parts).
The repository integration test runs against the actual developer inventory without
invoking any compiler, build system, emulator or hardware tool.
"""

from __future__ import annotations

import copy
import json
import shutil
from pathlib import Path

import pytest
import yaml

from tools.board.catalogue import BoardCatalogue, BoardEntry
from tools.pack_resolver.registry import Part, Registry
from tools.pack_resolver.resolver import BLOCKED, REFUSED, RESOLVED
from tools.product import portfolio_matrix as pm

REAL_ROOT = Path(__file__).resolve().parents[3]
INDUSTRIES = {
    "agriculture",
    "ai_compute",
    "automotive",
    "energy",
    "industrial",
    "mobile",
    "semiconductor",
}


# ---------------------------------------------------------------------------
# Synthetic fixture helpers
# ---------------------------------------------------------------------------


def _deep_update(base: dict, overrides: dict) -> dict:
    for key, value in overrides.items():
        if isinstance(value, dict) and isinstance(base.get(key), dict):
            _deep_update(base[key], value)
        else:
            base[key] = value
    return base


def _default_pack(pack_id: str = "industrial/sample") -> dict:
    return {
        "schema_version": 1,
        "product": {"name": f"Sample {pack_id}", "pack": pack_id},
        "target": {"architecture": "arm64", "board": "board-a", "cpus": 1},
        "profiles": {
            "memory": "MMU_LITE",
            "runtime": "static",
            "execution": "RT",
            "personality": "NATIVE",
            "display": "none",
        },
        "kernel_facilities": {
            "required": ["capability_checks", "memory_protection", "privilege_checks"]
        },
        "drivers": {},
        "services": {"required": ["rt_task"]},
        "protocols": {},
        "applications": {},
        "hardware": {"required": ["network"]},
        "grants": {"rt_task": ["endpoint", "process"]},
        "resource_policy": {
            "max_processes": 8,
            "max_threads": 16,
            "max_ipc_endpoints": 32,
            "ram_kib": 65536,
        },
        "validation": {"require": ["boot"]},
    }


def _part(part_id: str, section: str = "kernel_facilities", **kwargs) -> Part:
    defaults = {
        "summary": f"Test component {part_id}",
        "exists": True,
        "proof": ["SEC_OK"],
    }
    defaults.update(kwargs)
    return Part(id=part_id, section=section, **defaults)


def _base_parts(extra: dict | None = None) -> dict:
    parts = {
        "capability_checks": _part("capability_checks", always_on=True, proof=["SEC_OK"]),
        "memory_protection": _part("memory_protection", always_on=True, proof=["SEC_OK"]),
        "privilege_checks": _part("privilege_checks", always_on=True, proof=["SEC_OK"]),
        "rt_task": _part(
            "rt_task",
            section="services",
            runtimes=["static"],
            grants=["endpoint", "process"],
            uses={"processes": 1, "threads": 1, "ipc_endpoints": 2},
            proof=["RT_OK"],
        ),
    }
    if extra:
        parts.update(extra)
    return parts


def _registry(extra_parts: dict | None = None, boot_tests=None) -> Registry:
    return Registry(
        parts=_base_parts(extra_parts),
        architectures={
            "arm64": {"memory": ["MMU_LITE", "MMU_FULL"]},
            "x86_64": {"memory": ["MMU_FULL", "MMU_LITE"]},
        },
        boards={},
        boot_tests=boot_tests if boot_tests is not None else [
            ("synthetic_boot_a", ("arm64", "board-a", "MMU_LITE", "static"), {"SEC_OK", "RT_OK"})
        ],
        capability_kinds={"endpoint", "process", "bootstrap", "vm_space"},
        inputs={"fixture": "synthetic"},
    )


def _board(
    board_id: str = "board-a",
    architectures: tuple = ("arm64",),
    memory_models: tuple = ("MMU_LITE", "MMU_FULL"),
    available_cpus: int = 4,
    ram_kib: int | None = 131072,
    hardware: tuple = ("serial", "timer", "interrupt_controller", "network"),
    qualification_status: str = "MANIFEST_VALIDATED",
    qualification_evidence: list | None = None,
) -> BoardEntry:
    return BoardEntry(
        board_id=board_id,
        display_name=f"Board {board_id}",
        architecture=architectures[0],
        architectures=list(architectures),
        cpu="cortex-a72",
        cpu_family="arm64",
        soc="synthetic-soc",
        available_cpus=available_cpus,
        supported_memory_models=list(memory_models),
        ram_bytes=ram_kib * 1024 if ram_kib is not None else None,
        flash_bytes=None,
        boot_protocols=["linux_arm64"],
        firmware_requirements=[],
        hardware_controllers={},
        hardware_capabilities=list(hardware),
        supported_simulators=["qemu"],
        supported_image_formats=["elf", "raw_bin"],
        target_configs=["delivery/targets/qemu/synthetic.yaml"],
        qualification_status=qualification_status,
        qualification_evidence=(
            list(qualification_evidence)
            if qualification_evidence is not None
            else ["Synthetic fixture evidence only"]
        ),
        simulated=True,
    )


def _catalogue(root: Path, *boards: BoardEntry) -> BoardCatalogue:
    entries = {board.board_id: board for board in boards}
    return BoardCatalogue(entries=entries, alias_map={}, repo_root=root)


def _copy_repo_assets(root: Path) -> None:
    schema_dst = root / "tools" / "schemas" / "pack.schema.yaml"
    schema_dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(REAL_ROOT / "tools" / "schemas" / "pack.schema.yaml", schema_dst)
    footprint_dst = root / "delivery" / "configs" / "footprint" / "footprint_matrix.csv"
    footprint_dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(
        REAL_ROOT / "delivery" / "configs" / "footprint" / "footprint_matrix.csv",
        footprint_dst,
    )


def _write_pack(root: Path, pack_id: str, pack: dict | None = None, raw_text: str | None = None) -> Path:
    path = root / "delivery" / "packs" / f"{pack_id}.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    if raw_text is not None:
        path.write_text(raw_text, encoding="utf-8")
    else:
        path.write_text(yaml.safe_dump(pack, sort_keys=False), encoding="utf-8")
    return path


def _write_target(
    root: Path,
    pack_id: str = "industrial/sample",
    board: str = "board-a",
    arch: str = "arm64",
    memory: str = "MMU_LITE",
    execution: str = "rt",
    personality: str = "native",
    runtime: str = "static",
    smp: int = 1,
    ram: str = "64M",
    target_ram_bytes: int | None = None,
) -> Path:
    del target_ram_bytes
    name = f"{pack_id.replace('/', '_')}_{board}"
    target = {
        "name": name,
        "kind": "qemu_target",
        "arch": arch,
        "board": board,
        "device_profile": "custom",
        "personality_profile": personality,
        "execution_profile": execution,
        "pack": pack_id,
        "userspace": {"runtime_model": runtime},
        "build": {
            "cmake_defs": {
                "BHARAT_PROFILE_MMU_FULL": "ON" if memory == "MMU_FULL" else "OFF",
                "BHARAT_PROFILE_MMU_LITE": "ON" if memory == "MMU_LITE" else "OFF",
                "BHARAT_PROFILE_MPU_ONLY": "ON" if memory == "MPU_ONLY" else "OFF",
            }
        },
        "kernel": {"canonical_artifacts": {"elf": "kernel/kernel.elf"}},
        "boot": {"protocol": "linux_arm64", "artifact_format": "raw_bin"},
        "run": {"backend": "qemu", "machine": "virt", "smp": smp, "memory": ram},
    }
    path = root / "delivery" / "targets" / "qemu" / f"{name}.yaml"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(yaml.safe_dump(target, sort_keys=False), encoding="utf-8")
    return path


@pytest.fixture
def env(tmp_path):
    _copy_repo_assets(tmp_path)
    boards = [_board("board-a"), _board("board-b")]
    catalogue = _catalogue(tmp_path, *boards)
    registry = _registry()
    return {
        "root": tmp_path,
        "registry": registry,
        "catalogue": catalogue,
    }


def _build(env, **kwargs):
    return pm.build_portfolio_report(
        repo_root=env["root"],
        registry=env["registry"],
        catalogue=env["catalogue"],
        **kwargs,
    )


def _find_config(report, pack_id, board_id):
    for config in report["configurations"]:
        if config["product"]["pack"] == pack_id and config["board"]["board_id"] == board_id:
            return config
    raise AssertionError(f"configuration {pack_id}@{board_id} not found")


def _find_blocker(report, component=None, category=None, key_fragment=None):
    for blocker in report["blockers"]:
        if component is not None and blocker["component"] != component:
            continue
        if category is not None and blocker["category"] != category:
            continue
        if key_fragment is not None and key_fragment not in blocker["blocker_id"]:
            continue
        return blocker
    raise AssertionError(
        f"blocker not found (component={component}, category={category}, key={key_fragment})"
    )


# ---------------------------------------------------------------------------
# WP2: matrix generation
# ---------------------------------------------------------------------------


def test_dynamic_discovery_and_valid_board_pack_combination(env):
    pack = _default_pack("industrial/sample")
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")
    other = _default_pack("automotive/other")
    _write_pack(env["root"], "automotive/other", other)

    report = _build(env)
    assert {item["pack"] for item in report["discovered"]["products"]} == {
        "industrial/sample",
        "automotive/other",
    }
    assert {item["board_id"] for item in report["discovered"]["boards"]} == {
        "board-a",
        "board-b",
    }
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == RESOLVED
    assert config["declared_combination"] is True
    assert config["architecture"] == "arm64"
    assert config["memory_model"] == "MMU_LITE"
    assert config["execution_profile"] == "RT"
    assert config["runtime_model"] == "static"
    assert config["personality"] == "NATIVE"
    assert config["requested_cpus"] == 1
    assert config["required_hardware"] == ["network"]
    assert config["missing_hardware"] == []
    assert "rt_task" in config["components"]["included"]
    assert config["target_availability"]["status"] == "SELECTED"
    assert config["target_availability"]["selected_target"] == (
        "delivery/targets/qemu/industrial_sample_board-a.yaml"
    )
    assert config["product_planning"]["plan_ready"] is True
    assert config["production_ready"] is False
    assert report["summary"]["RESOLVED"] == 2
    assert report["summary"]["plan_ready"] == 1
    assert report["ranked_backlog"]["advisory_only"] is True


def test_missing_target_configuration_is_reported_without_being_resolved_as_ready(env):
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))
    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == RESOLVED
    assert config["target_availability"]["status"] == "MISSING_TARGET"
    assert config["product_planning"]["plan_ready"] is False
    assert report["summary"]["plan_ready"] == 0


def test_architecture_mismatch_is_refused_without_rewriting_the_pack(env):
    catalogue = _catalogue(
        env["root"],
        _board("board-x", architectures=("x86_64",), memory_models=("MMU_FULL", "MMU_LITE")),
    )
    env["catalogue"] = catalogue
    pack = _default_pack("industrial/sample")
    pack["target"]["board"] = "board-x"
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-x")
    assert config["result"] == REFUSED
    assert config["architecture"] == "arm64"  # declared architecture is preserved
    blocker = _find_blocker(report, category="architecture_incompatible")
    assert blocker["blocker_id"] == "unsupported_hardware:architecture_incompatible:arm64"
    assert "industrial/sample" in blocker["affected_products"]


def test_wrong_memory_model_is_refused(env):
    catalogue = _catalogue(env["root"], _board("board-a", memory_models=("MPU_ONLY",)))
    env["catalogue"] = catalogue
    pack = _default_pack("industrial/sample")
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    assert config["memory_model"] == "MMU_LITE"
    blocker = _find_blocker(report, category="memory_model_incompatible")
    assert "MMU_LITE" in blocker["blocker_id"]


def test_insufficient_ram_is_refused(env):
    catalogue = _catalogue(env["root"], _board("board-a", ram_kib=16))
    env["catalogue"] = catalogue
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    blocker = _find_blocker(report, category="memory_capacity_limit")
    assert "ram_kib:65536" in blocker["blocker_id"]


def test_insufficient_cpu_count_is_refused(env):
    catalogue = _catalogue(env["root"], _board("board-a", available_cpus=1))
    env["catalogue"] = catalogue
    pack = _default_pack("industrial/sample")
    pack["target"]["cpus"] = 4
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    blocker = _find_blocker(report, category="cpu_count_limit")
    assert blocker["blocker_id"] == "unsupported_hardware:cpu_count_limit:requires:4"


def test_missing_hardware_capability_is_refused(env):
    catalogue = _catalogue(env["root"], _board("board-a", hardware=("serial", "timer")))
    env["catalogue"] = catalogue
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    blocker = _find_blocker(report, category="hardware_capability_missing")
    assert blocker["blocker_id"] == "unsupported_hardware:hardware_capability:network"


# ---------------------------------------------------------------------------
# WP3: dependency and blocker analysis
# ---------------------------------------------------------------------------


def test_unfinished_component_blocks(env):
    env["registry"] = _registry({
        "can_manager": _part("can_manager", section="services", exists=False, proof=[]),
    })
    pack = _default_pack("industrial/sample")
    pack["services"] = {"required": ["rt_task", "can_manager"]}
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == BLOCKED
    assert "can_manager" in config["components"]["missing_implementations"]
    blocker = _find_blocker(report, component="can_manager", category="missing_component_implementation")
    assert blocker["kind"] == "unfinished"


def test_missing_boot_evidence_blocks(env):
    env["registry"] = _registry({
        "gpio_core": _part("gpio_core", section="drivers", proof=["GPIO_OK"]),
    })
    pack = _default_pack("industrial/sample")
    pack["drivers"] = {"required": ["gpio_core"]}
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == BLOCKED
    blocker = _find_blocker(report, component="gpio_core", category="missing_boot_evidence")
    assert blocker["kind"] == "missing_evidence"
    assert "boot_marker: GPIO_OK" in blocker["evidence_references"]


def test_unknown_component_is_refused(env):
    pack = _default_pack("industrial/sample")
    pack["kernel_facilities"]["required"].append("unknown_thing")
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    blocker = _find_blocker(report, category="unknown_component")
    assert "unknown_thing" in blocker["blocker_id"]


def test_direct_and_transitive_dependencies_are_reported(env):
    env["registry"] = _registry({
        "app_x": _part("app_x", section="services", exists=False, requires=["svc_b"], proof=[]),
        "svc_b": _part("svc_b", section="services", exists=False, requires=["lib_c"], proof=[]),
        "lib_c": _part("lib_c", section="drivers", exists=False, proof=[]),
    })
    pack = _default_pack("industrial/sample")
    pack["services"] = {"required": ["rt_task", "app_x"]}
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")

    report = _build(env)
    app_blocker = _find_blocker(report, component="app_x")
    assert app_blocker["direct_dependencies"] == ["svc_b"]
    assert app_blocker["transitive_dependencies"] == ["lib_c"]
    assert app_blocker["requires_first"] is True
    assert "unfinished:missing_component_implementation:svc_b" in app_blocker["depends_on_blockers"]
    svc_blocker = _find_blocker(report, component="svc_b")
    assert svc_blocker["direct_dependencies"] == ["lib_c"]
    assert svc_blocker["requires_first"] is True


def test_dependency_cycle_is_handled_without_infinite_recursion():
    registry = Registry(
        parts={
            "cycle_a": _part("cycle_a", requires=["cycle_b"]),
            "cycle_b": _part("cycle_b", requires=["cycle_a"]),
        },
        architectures={},
        boards={},
        boot_tests=[],
        capability_kinds=set(),
        inputs={},
    )
    direct, transitive, cycles = pm.dependency_closure(registry, "cycle_a")
    assert direct == ["cycle_b"]
    assert transitive == []
    assert any("cycle_a" in cycle and "cycle_b" in cycle for cycle in cycles)
    summary = pm.build_dependency_summary(registry, [], [])
    assert summary["dependency_cycles"]


def test_duplicate_blockers_are_aggregated_across_boards_and_not_counted_as_products(env):
    env["registry"] = _registry({
        "shared_missing": _part("shared_missing", exists=False, proof=[]),
    })
    for pack_id in ("industrial/one", "automotive/two"):
        pack = _default_pack(pack_id)
        pack["kernel_facilities"]["required"].append("shared_missing")
        _write_pack(env["root"], pack_id, pack)

    report = _build(env, include_all=True)
    blocker = _find_blocker(report, component="shared_missing")
    assert blocker["affected_product_count"] == 2
    assert blocker["affected_products"] == ["automotive/two", "industrial/one"]
    assert blocker["affected_boards"] == ["board-a", "board-b"]
    assert blocker["affected_configuration_count"] == 4
    matching = [item for item in report["blockers"] if item["component"] == "shared_missing"]
    assert len(matching) == 1


def test_required_and_excluded_conflict_is_refused(env):
    pack = _default_pack("industrial/sample")
    pack["services"] = {"required": ["rt_task"], "excluded": ["rt_task"]}
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    assert any("both required and excluded" in reason for reason in config["component_resolution"]["refused_because"])
    blocker = _find_blocker(report, component="rt_task", category="required_excluded_conflict")
    assert blocker["kind"] == "wrong_pack"


def test_mandatory_security_component_exclusion_is_refused_and_reported(env):
    pack = _default_pack("industrial/sample")
    pack["kernel_facilities"] = {
        "required": ["memory_protection", "privilege_checks"],
        "excluded": ["capability_checks"],
    }
    _write_pack(env["root"], "industrial/sample", pack)

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == REFUSED
    blocker = _find_blocker(
        report, component="capability_checks", category="security_component_exclusion"
    )
    security = {
        item["component"]: item
        for item in report["dependency_summary"]["security_components"]
    }
    assert "industrial/sample" in security["capability_checks"]["excluded_by_products"]
    assert "industrial/sample" in security["capability_checks"]["refused_products"]


def test_optional_component_omission_is_reported_without_blocking(env):
    env["registry"] = _registry({
        "i2c_core": _part("i2c_core", section="drivers", proof=["I2C_OK"]),
    })
    pack = _default_pack("industrial/sample")
    pack["drivers"] = {"optional": ["i2c_core"]}
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")

    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == RESOLVED
    assert "i2c_core" in config["components"]["optional_left_out"]
    assert not any(blocker["component"] == "i2c_core" for blocker in report["blockers"])
    omission = next(
        item for item in report["optional_omissions"] if item["component"] == "i2c_core"
    )
    assert omission["affected_products"] == ["industrial/sample"]
    blockers_payload = pm.blocker_report(report)
    assert blockers_payload["advisory_only"] is True
    assert blockers_payload["optional_omissions"]


# ---------------------------------------------------------------------------
# Comparison and determinism
# ---------------------------------------------------------------------------


def test_comparison_detects_newly_resolved_newly_blocked_dependencies_and_evidence(env):
    env["registry"] = _registry({
        "missing_x": _part("missing_x", exists=False, proof=[]),
        "missing_y": _part("missing_y", exists=False, proof=[]),
        "gpio_core": _part("gpio_core", section="drivers", proof=["SEC_OK"]),
        "rt_libc": _part(
            "rt_libc",
            section="services",
            runtimes=["static"],
            grants=["endpoint", "process"],
            proof=["SEC_OK"],
        ),
    })
    pack_a = _default_pack("industrial/one")
    pack_b = _default_pack("automotive/two")
    pack_b["target"]["board"] = "board-a"
    pack_b["kernel_facilities"]["required"].append("missing_y")
    _write_pack(env["root"], "industrial/one", pack_a)
    _write_pack(env["root"], "automotive/two", pack_b)
    _write_target(env["root"], "industrial/one", board="board-a")
    _write_target(env["root"], "automotive/two", board="board-a")
    before = _build(env)
    assert _find_config(before, "industrial/one", "board-a")["result"] == RESOLVED
    assert _find_config(before, "automotive/two", "board-a")["result"] == BLOCKED

    pack_a_after = copy.deepcopy(pack_a)
    pack_a_after["kernel_facilities"]["required"].append("missing_x")
    pack_b_after = copy.deepcopy(pack_b)
    pack_b_after["kernel_facilities"]["required"].remove("missing_y")
    pack_b_after["drivers"] = {"required": ["gpio_core"]}
    pack_b_after["services"]["excluded"] = ["rt_libc"]
    _write_pack(env["root"], "industrial/one", pack_a_after)
    _write_pack(env["root"], "automotive/two", pack_b_after)
    changed_catalogue = _catalogue(
        env["root"],
        _board("board-a", qualification_evidence=["Changed synthetic evidence"]),
        _board("board-b"),
    )
    env["catalogue"] = changed_catalogue
    after = _build(env)

    assert _find_config(after, "industrial/one", "board-a")["result"] == BLOCKED
    assert _find_config(after, "automotive/two", "board-a")["result"] == RESOLVED

    comparison = pm.compare_reports(before, after)
    assert comparison["identical"] is False
    assert comparison["reporting_only"] is False
    assert comparison["measured_runtime_or_size_claims"] is False
    assert any(item["pack"] == "industrial/one" and item["after"] == BLOCKED for item in comparison["newly_blocked"])
    assert any(item["pack"] == "automotive/two" and item["after"] == RESOLVED for item in comparison["newly_resolved"])
    assert comparison["changed_required_components"]
    assert any(
        item["pack"] == "automotive/two" and "rt_libc" in item["added"].get("services", [])
        for item in comparison["changed_excluded_components"]
    )
    assert any(
        item["pack"] == "automotive/two" and "gpio_core" in item["added_included"]
        for item in comparison["component_dependency_changes"]
    )
    assert any(
        item.get("scope") == "board" and item.get("board") == "board-a"
        for item in comparison["changed_qualification_evidence"]
    )


def test_comparison_detects_newly_refused_product_and_new_security_conflict(env):
    pack = _default_pack("industrial/sample")
    _write_pack(env["root"], "industrial/sample", pack)
    _write_target(env["root"], "industrial/sample")
    before = _build(env)

    after_pack = copy.deepcopy(pack)
    after_pack["kernel_facilities"] = {
        "required": ["memory_protection", "privilege_checks"],
        "excluded": ["capability_checks"],
    }
    _write_pack(env["root"], "industrial/sample", after_pack)
    after = _build(env)

    comparison = pm.compare_reports(before, after)
    assert any(item["pack"] == "industrial/sample" and item["after"] == REFUSED for item in comparison["newly_refused"])
    conflicts = comparison["new_security_policy_conflicts"]
    assert conflicts and any("security, which no pack can leave out" in conflict for item in conflicts for conflict in item["conflicts"])


def test_comparison_distinguishes_reporting_format_only_changes(env):
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))
    _write_target(env["root"], "industrial/sample")
    report = _build(env)

    identical = pm.compare_reports(report, report)
    assert identical["identical"] is True
    assert identical["reporting_only"] is False
    assert identical["summary"]["semantic_changes"] == 0

    reformatted = copy.deepcopy(report)
    reformatted["schema_version"] = "9.9.9"
    reformatted["source_revision"] = "different-revision-metadata"
    comparison = pm.compare_reports(report, reformatted)
    assert comparison["reporting_only"] is True
    assert comparison["identical"] is False
    assert comparison["summary"]["semantic_changes"] == 0
    assert set(comparison["format_differences"]) == {"schema_version", "source_revision"}


def test_report_generation_is_deterministic(env):
    for pack_id in ("industrial/one", "automotive/two"):
        _write_pack(env["root"], pack_id, _default_pack(pack_id))
        _write_target(env["root"], pack_id)
    first = _build(env, include_all=True)
    second = _build(env, include_all=True)
    assert first == second
    assert first["result_sha256"] == second["result_sha256"]
    assert json.dumps(first, sort_keys=True) == json.dumps(second, sort_keys=True)
    assert pm.render(first, "json") == pm.render(second, "json")
    assert pm.render(first, "markdown") == pm.render(second, "markdown")


# ---------------------------------------------------------------------------
# Malformed input and honest qualification status
# ---------------------------------------------------------------------------


def test_malformed_pack_is_recorded_as_refused_without_crashing(env):
    _write_pack(env["root"], "industrial/sample", raw_text="product: [unterminated\n")
    report = _build(env)
    product = next(item for item in report["discovered"]["products"] if item["pack"] == "industrial/sample")
    assert product["error"]
    config = next(
        item for item in report["configurations"] if item["product"]["pack"] == "industrial/sample"
    )
    assert config["result"] == REFUSED
    assert config["component_resolution"]["refused_because"]
    assert any(blocker["affected_products"] == ["industrial/sample"] for blocker in report["blockers"])
    assert report["summary"]["REFUSED"] == 1


def test_malformed_comparison_input_returns_error(tmp_path):
    with pytest.raises(ValueError, match="malformed"):
        pm.compare_reports({"configurations": []}, {})
    with pytest.raises(ValueError, match="malformed"):
        pm.compare_reports({"configurations": "not-a-list", "discovered": {}}, {})

    bad = tmp_path / "bad.json"
    bad.write_text("{not valid json", encoding="utf-8")
    good = tmp_path / "good.json"
    good.write_text(json.dumps({"configurations": [], "discovered": {}}), encoding="utf-8")
    assert pm.main(["--compare", str(good), str(bad)]) == 2
    with pytest.raises((OSError, ValueError, json.JSONDecodeError)):
        pm.load_report(bad)


def test_qualification_status_is_honest_and_separate_from_resolution(env):
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))
    _write_target(env["root"], "industrial/sample")
    report = _build(env)
    config = _find_config(report, "industrial/sample", "board-a")
    assert config["result"] == RESOLVED
    assert config["production_ready"] is False
    evidence = config["qualification_evidence"]
    assert evidence["board_qualification_status"] == "MANIFEST_VALIDATED"
    assert evidence["runtime_qualified"] is False
    assert evidence["hardware_qualified"] is False
    assert evidence["emulator_verified"] is False
    assert evidence["built"] is False
    assert report["summary"]["runtime_qualified"] == 0
    assert report["summary"]["hardware_qualified"] == 0
    assert "does not prove" in report["disclaimer"]
    assert "not an estimate" in report["ranked_backlog"]["advisory_note"]


# ---------------------------------------------------------------------------
# Rendering, CLI and actual repository integration
# ---------------------------------------------------------------------------


def test_renderers_cover_matrix_blockers_dependencies_comparison_and_csv(env):
    _write_pack(env["root"], "industrial/sample", _default_pack("industrial/sample"))
    _write_target(env["root"], "industrial/sample")
    report = _build(env)
    assert "Product Portfolio Compatibility Matrix" in pm.render(report, "markdown")
    assert "RESOLVED=1" in pm.render(report, "text")
    json_text = pm.render(report, "json")
    assert json.loads(json_text)["kind"] == pm.MATRIX_KIND
    blocker_payload = pm.blocker_report(report)
    assert "Common Product Blockers" in pm.render(blocker_payload, "markdown", "blockers")
    dependency_payload = pm.dependency_report(report)
    assert "Product Dependency Summary" in pm.render(dependency_payload, "markdown", "dependencies")
    comparison = pm.compare_reports(report, report)
    assert "Product Portfolio Comparison" in pm.render(comparison, "markdown", "comparison")
    csv_text = pm.matrix_csv(report)
    lines = csv_text.strip().splitlines()
    assert lines[0].startswith("product_pack,industry,board_id")
    assert len(lines) == 2


def test_cli_commands_on_actual_repository(capsys):
    rc = pm.main(["--industry", "automotive", "--format", "json"])
    assert rc == 0
    matrix = json.loads(capsys.readouterr().out)
    assert matrix["kind"] == pm.MATRIX_KIND
    assert matrix["summary"]["products"] == 1
    assert {item["pack"] for item in matrix["discovered"]["products"]} == {"automotive/gateway"}
    assert all(config["result"] in (RESOLVED, BLOCKED, REFUSED) for config in matrix["configurations"])

    rc = pm.main(["--arch", "arm64", "--format", "text"])
    assert rc == 0
    arm64_text = capsys.readouterr().out
    assert "Product portfolio matrix:" in arm64_text

    rc = pm.main(["--blockers", "--industry", "automotive", "--format", "markdown"])
    assert rc == 0
    blockers_md = capsys.readouterr().out
    assert "Common Product Blockers" in blockers_md
    assert "analysis advice" in blockers_md.lower() or "analytical advice" in blockers_md.lower()

    rc = pm.main(["--deps", "--industry", "automotive", "--format", "json"])
    assert rc == 0
    deps = json.loads(capsys.readouterr().out)
    assert deps["kind"] == pm.DEPENDENCY_KIND
    assert deps["dependency_graph_summary"]["components"] > 0


def test_actual_repository_portfolio_inventory(capsys, tmp_path):
    report = pm.build_portfolio_report(repo_root=REAL_ROOT)
    assert report["kind"] == pm.MATRIX_KIND
    products = {item["pack"] for item in report["discovered"]["products"]}
    assert len(products) >= 11
    assert {pack.split("/", 1)[0] for pack in products} == INDUSTRIES
    assert len(report["discovered"]["boards"]) >= 8
    assert report["summary"]["configurations"] == len(report["configurations"])
    assert report["summary"]["products"] == len(products)
    assert report["summary"]["RESOLVED"] + report["summary"]["BLOCKED"] + report["summary"]["REFUSED"] == len(report["configurations"])
    assert all(config["result"] in (RESOLVED, BLOCKED, REFUSED) for config in report["configurations"])
    assert all(config["production_ready"] is False for config in report["configurations"])
    assert report["blockers"]
    assert report["ranked_backlog"]["advisory_only"] is True
    assert report["ranked_backlog"]["items"]
    assert report["dependency_summary"]["product_dependencies"]
    assert report["dependency_summary"]["security_components"]
    assert report["summary"]["runtime_qualified"] == 0
    assert report["summary"]["hardware_qualified"] == 0
    assert report["source_revision"] != ""
    first_json = pm.render(report, "json")
    second_report = pm.build_portfolio_report(repo_root=REAL_ROOT)
    assert pm.render(second_report, "json") == first_json

    csv_path = tmp_path / "matrix.csv"
    md_path = tmp_path / "matrix.md"
    assert pm.main(["--industry", "automotive", "--format", "markdown", "--report", str(md_path)]) == 0
    capsys.readouterr()
    assert md_path.read_text(encoding="utf-8").startswith("# Product Portfolio Compatibility Matrix")
    assert pm.main(["--industry", "industrial", "--csv", str(csv_path)]) == 0
    capsys.readouterr()
    assert "product_pack,industry,board_id" in csv_path.read_text(encoding="utf-8")
