from pathlib import Path

import pytest

from tools.build.service_graph import GUI_LEVELS, gui_level
from tools.build.target_resolver import resolve_yaml_target, validate_yaml_target


def _target(runtime_model=None):
    target = {
        "name": "runtime_test",
        "kind": "qemu_target",
        "arch": "x86_64",
        "board": "qemu",
        "device_profile": "desktop",
        "personality_profile": "native",
        "build": {"cmake_preset": "test"},
        "kernel": {"canonical_artifacts": {"elf": "kernel.elf"}},
        "boot": {"protocol": "multiboot2", "artifact_format": "elf"},
    }
    if runtime_model is not None:
        target["userspace"] = {"runtime_model": runtime_model}
    return target


@pytest.mark.parametrize("model", ["direct", "static", "light", "full"])
def test_schema_accepts_runtime_models(model):
    validate_yaml_target(_target(model))


@pytest.mark.parametrize("userspace", [
    {"runtime_model": "managed"},
    {"runtime_model": "unknown"},
    {"runtime_model": "full", "root": "custom"},
])
def test_schema_rejects_unknown_runtime_configuration(userspace):
    target = _target()
    target["userspace"] = userspace
    with pytest.raises(SystemExit):
        validate_yaml_target(target)


def test_schema_rejects_top_level_runtime_model():
    target = _target()
    target["runtime_model"] = "direct"
    with pytest.raises(SystemExit):
        validate_yaml_target(target)


@pytest.mark.parametrize(
    "model,component,model_id",
    [("direct", "user_smoke", 0), ("static", "rt-supervisor", 1),
     ("light", "init-lite", 2), ("full", "init", 3)],
)
def test_resolver_selects_one_root(tmp_path: Path, model, component, model_id):
    import yaml
    path = tmp_path / "target.yaml"
    path.write_text(yaml.safe_dump(_target(model)))
    resolved = resolve_yaml_target(path)
    assert resolved.userspace.runtime_model == model
    assert resolved.userspace.root_component == component
    assert resolved.build.cmake_defs["BHARAT_USERSPACE_RUNTIME_MODEL_ID"] == model_id


def test_resolver_defaults_legacy_target_to_full(tmp_path: Path):
    import yaml
    path = tmp_path / "target.yaml"
    path.write_text(yaml.safe_dump(_target()))
    resolved = resolve_yaml_target(path)
    assert resolved.userspace.runtime_model == "full"
    assert resolved.userspace.root_component == "init"


@pytest.mark.parametrize("arch,model", [
    ("arm64", "direct"), ("arm64", "light"),
    ("arm32", "static"), ("riscv64", "full"),
    ("riscv32", "direct"),
])
def test_runtime_model_is_orthogonal_to_architecture(tmp_path: Path, arch, model):
    import yaml
    target = _target(model)
    target["arch"] = arch
    path = tmp_path / f"{arch}-{model}.yaml"
    path.write_text(yaml.safe_dump(target))
    resolved = resolve_yaml_target(path)
    assert resolved.arch == arch
    assert resolved.userspace.runtime_model == model


@pytest.mark.parametrize("target", [
    "arm32_rtos_mpu_headless", "riscv32_rtos_mpu_headless",
    "arm64_rtos_mmu_lite_headless", "riscv64_rtos_mmu_lite_headless",
    "x86_64_rtos_mmu_lite_headless",
])
def test_rtos_targets_explicitly_launch_static_supervisor(target):
    repo = Path(__file__).resolve().parents[3]
    resolved = resolve_yaml_target(repo / "delivery/targets/qemu" / f"{target}.yaml")
    assert resolved.userspace.runtime_model == "static"
    assert resolved.userspace.root_component == "rt-supervisor"
    # The supervisor starts its programs from these modules
    graph = resolved.source_metadata["resolved_service_graph"]
    assert [name for name in graph if name != "_metadata"] == ["rt_task", "rt_libc"]
    assert graph["rt_task"]["state"] == graph["rt_libc"]["state"] == "required"


@pytest.mark.parametrize("target,level", [
    ("x86_64_desktop_gui", "windows"), ("arm64_mobile_gui", "single"), ("x86_64_desktop_headless", "none"),
    ("arm64_automotive_headless", "none"), ("arm32_rtos_mpu_headless", "none"),
    ("arm64_desktop_smp_gui", "windows"), ("arm64_infotainment_gui", "single"),
    ("arm32_edge_gui", "single"), ("riscv32_edge_gui", "single"),
    ("arm32_edge_headless", "none"), ("riscv32_edge_headless", "none"),
])
def test_each_kind_of_device_has_its_gui_level(target, level):
    repo = Path(__file__).resolve().parents[3]
    resolved = resolve_yaml_target(repo / "delivery/targets/qemu" / f"{target}.yaml")
    graph = resolved.source_metadata["resolved_service_graph"]
    names = [name for name in GUI_LEVELS["windows"] if name in graph]
    assert names == list(GUI_LEVELS[level])
    assert resolved.build.cmake_defs["BHARAT_GUI_LEVEL"] == level
    for name in GUI_LEVELS["windows"]:
        assert resolved.build.cmake_defs[f"BHARAT_BUILD_SVC_{name.upper()}"] == ("ON" if name in names else "OFF")


def test_a_target_can_choose_its_gui_level():
    target = {"device_profile": "desktop", "build": {"cmake_defs": {"BHARAT_BOOT_GUI": True}}}
    assert gui_level(target) == "windows"
    for level in GUI_LEVELS:
        assert gui_level({**target, "gui_level": level}) == level
    with pytest.raises(ValueError, match="Unknown gui_level"):
        gui_level({**target, "gui_level": "huge"})
    # A level that the build cannot have is an error, and not silently less
    for changed in ({"device_profile": "rtos"}, {"build": {}}):
        assert gui_level({**target, **changed}) == "none"
        with pytest.raises(ValueError, match="needs BHARAT_BOOT_GUI"):
            gui_level({**target, **changed, "gui_level": "single"})


@pytest.mark.parametrize("target,starts", [
    ("x86_64_desktop_gui", True), ("riscv64_desktop_gui", True), ("arm64_mobile_gui", True),
    ("x86_64_desktop_headless", False), ("arm32_edge_gui", True), ("arm32_edge_headless", False),
])
def test_desktop_programs_are_packed_where_init_starts_them(target, starts):
    repo = Path(__file__).resolve().parents[3]
    resolved = resolve_yaml_target(repo / "delivery/targets/qemu" / f"{target}.yaml")
    graph = resolved.source_metadata["resolved_service_graph"]
    for name in ("display_broker", "input_service", "gui_showcase"):
        assert (name in graph) == starts
        # OFF as well: another target may have left ON in the same build directory
        assert resolved.build.cmake_defs[f"BHARAT_BUILD_SVC_{name.upper()}"] == (
            "ON" if starts else "OFF")
