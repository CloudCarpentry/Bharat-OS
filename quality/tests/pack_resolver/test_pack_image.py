"""Targets that are built from a pack: the target must agree with it, and so must the image."""

import json
import random
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT))

from tools.build.target_resolver import resolve_yaml_target  # noqa: E402
from tools.pack_resolver import artifacts, facts, image  # noqa: E402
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
    (lambda raw: raw.update(pack="industrial/automation"), "guaranteed_execution_time: is not written yet"),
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
    (lambda raw: raw.update(name="arm64_desktop_headless"),
     "rt_task is accepted by the line 'RT_PROGRAMS: MEMORY_LIMIT', which the boot contract"),
    (lambda raw: raw.update(name="nobody"), "validation: the target has no boot contract"),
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
    assert image.wrong_switches(cache, {"D": "OFF"}) == ["D is missing, the pack says OFF"]
    assert image.wrong_switches(cache, {"A": "OFF", "B": "ON", "D": "ON"}) == [
        "A is ON, the pack says OFF", "B is OFF, the pack says ON", "D is missing, the pack says ON"]
    assert image.wrong_switches("CPUS:STRING=1\n", {"CPUS": "1"}) == []
    assert image.wrong_switches("CPUS:STRING=1\n", {"CPUS": "4", "MORE": "2"}) == [
        "CPUS is 1, the pack says 4", "MORE is missing, the pack says 2"]


@pytest.mark.parametrize("value", ["", "OFFF", "2", "ON;OFF", "X-NOTFOUND"])
@pytest.mark.parametrize("wanted", ["ON", "OFF"])
def test_a_switch_value_that_nobody_can_read(value, wanted):
    assert image.wrong_switches(f"A:BOOL={value}\n", {"A": wanted}) == [
        f"A is '{value}', which is neither ON nor OFF, the pack says {wanted}"]


def test_a_switch_that_is_there_twice():
    assert image.wrong_switches("A:BOOL=OFF\nA:STRING=OFF\n", {"A": "OFF"}) == [
        "A is there twice, the pack says OFF"]


def test_the_c_files_must_see_the_same_switches():
    cache = "A:BOOL=OFF\nB:BOOL=ON\nC:BOOL=OFF\nAB:BOOL=ON\n"
    wanted = {"A": "OFF", "B": "ON", "C": "OFF", "AB": "ON"}
    assert image.wrong_switches(cache, wanted, "/* #undef A */\n#define B 1\n#define C 0\n#define AB\n") == []
    assert image.wrong_switches(cache, wanted, "#define A 1\n/* #undef B */\n") == [
        "A is on in bharat_config.h, the pack says OFF", "B is off in bharat_config.h, the pack says ON"]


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
    assert image.linked_sources(text, image.SourceFinder(COMMANDS, REPO_ROOT)) == {"core/arch/boot.S", "core/net/virtio/net.c"}


@pytest.mark.parametrize("text, message", [
    ("", "names no object files"),
    (LLD_MAP + "0 0 0 1 core/new/CMakeFiles/new.dir/new.c.obj:(.text)\n", "unknown object files: core/new"),
    (LLD_MAP + "0 0 0 1 core/new/libnew.a(new.c.obj):(.text)\n", "unknown object files: libnew.a"),
])
def test_a_map_that_proves_nothing(text, message):
    with pytest.raises(image.ImageProblem, match=message):
        image.linked_sources(text, image.SourceFinder(COMMANDS, REPO_ROOT))


def part(included, *sources, shares_files=False, in_program=False):
    return {"included": included, "sources": list(sources), "shares_files": shares_files,
            "in_program": in_program}


def test_parts_in_the_kernel():
    sources = {"core/net/virtio/net.c", "core/serial/uart.c", "core/network.c"}
    parts = {"net": part(False, "core/net"), "uart": part(True, "core/serial"),
             "gone": part(True, "core/gone"), "can": part(False, "core/can"),
             "network": part(False, "core/netw"), "paging": part(False, "core/serial", shares_files=True),
             "restarts": part(True, "core/lib/restarts", in_program=True),
             "limits": part(False, "core/lib/limits", in_program=True)}
    assert image.compare_parts(parts, sources) == (
        ["gone: belongs to the image, but none of its files is in the kernel",
         "net: must not be in the image, but the kernel has core/net/virtio/net.c"],
        ["can", "network"], ["limits", "paging"])


def elf(bits, sections, segments=()):
    """sections: (kind, flags, size). segments: (bytes in the file, bytes in memory)."""
    head, entry, program, positions = artifacts._ELF_LAYOUTS[2 if bits == 64 else 1]
    names = b"\0" + b"".join(b".s%d\0" % index for index in range(len(sections)))
    sections = [*sections, (3, 0, len(names))]
    body, rows, name_at = b"", [], 1
    for index, (kind, flags, size) in enumerate(sections):
        rows.append(entry.pack(name_at if index < len(sections) - 1 else 0, kind, flags, 0,
                               head.size + len(body), size, 0, 0, 0, 0))
        name_at += len(f".s{index}") + 1
        if kind != artifacts.NO_BITS:
            body += names if index == len(sections) - 1 else bytes(size)
    table = head.size + len(body)
    parts = b""
    for in_file, in_memory in segments:
        values = [0] * 8
        values[positions["kind"]], values[positions["offset"]] = artifacts.LOADED, head.size
        values[positions["file"]], values[positions["memory"]] = in_file, in_memory
        parts += program.pack(*values)
    ident = b"\x7fELF" + bytes([2 if bits == 64 else 1, 1]) + bytes(10)
    return (head.pack(ident, 2, 0, 1, 0, table + len(rows) * entry.size, table, 0, head.size,
                      program.size, len(segments), entry.size, len(rows), len(rows) - 1)
            + body + b"".join(rows) + parts)


SECTIONS = [(1, 0x6, 1000), (1, 0x3, 24), (8, 0x3, 4096), (1, 0x0, 99999)]


@pytest.mark.parametrize("bits", [32, 64])
def test_kernel_sizes(bits):
    sizes = artifacts.kernel_sizes(artifacts.read_elf(elf(bits, SECTIONS), "the kernel"))
    assert sizes == {"kernel_file_bytes": 1024, "kernel_ram_bytes": 5120}
    assert image.too_big(sizes, {"kernel_file_kib": 1, "kernel_ram_kib": 5}) == []
    assert image.too_big(sizes, {"kernel_file_kib": 1, "kernel_ram_kib": 4}) == [
        "kernel_ram: 5120 bytes, the pack allows 4 KiB"]


@pytest.mark.parametrize("bits", [32, 64])
def test_program_sizes(bits):
    program = artifacts.read_elf(elf(bits, [], [(100, 100), (20, 5000)]), "p")
    assert (program.file_bytes, program.ram_bytes) == (120, 5100)
    for wrong in ((30000, 30000), (20, 10)):
        with pytest.raises(image.ImageProblem, match="cut off or damaged"):
            artifacts.read_elf(elf(bits, [], [wrong]), "p")


@pytest.mark.parametrize("bits", [32, 64])
def test_a_kernel_file_that_is_cut_off_anywhere(bits):
    whole = elf(bits, SECTIONS[:3], [(100, 200)])
    for length in range(len(whole)):
        with pytest.raises(image.ImageProblem):
            artifacts.read_elf(whole[:length], "the kernel")


@pytest.mark.parametrize("bits", [32, 64])
def test_a_damaged_kernel_file_never_crashes_the_check(bits):
    whole = elf(bits, SECTIONS[:3], [(100, 200)])
    chance = random.Random(1)
    head = artifacts._ELF_LAYOUTS[2 if bits == 64 else 1][0].size
    for _ in range(3000):
        damaged = bytearray(whole)
        for _ in range(chance.randint(1, 4)):
            # The headers are at the start and at the end
            place = chance.choice([chance.randrange(head), chance.randrange(len(whole) - 400, len(whole))])
            damaged[place] = chance.choice([0, 1, 0x7F, 0x80, 0xFF, chance.randrange(256)])
        try:
            artifacts.read_elf(bytes(damaged), "the kernel")
        except image.ImageProblem:
            pass


def test_files_that_are_no_kernel():
    whole = elf(64, SECTIONS)
    for data in (b"", b"\x7fELF", b"not a kernel", whole[:4] + b"\3" + whole[5:], whole[:5] + b"\2" + whole[6:]):
        with pytest.raises(image.ImageProblem, match="not a little-endian ELF file"):
            artifacts.read_elf(data, "the kernel")
    with pytest.raises(image.ImageProblem, match="has no sections"):
        artifacts.kernel_sizes(artifacts.Elf())


def module(name, payload=None, **changes):
    payload = elf(64, [], [(16, 32)]) if payload is None else payload
    values = {"magic": artifacts.MODULE_MAGIC, "version": 0x100, "header": 128, "offset": 128,
              "size": len(payload), "name_length": len(name), **changes}
    return artifacts.MODULE_HEADER.pack(
        values["magic"], values["version"], values["header"], 1, values["offset"], values["size"],
        0, 0, 0, values["name_length"], 0, bytes(32), name.encode().ljust(32, b"\0"), bytes(20)) + payload


def test_programs_of_the_image():
    bundle = module("services/rt-supervisor") + module("services/rt_task", b"x" * 300)
    assert [part.name for part in artifacts.read_modules(bundle)] == ["services/rt-supervisor", "services/rt_task"]
    assert artifacts.read_modules(bundle)[1].payload == b"x" * 300
    ends = {len(module("services/rt-supervisor")), len(bundle)}
    for length in set(range(len(bundle))) - ends:
        with pytest.raises(image.ImageProblem):
            artifacts.read_modules(bundle[:length])


@pytest.mark.parametrize("damaged, message", [
    (b"", "is empty"),
    (bytes(200), "damaged at byte 0"),
    (module("services/a") + b"rest", "is cut off"),
    (module("services/a", magic=1), "damaged"),
    (module("services/a", version=2), "damaged"),
    (module("services/a", header=64), "damaged"),
    (module("services/a", offset=64), "has no program"),
    (module("services/a", b""), "has no program"),
    (module("services/a", b"abc", size=4), "services/a is cut off"),
    (module("services/a", size=0xFFFFFFFF), "services/a is cut off"),
    (module("services/a", offset=0xFFFFFFFF), "services/a is cut off"),
    (module("services/a", name_length=3), "damaged name"),
    (module(""), "damaged name"),
    (module("services/\u00e4"), "damaged name"),
    (module("services/a") * 2, "services/a is there twice"),
])
def test_a_damaged_boot_module_file(damaged, message):
    with pytest.raises(image.ImageProblem, match=message):
        artifacts.read_modules(damaged)


# How big each part is


SIZE_MAP = """     VMA      LMA     Size Align Out     In      Symbol
       0        0       80     1 . = 0x80
      80       80      300     8 .s0
      80       80      100     8         kernel/CMakeFiles/kernel.elf.dir/__/arch/boot.S.obj:(.text)
     180      180      100     8         core/net/libnet.a(net.c.obj):(.text.send)
     180      180       80     1                 net_send
     280      280       80     1         <internal>:(.rodata.str1.1)
     380      380     1000     8 .s1
     380      380      800     8         core/net/libnet.a(net.c.obj):(.bss)
     b80      b80      800     8         core/other/libother.a(net.c.obj):(.bss)
     b80      b80      700     1                 g_per_core_stacks
       0        0      999     1 .debug_info
       0        0      999     1         core/other/libother.a(net.c.obj):(.debug_info)
"""


def test_the_size_of_each_part():
    objects, symbols = artifacts.read_map_sizes(SIZE_MAP, {".s0": (0x300, False), ".s1": (0x1000, True)})
    assert symbols == {"net_send": 0x80, "g_per_core_stacks": 0x700}
    parts = {"net": part(True, "core/net"), "virtio": part(True, "core/net/virtio"),
             "other": part(False, "core/other"), "paging": part(True, "core/arch", shares_files=True)}
    finder = image.SourceFinder(COMMANDS, REPO_ROOT)
    sizes = {"kernel_file_bytes": 0x300, "kernel_ram_bytes": 0x1300}
    assert image.part_sizes(parts, objects, finder, sizes) == {
        "net": {"file_bytes": 0, "ram_bytes": 0},
        "virtio": {"file_bytes": 0x100, "ram_bytes": 0x900},
        "core_kernel": {"file_bytes": 0x100, "ram_bytes": 0x900},
        "linker": {"file_bytes": 0x100, "ram_bytes": 0x100}}
    with pytest.raises(image.ImageProblem, match="different builds"):
        image.part_sizes(parts, objects, finder, {"kernel_file_bytes": 0x100, "kernel_ram_bytes": 0x1300})
    with pytest.raises(image.ImageProblem, match="has no sizes"):
        artifacts.read_map_sizes(GNU_MAP, {".text": (1, False)})


def test_where_the_ram_goes():
    sizes = {"kernel_file_bytes": 10, "kernel_ram_bytes": 1000}
    stacks = {"user": 64, "kernel": 16, "cpu_symbol": "stacks"}
    programs = {"services/a": artifacts.Elf(file_bytes=5, ram_bytes=20)}
    memory = image.memory_report(sizes, {"stacks": 100}, programs, stacks)
    assert memory["cpu_stacks_bytes"] == 100
    assert memory["programs_started_once_bytes"] == 100
    assert memory["least_ram_bytes"] == 1100
    assert "dma" in memory["not_measured"], "what nobody measured must not look like zero"
    with pytest.raises(image.ImageProblem, match="has no stacks"):
        image.memory_report(sizes, {}, programs, stacks)


def test_the_stack_sizes_come_from_the_kernel():
    assert facts.stack_sizes(REPO_ROOT) == {"user": 65536, "kernel": 16384, "cpu_symbol": "g_per_core_stacks"}


# The whole check


@pytest.fixture
def built(tmp_path, monkeypatch):
    """An image as the build leaves it, and a function that checks it."""
    (tmp_path / "kernel").mkdir()
    kernel, modules = tmp_path / "kernel/kernel.elf", tmp_path / "init_module.bin"
    kernel.write_bytes(elf(64, [(1, 0x6, 0x300), (8, 0x3, 0x1000)]))
    (tmp_path / "kernel/kernel.map").write_text(SIZE_MAP)
    modules.write_bytes(module("services/rt-supervisor") + module("services/rt_task"))
    monkeypatch.setattr(image.subprocess, "run", lambda *_, **__: subprocess.CompletedProcess(
        [], 0, stdout=json.dumps(COMMANDS)))
    answer = {"target": {"architecture": "arm64", "board": "b", "cpus": 1}, "profiles": {"memory": "MMU_LITE"},
              "included_components": {"boot": {"section": "kernel_facilities"}, "rt_task": {"section": "services"}},
              "acceptance": {"rt_task": ["RT_PROGRAMS: THREADS"]},
              "requested_pack": "a/b", "product": "p", "result_sha256": "0", "simulated_board": True,
              "build": {"services": ["rt_task"], "switches": {}},
              "image": {"boot": part(True, "core/arch"), "can": part(False, "core/can")},
              "resource_budgets": {"allowed": {"ram_kib": 200, "kernel_file_kib": 1, "kernel_ram_kib": 5}},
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
    seen = {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: ISOLATED", "RT_PROGRAMS: RESTARTED",
            "RT_PROGRAMS: THREADS"}
    assert image.record_run(built.report, "t", True, seen)
    report = json.loads(built.report.read_text())
    assert report["qualification"] == "PASSED_IN_SIMULATION" and report["simulation_status"] == "PASSED"
    assert report["hardware_status"] == "NOT_TESTED" and report["safety_certification"] == "NOT_ASSESSED"
    lines = image.summary(report)
    assert any(line.startswith("Hardware status:") and line.endswith("NOT_TESTED") for line in lines)


def test_the_inventory(built):
    assert built()["inventory"] == {"kernel_facilities": ["boot"], "services": ["rt_task"],
                                    "boot_modules": ["services/rt-supervisor", "services/rt_task"]}


@pytest.mark.parametrize("passed, seen", [
    (False, {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: ISOLATED", "RT_PROGRAMS: RESTARTED", "RT_PROGRAMS: THREADS"}),
    (True, {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: RESTARTED", "RT_PROGRAMS: THREADS"}),
    (True, {"RT_PROGRAMS: RUNNING", "RT_PROGRAMS: ISOLATED", "RT_PROGRAMS: RESTARTED"}),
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
    (lambda built: built.answer["resource_budgets"]["allowed"].update(kernel_file_kib=0), "kernel_file: 768 bytes"),
    (lambda built: built.answer["resource_budgets"]["allowed"].update(ram_kib=100), "ram: the kernel and one of"),
])
def test_an_image_that_differs_from_the_pack(change, message, built):
    change(built)
    with pytest.raises(image.ImageProblem) as problem:
        built()
    assert message in str(problem.value)
    report = json.loads(built.report.read_text())
    assert report["qualification"] == "FAILED" and message in " ".join(report["problems"])
