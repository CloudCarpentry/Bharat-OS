"""The pack resolver: wrong packs are refused with the right reason, unfinished parts block,
and the same inputs give the same answer."""

import copy
import dataclasses
import json
import subprocess
import sys
from pathlib import Path

import pytest
import yaml

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT))

from tools.build.service_graph import GUI_LEVELS  # noqa: E402
from tools.pack_resolver import __main__ as command_line  # noqa: E402
from tools.pack_resolver import facts  # noqa: E402
from tools.pack_resolver.registry import COMPONENTS, BrokenList, load_registry  # noqa: E402
from tools.pack_resolver.resolver import load_pack, pack_files, resolve_pack  # noqa: E402

MONITOR = REPO_ROOT / "delivery/packs/industrial/monitor.yaml"
CONVEYOR = REPO_ROOT / "delivery/packs/industrial/conveyor.yaml"
INDUSTRIES = {"industrial", "automotive", "energy", "semiconductor", "agriculture", "ai_compute", "mobile"}


@pytest.fixture(scope="module")
def registry():
    return load_registry(REPO_ROOT)


@pytest.fixture
def pack():
    return load_pack(MONITOR)


def refusals(pack, registry, **kwargs):
    answer = resolve_pack(pack, registry, REPO_ROOT, **kwargs)
    assert answer["result"] == "REFUSED", answer["blocked_because"]
    assert set(answer) == {"result_version", "product", "requested_pack", "qualification", "result",
                           "refused_because", "blocked_because", "problems", "inputs_sha256", "result_sha256"}
    return answer["refused_because"]


def blockers(pack, registry):
    answer = resolve_pack(pack, registry, REPO_ROOT)
    assert answer["result"] == "BLOCKED", answer["refused_because"]
    assert "build" not in answer, "nothing can be built from a blocked pack"
    return answer["blocked_because"]


def resolved(pack, registry):
    answer = resolve_pack(pack, registry, REPO_ROOT)
    assert answer["result"] == "RESOLVED", answer["refused_because"] + answer["blocked_because"]
    return answer


# The packs of the repository


def test_every_industry_has_a_pack():
    assert {path.parent.name for path in pack_files(REPO_ROOT)} == INDUSTRIES


@pytest.mark.parametrize("path", pack_files(REPO_ROOT), ids=lambda p: f"{p.parent.name}/{p.stem}")
def test_sample_packs_give_an_honest_answer(path, registry):
    answer = resolve_pack(load_pack(path), registry, REPO_ROOT, f"{path.parent.name}/{path.stem}")
    expected = "RESOLVED" if path in (MONITOR, CONVEYOR) else "BLOCKED"
    assert answer["result"] == expected, answer["refused_because"]
    assert answer["qualification"] == "NOT_RUN"
    assert set(answer["validation"].values()) == {"NOT_RUN"}


def test_the_monitor_has_what_its_file_says(pack, registry):
    answer = resolved(pack, registry)
    assert answer["build"]["services"] == ["rt_task"]
    switches = answer["build"]["switches"]
    assert [name for name, state in switches.items() if state == "ON"] == [
        "BHARAT_ENABLE_DRIVER_SERIAL_PL011"]
    for name in answer["excluded_components"]:
        switch = registry.parts[name].switch
        assert switch is None or switches[switch] == "OFF"
    assert not set(answer["excluded_components"]) & set(answer["included_components"])
    assert "BHARAT_ENABLE_SHARED_MEMORY" not in switches, "nothing reads this switch"
    assert answer["resource_budgets"]["least_use"] == {"processes": 2, "threads": 2, "ipc_endpoints": 2}
    assert answer["included_components"]["memory_protection"]["shown_by"] == [
        "arm64_rtos_mmu_lite_budget_headless", "arm64_rtos_mmu_lite_conveyor_headless",
        "arm64_rtos_mmu_lite_headless", "arm64_rtos_mmu_lite_smp_budget_headless",
        "arm64_rtos_mmu_lite_smp_fault_headless", "arm64_rtos_mmu_lite_smp_headless",
        "arm64_rtos_mmu_lite_watchdog_headless"]


# Wrong packs


@pytest.mark.parametrize("part", ["capability_checks", "memory_protection", "privilege_checks"])
def test_security_cannot_be_left_out(part, pack, registry):
    pack["kernel_facilities"]["required"].remove(part)
    pack["kernel_facilities"]["excluded"].append(part)
    assert refusals(pack, registry) == [f"{part}: security, which no pack can leave out"]


@pytest.mark.parametrize("part", ["capability_checks", "memory_protection", "privilege_checks"])
def test_security_is_there_without_being_asked_for(part, pack, registry):
    pack["kernel_facilities"]["required"].remove(part)
    assert resolved(pack, registry)["included_components"][part]["because"] == "security, in every image"


def test_a_part_without_a_switch_cannot_be_left_out(pack, registry):
    pack["kernel_facilities"]["excluded"].append("program_threads")
    assert refusals(pack, registry) == [
        "program_threads: every image has this part, because it has no build switch"]


def test_a_switch_without_effect_is_not_believed(pack, registry):
    pack["kernel_facilities"]["excluded"].append("shared_memory")
    assert refusals(pack, registry) == [
        "shared_memory: every image has this part, because nothing reads its switch "
        "BHARAT_ENABLE_SHARED_MEMORY"]


def test_the_console_of_the_board_cannot_be_left_out(pack, registry):
    pack["drivers"] = {"excluded": ["serial_pl011"]}
    assert refusals(pack, registry) == [
        "serial_pl011: the build always adds this part for qemu-virt-arm64"]


@pytest.mark.parametrize("change, reason", [
    ({"architecture": "sparc"}, "target: unknown architecture sparc"),
    ({"board": "toaster"}, "target: unknown board toaster"),
    ({"board": "mps3-an536"}, "target: the board mps3-an536 is not arm64"),
])
def test_wrong_machine(change, reason, pack, registry):
    pack["target"].update(change)
    assert refusals(pack, registry) == [reason]


@pytest.mark.parametrize("architecture, board, memory, reason", [
    ("arm32", "qemu-virt-arm32", "MMU_FULL", "target: arm32 has no MMU_FULL, only MMU_LITE and MPU_ONLY"),
    ("riscv32", "virt", "MMU_FULL", "target: riscv32 has no MMU_FULL, only MMU_LITE and MPU_ONLY"),
    ("arm64", "qemu-virt-arm64", "MPU_ONLY", "target: arm64 has no MPU_ONLY, only MMU_FULL and MMU_LITE"),
])
def test_wrong_memory_model(architecture, board, memory, reason, pack, registry):
    pack["target"] = {"architecture": architecture, "board": board, "cpus": 1}
    pack["profiles"]["memory"] = memory
    assert refusals(pack, registry) == [reason]


def test_a_part_that_needs_another_memory_model(pack, registry):
    pack["kernel_facilities"]["required"].append("demand_paging")
    assert refusals(pack, registry) == [
        "demand_paging: does not work with MMU_LITE (required by the pack)"]


def test_a_program_of_another_runtime(pack, registry):
    pack["services"]["required"].append("namesvc")
    pack["grants"]["namesvc"] = ["endpoint", "process"]
    assert any(reason.startswith("namesvc: cannot start in the static runtime, only in light or full")
               for reason in refusals(pack, registry))


def test_unknown_part(pack, registry):
    pack["services"]["required"].append("coffee_maker")
    assert refusals(pack, registry) == ["services: unknown part coffee_maker"]


def test_part_in_the_wrong_section(pack, registry):
    pack["services"]["required"].append("virtio_net")
    pack["drivers"]["excluded"].remove("virtio_net")
    assert refusals(pack, registry) == ["services: virtio_net belongs to drivers"]


def test_part_both_required_and_excluded(pack, registry):
    pack["services"]["excluded"].append("rt_task")
    assert refusals(pack, registry) == ["services: rt_task is both required and excluded"]


def test_a_needed_part_is_excluded(pack, registry):
    pack["drivers"]["excluded"].remove("virt_can")
    pack["drivers"]["required"].append("virt_can")
    assert "can_core: excluded by the pack, but required by virt_can" in refusals(pack, registry)


def test_the_personality_needs_its_layer(pack, registry):
    pack["profiles"]["personality"] = "LINUX"
    assert "linux_layer: excluded by the pack, but the personality is LINUX" in refusals(pack, registry)


def test_the_screen_needs_its_driver(pack, registry):
    pack["profiles"]["display"] = "single"
    assert "screen_output: excluded by the pack, but the display is single" in refusals(pack, registry)


@pytest.mark.parametrize("level", sorted(GUI_LEVELS))
def test_each_gui_level_has_its_programs(level, registry):
    pack = facts.load_yaml(REPO_ROOT / "delivery/packs/ai_compute/node.yaml")
    pack["profiles"]["display"] = level
    included = resolve_pack(pack, registry, REPO_ROOT)["included_components"]
    programs = {name for name in included if name in GUI_LEVELS["windows"]}
    assert programs == set(GUI_LEVELS[level])
    assert ("screen_output" in included) == (level != "none")


def test_a_small_lcd_exists_only_in_the_simulator(pack, registry):
    pack["profiles"]["display"] = "lcd"
    assert blockers(pack, registry) == ["profiles: display lcd is only in the simulator, no image has it"]


def test_missing_hardware(pack, registry):
    pack["hardware"] = {"required": ["can_controller"]}
    assert refusals(pack, registry) == ["hardware: qemu-virt-arm64 has no can_controller"]


def test_a_driver_for_hardware_that_the_board_lacks(pack, registry):
    pack["target"] = {"architecture": "arm32", "board": "mps3-an536", "cpus": 1}
    pack["profiles"]["memory"] = "MPU_ONLY"
    pack["drivers"] = {"required": ["virtio_net"]}
    assert refusals(pack, registry) == [
        "virtio_net: needs network, which mps3-an536 does not have (required by the pack)"]


@pytest.mark.parametrize("grants, reason", [
    ({}, "grants: rt_task needs endpoint, process"),
    ({"rt_task": ["endpoint"]}, "grants: rt_task needs process"),
    ({"rt_task": ["endpoint", "process", "bootstrap"]}, "grants: rt_task does not need bootstrap"),
    ({"rt_task": ["endpoint", "process"], "rt_libc": ["endpoint"]},
     "grants: rt_libc is not a program of this image"),
])
def test_grants_are_exactly_what_the_programs_need(grants, reason, pack, registry):
    pack["grants"] = grants
    assert refusals(pack, registry) == [reason]


def test_unknown_kind_of_capability(pack, registry):
    pack["grants"]["rt_task"].append("everything")
    assert "grants: the kernel has no capability kind everything (rt_task)" in refusals(pack, registry)


@pytest.mark.parametrize("name, too_small", [("processes", 1), ("threads", 1), ("ipc_endpoints", 1)])
def test_budget_below_what_the_programs_need(name, too_small, pack, registry):
    pack["resource_policy"][f"max_{name}"] = too_small
    assert refusals(pack, registry) == [
        f"resource_policy: max_{name} is {too_small}, but the programs need at least 2"]
    pack["resource_policy"][f"max_{name}"] = 2
    resolved(pack, registry)


def test_footprint(pack, registry):
    pack["target"] = {"architecture": "riscv32", "board": "virt", "cpus": 1}
    pack["profiles"].update(memory="MPU_ONLY", footprint="small_riscv32")
    pack["drivers"] = {}
    pack["kernel_facilities"]["excluded"] = []
    pack["resource_policy"].update(ram_kib=512, kernel_ram_kib=511)
    resolved(pack, registry)
    pack["resource_policy"]["ram_kib"] = 511
    assert refusals(pack, registry) == [
        "footprint: small_riscv32 needs 512 KiB of RAM, the pack allows 511"]
    pack["resource_policy"]["ram_kib"] = 512
    pack["profiles"]["footprint"] = "micro_arm32"
    assert refusals(pack, registry) == ["footprint: micro_arm32 is for arm32"]
    pack["profiles"]["footprint"] = "pocket"
    assert refusals(pack, registry) == ["footprint: unknown profile pocket"]
    pack["profiles"].update(memory="MMU_LITE", footprint="small_riscv32")
    assert "footprint: small_riscv32 is for MPU_ONLY" in refusals(pack, registry)


def test_a_size_budget_needs_numbers(pack, registry):
    del pack["resource_policy"]["kernel_ram_kib"]
    assert refusals(pack, registry) == ["validation: size_budget needs kernel_ram_kib in resource_policy"]
    pack["validation"]["require"].remove("size_budget")
    resolved(pack, registry)
    pack["resource_policy"]["kernel_ram_kib"] = pack["resource_policy"]["ram_kib"] + 1
    assert refusals(pack, registry) == ["resource_policy: kernel_ram_kib is more than ram_kib"]


def test_all_reasons_are_listed(pack, registry):
    pack["services"]["required"].append("coffee_maker")
    pack["resource_policy"]["max_threads"] = 1
    pack["grants"] = {}
    assert len(refusals(pack, registry)) == 3


@pytest.mark.parametrize("change, message", [
    (lambda pack: pack.pop("grants"), "'grants' is a required property"),
    (lambda pack: pack.update(schema_version=2), "schema_version: 1 was expected"),
    (lambda pack: pack.update(mmio_address=0x9000000), "'mmio_address' was unexpected"),
    (lambda pack: pack["target"].update(irq=33), "'irq' was unexpected"),
    (lambda pack: pack["services"]["required"].append("rt_task"), "has non-unique elements"),
])
def test_malformed_pack(change, message, pack, registry):
    change(pack)
    assert any(message in reason for reason in refusals(pack, registry))


@pytest.mark.parametrize("pack", [None, [], "text"])
def test_file_that_is_no_pack(pack, registry):
    refusals(pack, registry)


def test_the_name_must_match_the_file(pack, registry):
    assert refusals(pack, registry, expected_id="industrial/other") == [
        "product: pack must be industrial/other, like the path of the file"]


# Unfinished parts


def test_a_part_that_nobody_has_written(pack, registry):
    pack["kernel_facilities"]["required"].append("trusted_boot")
    assert blockers(pack, registry) == ["trusted_boot: is not written yet (required by the pack)"]


def test_a_watchdog_comes_with_its_device(pack, registry):
    pack["kernel_facilities"]["required"].append("watchdog")
    answer = resolved(pack, registry)
    assert answer["included_components"]["watchdog"]["shown_by"] == ["arm64_rtos_mmu_lite_watchdog_headless"]
    assert "watchdog_6300esb" in answer["included_components"]
    assert "virtual_watchdog" not in answer["included_components"]


def test_a_part_that_no_boot_test_shows(pack, registry):
    pack["drivers"]["excluded"].remove("virtio_net")
    pack["drivers"]["required"].append("virtio_net")
    assert blockers(pack, registry) == [
        "virtio_net: is not shown at work by any boot test on qemu-virt-arm64 with MMU_LITE and "
        "the static runtime (required by the pack)"]


def test_a_boot_test_of_another_configuration_shows_nothing(pack, registry):
    configuration = facts.configuration_of(
        facts.load_yaml(REPO_ROOT / "delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml"))
    changed = copy.copy(registry)
    changed.boot_tests = [test for test in registry.boot_tests if test[1] != configuration]
    assert "memory_protection: is not shown at work" in " ".join(blockers(pack, changed))


def test_a_boot_test_with_another_runtime_shows_nothing(pack, registry):
    # The programs of the full runtime were seen on this board, but only with MMU_FULL
    changed = copy.copy(registry)
    changed.boot_tests = [(name, (*configuration[:3], "full"), lines)
                          for name, configuration, lines in registry.boot_tests]
    assert "memory_protection: is not shown at work" in " ".join(blockers(pack, changed))


@pytest.mark.parametrize("level", ["STUB", "TEST_ONLY", "UNSUPPORTED"])
def test_the_maturity_list_can_block_a_part_that_boots(level, pack, registry):
    changed = copy.deepcopy(registry)
    changed.parts["program_limits"].maturity = {"mm.memory_limits": level}
    assert blockers(pack, changed) == [
        f"program_limits: is {level} in the maturity list (mm.memory_limits) (required by the pack)"]


def test_a_program_that_no_image_can_start(pack, registry):
    pack["services"]["required"].append("time_sync")
    assert blockers(pack, registry) == [
        "time_sync: cannot be put into an image yet (it is not in the services catalog) "
        "(required by the pack)"]


def test_unknown_needs_of_a_working_program_block(pack, registry):
    changed = copy.deepcopy(registry)
    changed.parts["rt_task"].grants = None
    assert blockers(pack, changed) == ["rt_task: the capabilities that it needs are not listed yet"]


def test_what_a_board_lacks_is_not_mixed_with_what_nobody_has_shown(pack, registry):
    pack["hardware"] = {"required": ["can_controller"]}
    pack["drivers"]["required"].append("gpio_core")
    pack["drivers"]["excluded"].remove("gpio_core")
    pack["protocols"] = {"required": ["mqtt"]}
    pack["services"]["excluded"].append("rt_task")
    problems = resolve_pack(pack, registry, REPO_ROOT)["problems"]
    assert problems["unsupported_hardware"] == ["hardware: qemu-virt-arm64 has no can_controller"]
    assert problems["wrong_pack"] == ["services: rt_task is both required and excluded"]
    assert [reason.split(":")[0] for reason in problems["unfinished"]] == ["mqtt", "network_stack"]
    assert [reason.split(":")[0] for reason in problems["missing_evidence"]] == ["gpio_core"]


def test_an_application_needs_a_test_of_its_own(pack, registry):
    changed = copy.deepcopy(registry)
    task = changed.parts["rt_task"]
    changed.parts["pump"] = dataclasses.replace(task, id="pump", section="applications")
    pack["applications"] = {"required": ["pump"]}
    pack["grants"]["pump"] = ["endpoint", "process"]
    assert blockers(pack, changed) == ["pump: the pack has no acceptance test for it"]
    pack["validation"]["acceptance"]["pump"] = ["PUMP: STOPPED"]
    assert resolved(pack, changed)["acceptance"]["pump"] == ["PUMP: STOPPED"]
    pack["validation"]["acceptance"]["valve"] = ["VALVE: SHUT"]
    assert refusals(pack, changed) == ["validation: acceptance names valve, which the image does not have"]


def test_the_needs_of_a_part_that_every_image_has(pack, registry):
    changed = copy.deepcopy(registry)
    changed.parts["program_threads"].requires = ["demand_paging"]
    pack["kernel_facilities"]["excluded"].append("demand_paging")
    assert refusals(pack, changed) == [
        "demand_paging: excluded by the pack, but required by program_threads"]
    pack["kernel_facilities"]["excluded"].remove("demand_paging")
    assert refusals(pack, changed) == ["program_threads: needs demand_paging, which the image does not "
                                       "have (in every image)"]


def test_every_need_of_every_part_is_included(registry):
    for path in pack_files(REPO_ROOT):
        answer = resolve_pack(load_pack(path), registry, REPO_ROOT)
        for name, part in answer["included_components"].items():
            assert set(part["needs"]) == set(registry.parts[name].requires)
            assert set(part["needs"]) <= set(answer["included_components"]), f"{path}: {name}"


def test_optional_parts_are_used_or_left_out_with_the_reason(pack, registry):
    pack["services"] = {"required": ["rt_task"], "optional": ["rt_libc", "time_sync"]}
    pack["protocols"] = {"optional": ["mqtt"]}
    pack["kernel_facilities"]["optional"] = ["demand_paging"]
    pack["grants"]["rt_libc"] = ["endpoint", "process"]
    answer = resolved(pack, registry)
    assert answer["build"]["services"] == ["rt_libc", "rt_task"]
    assert answer["optional_left_out"] == {
        "demand_paging": "does not work with MMU_LITE",
        "time_sync": "cannot be put into an image yet (it is not in the services catalog)",
        "mqtt": "is not written yet"}
    assert answer["resource_budgets"]["least_use"]["processes"] == 3


def test_an_optional_part_whose_need_is_excluded(pack, registry):
    changed = copy.deepcopy(registry)
    changed.parts["rt_libc"].requires = ["screen_output"]
    changed.parts["screen_output"].proof = ["RT_PROGRAMS: RUNNING"]
    pack["services"] = {"required": ["rt_task"], "optional": ["rt_libc"]}
    pack["grants"]["rt_libc"] = ["endpoint", "process"]
    assert resolved(pack, changed)["optional_left_out"] == {
        "rt_libc": "needs screen_output, which is excluded by the pack"}


def test_the_hardware_that_the_parts_need_is_listed(pack, registry):
    pack["hardware"] = {"required": ["timer"]}
    assert resolved(pack, registry)["required_hardware"] == ["serial", "timer"]


def test_conflicts(pack, registry):
    changed = copy.deepcopy(registry)
    changed.parts["rt_libc"].conflicts = ["rt_task"]
    pack["services"] = {"required": ["rt_task"], "optional": ["rt_libc"]}
    pack["grants"]["rt_libc"] = ["endpoint", "process"]
    assert resolved(pack, changed)["optional_left_out"] == {
        "rt_libc": "cannot be together with rt_task"}
    pack["services"] = {"required": ["rt_task", "rt_libc"]}
    assert refusals(pack, changed) == ["rt_libc: cannot be together with rt_task"]


def test_dependencies_come_from_the_services_catalog(registry):
    pack = load_pack(REPO_ROOT / "delivery/packs/semiconductor/validation.yaml")
    pack["services"]["required"] = ["vm_manager"]
    included = resolve_pack(pack, registry, REPO_ROOT)["included_components"]
    assert included["process_manager"]["because"] == "required by vm_manager"
    assert included["vm_test_client"]["because"] == "the build adds it with namesvc"
    assert included["linux_hello"]["because"] == "the build adds it with linux_layer"


# The same inputs give the same answer


def test_the_order_in_the_file_does_not_matter(pack, registry):
    turned = copy.deepcopy(pack)
    for wish in ("required", "excluded"):
        turned["kernel_facilities"][wish].reverse()
    first, second = resolved(pack, registry), resolved(turned, registry)
    for answer in (first, second):
        del answer["inputs_sha256"], answer["result_sha256"]
    assert first == second


def test_two_runs_write_the_same_file(tmp_path):
    files = []
    for seed in ("1", "2"):
        out = tmp_path / f"{seed}.json"
        subprocess.run([sys.executable, "-m", "tools.pack_resolver", "resolve", str(MONITOR),
                        "--output", str(out)], cwd=REPO_ROOT, check=True, capture_output=True,
                       env={"PYTHONHASHSEED": seed, "PATH": ""})
        files.append(out.read_bytes())
    assert files[0] == files[1]


def test_check_notices_an_answer_that_changes(monkeypatch, capsys):
    count = iter(range(1000))
    monkeypatch.setattr(command_line, "pack_files", lambda _: [MONITOR])
    monkeypatch.setattr(command_line, "resolve_pack",
                        lambda *args: {**resolve_pack(*args), "result_sha256": next(count)})
    assert command_line.main(["check"]) == 1
    assert "another answer" in capsys.readouterr().out


def test_the_checksums_follow_the_inputs(pack, registry):
    before = resolved(pack, registry)
    pack["resource_policy"]["max_threads"] += 1
    after = resolved(pack, registry)
    assert before["inputs_sha256"] != after["inputs_sha256"]
    assert before["result_sha256"] != after["result_sha256"]


@pytest.mark.parametrize("path, code", [
    ("delivery/packs/industrial/monitor.yaml", 0),
    ("delivery/packs/automotive/gateway.yaml", 3),
    ("delivery/packs/industrial/missing.yaml", 2),
    ("delivery/packs/components.yaml", 1),
])
def test_exit_codes(path, code):
    run = subprocess.run([sys.executable, "-m", "tools.pack_resolver", "resolve", path],
                         cwd=REPO_ROOT, capture_output=True, text=True, check=False)
    assert run.returncode == code, run.stdout + run.stderr


def test_check_fails_when_a_pack_is_refused(monkeypatch, tmp_path, pack, capsys):
    good, bad = tmp_path / "good.yaml", tmp_path / "bad.yaml"
    good.write_text(yaml.safe_dump(pack))
    pack["target"]["board"] = "toaster"
    bad.write_text(yaml.safe_dump(pack))
    monkeypatch.setattr(command_line, "pack_files", lambda _: [good])
    assert command_line.main(["check"]) == 0
    monkeypatch.setattr(command_line, "pack_files", lambda _: [bad, good])
    assert command_line.main(["check"]) == 1
    assert "target: unknown board toaster" in capsys.readouterr().out


# The component list must agree with the repository


def listed_with(section, part, **values):
    listed = facts.load_yaml(REPO_ROOT / COMPONENTS)
    listed[section].setdefault(part, {"summary": "for a test"}).update(values)
    return listed


@pytest.mark.parametrize("change, message", [
    (("kernel_facilities", "iommu", {"switch": "BHARAT_ENABLE_WISHES"}),
     "iommu: the build has no option BHARAT_ENABLE_WISHES"),
    (("kernel_facilities", "iommu", {"proof": ["IOMMU: PERFECT"]}),
     "iommu: no boot test that CI runs demands the line 'IOMMU: PERFECT'"),
    (("kernel_facilities", "iommu", {"sources": ["core/nowhere"]}),
     "iommu: source does not exist: core/nowhere"),
    (("kernel_facilities", "iommu", {"maturity": ["mm.wishes"]}), "iommu: mm.wishes is not in"),
    (("kernel_facilities", "iommu", {"requires": ["wishes"]}), "iommu: refers to the unknown part wishes"),
    (("kernel_facilities", "iommu", {"switch": "BHARAT_BOOT_GUI"}), "BHARAT_BOOT_GUI already belongs to"),
    (("kernel_facilities", "capability_checks", {"switch": "BHARAT_ENABLE_MMU"}),
     "capability_checks: security belongs to the kernel and must not have a switch"),
    (("drivers", "nvme", {"switch": "BHARAT_ENABLE_DRIVER_SDHOST"}),
     "nvme: no working switch puts this driver into the image"),
    (("drivers", "can_core", {"requires": ["virt_can"]}),
     "parts require each other in a circle: can_core > virt_can > can_core"),
    (("services", "rt_task", {"grants": ["everything"]}),
     "rt_task: the kernel has no capability kind everything"),
    (("protocols", "modbus", {"exists": True}), "modbus: exists, so it needs sources"),
    (("protocols", "modbus", {"proof": ["RT_PROGRAMS: RUNNING"]}), "modbus: has sources, proof"),
    (("protocols", "rt_task", {"exists": False}), "rt_task: listed twice"),
    (("services", "rt_task", {"colour": "blue"}), "'colour' was unexpected"),
    (("services", "rt_task", {"comes_with": ["board:toaster"]}), "comes with the unknown board:toaster"),
])
def test_a_wrong_list_is_not_used(change, message):
    section, part, values = change
    with pytest.raises(BrokenList) as problem:
        load_registry(REPO_ROOT, listed_with(section, part, **values))
    assert message in str(problem.value)


def test_a_switch_works_only_if_a_condition_reads_it(tmp_path):
    (tmp_path / "core").mkdir()
    (tmp_path / "interface").mkdir()
    (tmp_path / "CMakeLists.txt").write_text(
        'option(BHARAT_ONLY_DEFINED "x" ON)\n'
        'option(BHARAT_CMAKE_READS "x" ON)\n'
        "# if(BHARAT_ONLY_COMMENT)\n"
        'message(STATUS "${BHARAT_ONLY_PRINTED}")\n'
        "if(NOT (BHARAT_CMAKE_READS OR BHARAT_NESTED))\nendif()\n"
        "add_library(x $<$<BOOL:${BHARAT_GENERATOR}>:x.c>)\n")
    (tmp_path / "core/a.c").write_text(
        "/*\n#if BHARAT_C_COMMENT\n*/\n#if defined(BHARAT_C_READS) && \\\n    BHARAT_NEXT_LINE\n#endif\n"
        "#define BHARAT_C_DEFINES 1\n")
    (tmp_path / "core/bharat_config.h.in").write_text("#cmakedefine BHARAT_ONLY_DEFINED 1\n")
    assert facts.switches_with_effect(tmp_path) == {
        "BHARAT_CMAKE_READS", "BHARAT_NESTED", "BHARAT_GENERATOR", "BHARAT_C_READS", "BHARAT_NEXT_LINE"}


def test_a_target_with_a_wrong_switch_value():
    raw = {"name": "t", "arch": "arm64", "build": {"cmake_defs": {"BHARAT_PROFILE_MMU_LITE": "ONN"}}}
    with pytest.raises(ValueError, match="BHARAT_PROFILE_MMU_LITE: 'ONN' is neither ON nor OFF"):
        facts.target_memory_model(raw)
    raw["build"]["cmake_defs"] = {"BHARAT_PROFILE_MMU_LITE": True, "BHARAT_PROFILE_MMU_FULL": "ON"}
    with pytest.raises(ValueError, match="has MMU_FULL and MMU_LITE, but only one is possible"):
        facts.target_memory_model(raw)


def test_a_key_that_is_there_twice(tmp_path):
    file = tmp_path / "pack.yaml"
    file.write_text("a: {b: 1}\nc: 2\na: 3\n")
    with pytest.raises(yaml.YAMLError, match="the key a is there twice"):
        facts.load_yaml(file)


@pytest.mark.parametrize("target, expected", [
    ({"arch": "arm64"}, "MMU_FULL"),
    ({"arch": "arm64", "device_profile": "rtos"}, "MMU_LITE"),
    ({"arch": "riscv32", "device_profile": "rtos"}, "MPU_ONLY"),
    ({"arch": "riscv32"}, "MMU_LITE"),
    ({"arch": "arm32", "build": {"cmake_defs": {"BHARAT_PROFILE_MPU_ONLY": True}}}, "MPU_ONLY"),
    ({"arch": "arm64", "build": {"cmake_defs": {"BHARAT_PROFILE_MMU_LITE": "ON",
                                                "BHARAT_PROFILE_MMU_FULL": "OFF"}}}, "MMU_LITE"),
])
def test_memory_model_of_a_target(target, expected):
    assert facts.target_memory_model(target) == expected


def test_only_boot_tests_that_ci_runs_count(registry):
    listed = set()
    for path in (REPO_ROOT / "quality/ci").glob("*.yaml"):
        listed.update(Path(entry).stem for entry in yaml.safe_load(path.read_text())["targets"])
    names = {name for name, _, _ in registry.boot_tests}
    assert names and names <= listed
    assert "arm64_automotive_headless" not in names


def test_boot_tests_follow_aliases_and_skip_targets_without_a_contract(tmp_path):
    def write(path, value):
        (tmp_path / path).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / path).write_text(yaml.safe_dump(value))

    names = ("plain", "alias", "without_contract")
    for name in names:
        write(f"{name}.yaml", {"name": name, "arch": "arm64", "board": "b"})
    write("quality/ci/some.yaml", {"targets": [f"{name}.yaml" for name in names]})
    write(facts.BOOT_CONTRACT, {"targets": {
        "plain": {"required": ["ONE "]},
        "alias": {"alias_of": "plain", "also_required": ["TWO"]},
        "not_in_ci": {"required": ["THREE"]}}})
    configuration = ("arm64", "b", "MMU_FULL", "full")
    assert facts.load_boot_tests(tmp_path) == [
        ("alias", configuration, {"ONE", "TWO"}), ("plain", configuration, {"ONE"})]


def test_the_answer_is_plain_json(pack, registry):
    answer = resolved(pack, registry)
    assert json.loads(json.dumps(answer)) == answer
