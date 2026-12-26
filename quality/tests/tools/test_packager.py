from pathlib import Path

import pytest

from tools.build.models import (
    BootConfig,
    BuildConfig,
    BuildOutputs,
    DtbConfig,
    KernelConfig,
    PackageConfig,
    PackagePlan,
    ResolvedTarget,
    UserspaceConfig,
)
from tools.build.target_resolver import resolve_yaml_target
from tools.package.packager import FDT_MAGIC, _compact_qemu_dtb, _find_required_root_binary, execute_package


def _dtb_bytes(total_size: int, padded_size: int) -> bytes:
    header = bytearray(40)
    header[0:4] = FDT_MAGIC.to_bytes(4, "big")
    header[4:8] = padded_size.to_bytes(4, "big")
    header[8:12] = (56).to_bytes(4, "big")
    header[12:16] = (60).to_bytes(4, "big")
    header[16:20] = (40).to_bytes(4, "big")
    header[32:36] = (total_size - 60).to_bytes(4, "big")
    header[36:40] = (4).to_bytes(4, "big")
    return bytes(header) + bytes(padded_size - len(header))


def test_compact_qemu_dtb_removes_padding(tmp_path: Path) -> None:
    dtb = tmp_path / "hw.dtb"
    dtb.write_bytes(_dtb_bytes(total_size=64, padded_size=1024))

    _compact_qemu_dtb(dtb)

    assert len(dtb.read_bytes()) == 64


@pytest.mark.parametrize(
    "contents",
    [
        b"too short",
        b"BAD!" + (40).to_bytes(4, "big") + bytes(32),
        FDT_MAGIC.to_bytes(4, "big") + (128).to_bytes(4, "big") + bytes(32),
    ],
)
def test_compact_qemu_dtb_rejects_invalid_blob(tmp_path: Path, contents: bytes) -> None:
    dtb = tmp_path / "hw.dtb"
    dtb.write_bytes(contents)

    with pytest.raises(RuntimeError, match="DTB"):
        _compact_qemu_dtb(dtb)


def test_packager_rejects_missing_required_root_payload(tmp_path: Path) -> None:
    with pytest.raises(RuntimeError, match="Required compiled root payload 'init'.*synthetic boot module"):
        _find_required_root_binary(tmp_path, "init")


def test_packager_finds_required_service_payload(tmp_path: Path) -> None:
    payload = tmp_path / "core" / "services" / "core" / "init" / "init"
    payload.parent.mkdir(parents=True)
    payload.write_bytes(b"compiled-init")

    assert _find_required_root_binary(tmp_path, "init") == payload


def _minimal_package_plan(tmp_path: Path) -> PackagePlan:
    target = ResolvedTarget(
        name="unit_target",
        kind="qemu_target",
        arch="x86_64",
        board="qemu",
        device_profile="desktop",
        personality_profile="headless",
        execution_profile="gp",
        userspace=UserspaceConfig(runtime_model="full", root_component="init"),
        build=BuildConfig(cmake_preset="unit", cmake_defs={}),
        kernel=KernelConfig(canonical_elf="kernel.elf"),
        boot=BootConfig(protocol="multiboot2", artifact_format="elf", dtb=DtbConfig(mode="qemu_generated", required=False)),
        package=PackageConfig(transforms=[]),
    )
    return PackagePlan(
        target=target,
        build_outputs=BuildOutputs(target=target, build_dir=tmp_path / "build"),
        packaged_dir=tmp_path / "pkg",
        manifest_dir=tmp_path / "manifests",
    )


def test_execute_package_fails_closed_without_required_service_payload(tmp_path: Path) -> None:
    plan = _minimal_package_plan(tmp_path)
    plan.build_outputs.build_dir.mkdir()

    with pytest.raises(RuntimeError, match="Required compiled root payload 'init'.*synthetic boot module"):
        execute_package(plan, tmp_path)

    assert not (plan.packaged_dir / "init_module.bin").exists()


def _use_shipped_service_graph(plan: PackagePlan) -> None:
    """Attach the service graph that the resolver builds for a shipped target."""
    repo_root = Path(__file__).resolve().parents[3]
    target_yaml = repo_root / "delivery" / "targets" / "qemu" / "x86_64_hmem_demo.yaml"
    graph = resolve_yaml_target(target_yaml).source_metadata["resolved_service_graph"]
    plan.target.source_metadata["resolved_service_graph"] = graph


def test_packager_rejects_missing_required_bootstrap_service(tmp_path: Path) -> None:
    plan = _minimal_package_plan(tmp_path)
    _use_shipped_service_graph(plan)
    init_bin = plan.build_outputs.build_dir / "core" / "services" / "core" / "init" / "init"
    init_bin.parent.mkdir(parents=True)
    init_bin.write_bytes(b"ELF_INIT_DATA")

    with pytest.raises(RuntimeError, match="Required bootstrap executable '(namesvc|process_manager)' is missing"):
        execute_package(plan, tmp_path)

    assert not (plan.packaged_dir / "init_module.bin").exists()


def test_packager_delivers_bootstrap_modules_for_core_bootstrap_target(tmp_path: Path) -> None:
    plan = _minimal_package_plan(tmp_path)
    _use_shipped_service_graph(plan)
    build_dir = plan.build_outputs.build_dir
    build_dir.mkdir(parents=True)

    # Create fake compiled binaries for init, namesvc, process_manager
    init_bin = build_dir / "core" / "services" / "core" / "init" / "init"
    init_bin.parent.mkdir(parents=True, exist_ok=True)
    init_bin.write_bytes(b"ELF_INIT_DATA")

    namesvc_bin = build_dir / "core" / "services" / "namesvc" / "namesvc"
    namesvc_bin.parent.mkdir(parents=True, exist_ok=True)
    namesvc_bin.write_bytes(b"ELF_NAMESVC_DATA")

    pm_bin = build_dir / "core" / "services" / "process_manager" / "process_manager"
    pm_bin.parent.mkdir(parents=True, exist_ok=True)
    pm_bin.write_bytes(b"ELF_PM_DATA")

    outputs = execute_package(plan, tmp_path)
    init_mod = plan.packaged_dir / "init_module.bin"
    assert init_mod.exists()

    bundle_bytes = init_mod.read_bytes()
    # Verify module names are present with their expected prefixes
    assert b"services/init\x00" in bundle_bytes
    assert b"services/namesvc\x00" in bundle_bytes
    assert b"services/process_manager\x00" in bundle_bytes


def test_hmem_demo_target_configuration_includes_core_bootstrap() -> None:
    import yaml
    repo_root = Path(__file__).resolve().parents[3]
    hmem_target_path = repo_root / "delivery" / "targets" / "qemu" / "x86_64_hmem_demo.yaml"
    assert hmem_target_path.exists()

    with open(hmem_target_path, "r") as f:
        data = yaml.safe_load(f)

    cmake_defs = data.get("build", {}).get("cmake_defs", {})
    assert cmake_defs.get("BHARAT_INIT_CORE_BOOTSTRAP_ONLY") in ("ON", True), (
        "x86_64_hmem_demo must include BHARAT_INIT_CORE_BOOTSTRAP_ONLY so required bootstrap modules are packaged"
    )


def test_full_runtime_targets_build_their_bootstrap_services() -> None:
    """A target without this option builds no namesvc, and packaging fails on a clean build."""
    import yaml
    repo_root = Path(__file__).resolve().parents[3]
    contract = yaml.safe_load((repo_root / "quality/contracts/boot/headless_boot_contract.yaml").read_text())

    missing = []
    for name in contract["targets"]:
        path = repo_root / "delivery" / "targets" / "qemu" / f"{name}.yaml"
        if not path.exists():
            continue
        target = yaml.safe_load(path.read_text())
        if (target.get("userspace") or {}).get("runtime_model", "full") != "full":
            continue
        if target["build"]["cmake_defs"].get("BHARAT_INIT_CORE_BOOTSTRAP_ONLY") not in ("ON", True):
            missing.append(name)
    assert missing == []


def test_only_kernels_with_the_linux_layer_get_the_linux_program() -> None:
    targets = Path(__file__).resolve().parents[3] / "delivery" / "targets" / "qemu"

    def services(name: str) -> dict:
        return resolve_yaml_target(targets / f"{name}.yaml").source_metadata["resolved_service_graph"]

    for name in ("x86_64_desktop", "arm64_desktop", "arm32_edge", "riscv64_desktop"):
        assert services(f"{name}_headless_linux")["linux_hello"]["state"] == "required"
    assert "linux_hello" not in services("x86_64_desktop_smp_headless")
