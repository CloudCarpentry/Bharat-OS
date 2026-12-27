"""Targets that are built from a pack: the target must agree with it, and so must the image."""

import json
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT))

from tools.build.target_resolver import resolve_yaml_target  # noqa: E402
from tools.pack_resolver import facts, image  # noqa: E402
from tools.pack_resolver.target import PackProblem, apply_pack  # noqa: E402

TARGET = REPO_ROOT / "delivery/targets/qemu/arm64_industrial_monitor_headless.yaml"


@pytest.fixture
def raw():
    return facts.load_yaml(TARGET)


def problem_of(raw):
    with pytest.raises(PackProblem) as problem:
        apply_pack(raw, REPO_ROOT)
    return str(problem.value)


# The target


def test_the_pack_decides_switches_and_services(raw):
    target, answer = apply_pack(raw, REPO_ROOT)
    defs = target["build"]["cmake_defs"]
    assert defs["BHARAT_ENABLE_SUBSYS_WINDOWS"] == "OFF"
    assert defs["BHARAT_ENABLE_DRIVER_SERIAL_PL011"] == "ON"
    assert defs["BHARAT_BUILD_SVC_RT_TASK"] == "ON"
    assert defs["BHARAT_BUILD_SVC_RT_LIBC"] == "OFF"
    assert defs["BHARAT_PROFILE_MMU_LITE"] is True, "what the target itself says stays"
    assert {name for name, service in target["services"].items()
            if service["state"] == "required"} == {"rt_task"}
    assert target["gui_level"] == "none"
    assert answer["requested_pack"] == "industrial/monitor"


def test_the_resolved_target_has_only_the_services_of_the_pack():
    target = resolve_yaml_target(TARGET)
    graph = target.source_metadata["resolved_service_graph"]
    assert set(graph) == {"rt_task", "_metadata"}


def test_targets_without_a_pack_do_not_have_one():
    target = resolve_yaml_target(REPO_ROOT / "delivery/targets/qemu/arm64_rtos_mmu_lite_headless.yaml")
    assert "pack" not in target.source_metadata


@pytest.mark.parametrize("change, message", [
    (lambda raw: raw.update(pack="industrial/nothing"), "there is no pack industrial/nothing"),
    (lambda raw: raw.update(pack="industrial/automation"), "watchdog: is not written yet"),
    (lambda raw: raw.update(board="virt"), "the pack is for arm64, qemu-virt-arm64, MMU_LITE, static"),
    (lambda raw: raw["userspace"].update(runtime_model="full"), "MMU_LITE, full"),
    (lambda raw: raw.update(execution_profile="gp"), "execution_profile is gp, the pack says RT"),
    (lambda raw: raw.update(personality_profile="linux"), "personality_profile is linux"),
    (lambda raw: raw.update(services={"rt_libc": {"state": "required"}}), "services: the pack decides them"),
    (lambda raw: raw["build"]["cmake_defs"].update(BHARAT_ENABLE_IOMMU="OFF"),
     "BHARAT_ENABLE_IOMMU: the pack decides this switch"),
    (lambda raw: raw["build"]["cmake_defs"].update(BHARAT_BUILD_SVC_NAMESVC="ON"),
     "BHARAT_BUILD_SVC_NAMESVC: the pack decides this switch"),
    (lambda raw: raw["build"]["cmake_defs"].update(BHARAT_MAX_CORES="4"),
     "BHARAT_MAX_CORES: the pack decides this switch"),
    (lambda raw: raw.update(gui_level="none"), "gui_level: the pack decides it"),
    (lambda raw: raw["run"].update(smp=2), "run/smp is 2, the pack is for 1"),
    (lambda raw: raw["run"].update(memory="65M"), "run/memory is 65M, the pack allows 65536 KiB"),
])
def test_a_target_that_disagrees_with_its_pack(change, message, raw):
    change(raw)
    assert message in problem_of(raw)


def test_a_pack_does_not_prove_its_own_parts():
    names = [name for name, _, _ in facts.load_boot_tests(REPO_ROOT)]
    assert "arm64_rtos_mmu_lite_headless" in names
    assert TARGET.stem not in names


# The configuration


def test_switches_that_the_build_changed():
    cache = "A:BOOL=ON\nB:BOOL=OFF\nC:UNINITIALIZED=TRUE\n//A:BOOL=OFF\n"
    assert image.wrong_switches(cache, {"A": "ON", "B": "OFF", "C": "ON"}) == []
    assert image.wrong_switches(cache, {"A": "OFF", "B": "ON", "D": "ON"}) == [
        "A is ON, the pack says OFF", "B is OFF, the pack says ON", "D is missing, the pack says ON"]
    assert image.wrong_switches("CPUS:STRING=1\n", {"CPUS": "1"}) == []
    assert image.wrong_switches("CPUS:STRING=1\n", {"CPUS": "4", "MORE": "2"}) == [
        "CPUS is 1, the pack says 4", "MORE is missing, the pack says 2"]


# The kernel file


def command(output, file):
    return {"directory": str(REPO_ROOT / "build/x"), "output": output, "file": str(REPO_ROOT / file)}


COMMANDS = [command("kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj", "core/arch/boot.S"),
            command("core/net/CMakeFiles/net.dir/virtio/net.c.obj", "core/net/virtio/net.c"),
            command("core/other/CMakeFiles/other.dir/net.c.obj", "core/other/net.c")]
LLD_MAP = """     VMA      LMA     Size Align Out     In      Symbol
40080000 40080000      230     8         kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj:(.text)
40080230 40080230       10     8         core/net/libnet.a(net.c.obj):(.text.send)
"""
GNU_MAP = """Archive member included to satisfy reference by file (symbol)

core/net/libnet.a(net.c.obj)  kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj (send)

LOAD kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj
LOAD core/other/libother.a
 .text          0x0000000000100000      0x230 kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj
"""


@pytest.mark.parametrize("text", [LLD_MAP, GNU_MAP], ids=["lld", "gnu"])
def test_the_map_names_the_source_files(text):
    assert image.linked_sources(text, COMMANDS, REPO_ROOT) == {"core/arch/boot.S", "core/net/virtio/net.c"}


@pytest.mark.parametrize("text, message", [
    ("", "names no object files"),
    (LLD_MAP + "0 0 0 1 core/new/CMakeFiles/new.dir/new.c.obj:(.text)\n", "unknown object files: core/new"),
    (LLD_MAP + "0 0 0 1 core/new/libnew.a(new.c.obj):(.text)\n", "unknown object files: libnew.a"),
])
def test_a_map_that_proves_nothing(text, message):
    with pytest.raises(image.ImageProblem, match=message):
        image.linked_sources(text, COMMANDS, REPO_ROOT)


def part(included, *sources, shares_files=False):
    return {"included": included, "sources": list(sources), "shares_files": shares_files}


def test_parts_in_the_kernel():
    sources = {"core/net/virtio/net.c", "core/serial/uart.c", "core/network.c"}
    parts = {"net": part(False, "core/net"), "uart": part(True, "core/serial"),
             "gone": part(True, "core/gone"), "can": part(False, "core/can"),
             "network": part(False, "core/netw"), "paging": part(False, "core/serial", shares_files=True)}
    assert image.compare_parts(parts, sources) == (
        ["gone: belongs to the image, but none of its files is in the kernel",
         "net: must not be in the image, but the kernel has core/net/virtio/net.c"],
        ["can", "network"], ["paging"])


def elf(bits, sections):
    header_size, entry = (64, struct.Struct("<IIQQQQIIQQ")) if bits == 64 else (52, struct.Struct("<IIIIIIIIII"))
    head = bytearray(header_size)
    head[:6] = b"\x7fELF" + bytes([2 if bits == 64 else 1, 1])
    if bits == 64:
        struct.pack_into("<Q", head, 40, header_size)
        struct.pack_into("<HH", head, 58, entry.size, len(sections))
    else:
        struct.pack_into("<I", head, 32, header_size)
        struct.pack_into("<HH", head, 46, entry.size, len(sections))
    return bytes(head) + b"".join(entry.pack(0, kind, flags, 0, 0, size, 0, 0, 0, 0)
                                  for kind, flags, size in sections)


@pytest.mark.parametrize("bits", [32, 64])
def test_kernel_sizes(bits):
    sections = [(1, 0x6, 1000), (1, 0x3, 24), (8, 0x3, 4096), (1, 0x0, 99999)]
    sizes = image.elf_sizes(elf(bits, sections))
    assert sizes == {"kernel_file_bytes": 1024, "kernel_ram_bytes": 5120}
    assert image.too_big(sizes, {"kernel_file_kib": 1, "kernel_ram_kib": 5}) == []
    assert image.too_big(sizes, {"kernel_file_kib": 1, "kernel_ram_kib": 4}) == [
        "kernel_ram: 5120 bytes, the pack allows 4 KiB"]
    with pytest.raises(image.ImageProblem):
        image.elf_sizes(b"not a kernel")


def module(name, payload=b"program"):
    return image.MODULE_HEADER.pack(image.MODULE_MAGIC, 0x100, 128, 1, 128, len(payload), 0, 0, 0, len(name),
                                    0, bytes(32), name.encode().ljust(32, b"\0"), bytes(20)) + payload


def test_programs_of_the_image():
    bundle = module("services/rt-supervisor") + module("services/rt_task", b"x" * 300)
    assert image.module_names(bundle) == ["services/rt-supervisor", "services/rt_task"]
    wrong_magic = b"\0\0\0\0" + module("services/rt_task")[4:]
    for damaged in (bundle + b"rest", b"\0" * 200, bundle + wrong_magic):
        with pytest.raises(image.ImageProblem):
            image.module_names(damaged)


# The whole check


@pytest.fixture
def built(tmp_path, monkeypatch):
    """An image as the build leaves it, and a function that checks it."""
    (tmp_path / "kernel").mkdir()
    kernel, modules = tmp_path / "kernel/kernel.elf", tmp_path / "init_module.bin"
    kernel.write_bytes(elf(64, [(1, 0x6, 1000)]))
    (tmp_path / "kernel/kernel.map").write_text(LLD_MAP)
    modules.write_bytes(module("services/rt-supervisor") + module("services/rt_task"))
    monkeypatch.setattr(image.subprocess, "run", lambda *_, **__: subprocess.CompletedProcess(
        [], 0, stdout=json.dumps(COMMANDS)))
    answer = {"requested_pack": "a/b", "product": "p", "result_sha256": "0", "simulated_board": True,
              "build": {"services": ["rt_task"], "switches": {}},
              "image": {"boot": part(True, "core/arch"), "can": part(False, "core/can")},
              "resource_budgets": {"allowed": {"ram_kib": 9, "kernel_file_kib": 1, "kernel_ram_kib": 1}},
              "validation": {name: "NOT_RUN" for name in (
                  "boot", "isolation", "restart", "services_running", "excluded_parts_absent", "size_budget")}}
    report = tmp_path / image.REPORT_NAME

    def check():
        image.check_image("t", answer, "rt-supervisor", {"rt_task": "rt_task"}, kernel, modules,
                          tmp_path, report, REPO_ROOT)
        return json.loads(report.read_text())

    check.answer, check.modules, check.report = answer, modules, report
    return check


def test_only_a_run_qualifies(built):
    report = built()
    assert report["qualification"] == "NOT_RUN"
    assert report["validation"] == {
        "boot": "NOT_RUN", "isolation": "NOT_RUN", "restart": "NOT_RUN", "services_running": "NOT_RUN",
        "excluded_parts_absent": "PASS", "size_budget": "PASS"}
    seen = {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: ISOLATED", "RT_PROGRAMS: RESTARTED"}
    assert image.record_run(built.report, "t", True, seen)
    assert json.loads(built.report.read_text())["qualification"] == "PASSED_IN_SIMULATION"


@pytest.mark.parametrize("passed, seen", [
    (False, {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: ISOLATED", "RT_PROGRAMS: RESTARTED"}),
    (True, {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: RESTARTED"}),
    (True, set()),
])
def test_a_run_that_does_not_show_everything(passed, seen, built):
    built()
    assert not image.record_run(built.report, "t", passed, seen)
    assert json.loads(built.report.read_text())["qualification"] == "FAILED"


def test_the_report_of_another_target_is_not_used(built):
    built()
    with pytest.raises(image.ImageProblem, match="belongs to t"):
        image.record_run(built.report, "other", True, set())


@pytest.mark.parametrize("change, message", [
    (lambda built: built.answer["image"]["can"].update(sources=["core/net"]), "can: must not be in the image"),
    (lambda built: built.answer["image"]["boot"].update(sources=["core/gone"]), "boot: belongs to the image"),
    (lambda built: built.modules.write_bytes(built.modules.read_bytes() + module("services/rt_libc")),
     "the image has services/rt-supervisor, services/rt_libc, services/rt_task"),
    (lambda built: built.modules.write_bytes(module("services/rt-supervisor")),
     "the pack says services/rt-supervisor, services/rt_task"),
    (lambda built: built.answer["resource_budgets"]["allowed"].update(kernel_file_kib=0), "kernel_file: 1000 bytes"),
])
def test_an_image_that_differs_from_the_pack(change, message, built):
    change(built)
    with pytest.raises(image.ImageProblem) as problem:
        built()
    assert message in str(problem.value)
    report = json.loads(built.report.read_text())
    assert report["qualification"] == "FAILED" and message in " ".join(report["problems"])
