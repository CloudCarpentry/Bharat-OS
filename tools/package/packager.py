from pathlib import Path
import json
import subprocess

from tools.build.models import ArtifactRecord, BuildOutputs, PackageOutputs, PackagePlan, ResolvedTarget
from tools.build.footprint_comparison import FootprintReportError, build_configuration
from tools.build.paths import get_manifest_dir, get_packaged_dir
from tools.build.service_graph import (AI_EXECUTABLES, AI_PROGRAMS, ENERGY_EXECUTABLES,
                                       ENERGY_PROGRAMS, MACHINE_PROGRAMS, WINDOW_PROGRAMS)
from tools.pack_resolver import image
from tools.package.artifact_registry import ArtifactRegistry
from tools.build.manifest_writer import write_run_manifest, write_flash_manifest, write_debug_manifest


FDT_MAGIC = 0xD00DFEED
FDT_HEADER_SIZE = 40


def _compact_qemu_dtb(dtb_path: Path) -> None:
    """Remove QEMU dumpdtb padding so it cannot overlap the ARM64 kernel."""
    data = dtb_path.read_bytes()
    if len(data) < FDT_HEADER_SIZE:
        raise RuntimeError(f"QEMU generated a truncated DTB: {dtb_path}")

    magic = int.from_bytes(data[0:4], byteorder="big")
    total_size = int.from_bytes(data[4:8], byteorder="big")
    if magic != FDT_MAGIC or total_size < FDT_HEADER_SIZE or total_size > len(data):
        raise RuntimeError(f"QEMU generated an invalid DTB: {dtb_path}")

    struct_offset = int.from_bytes(data[8:12], byteorder="big")
    strings_offset = int.from_bytes(data[12:16], byteorder="big")
    reserve_offset = int.from_bytes(data[16:20], byteorder="big")
    strings_size = int.from_bytes(data[32:36], byteorder="big")
    struct_size = int.from_bytes(data[36:40], byteorder="big")

    reserve_end = reserve_offset
    while reserve_end + 16 <= total_size:
        address = int.from_bytes(data[reserve_end:reserve_end + 8], "big")
        size = int.from_bytes(data[reserve_end + 8:reserve_end + 16], "big")
        reserve_end += 16
        if address == 0 and size == 0:
            break
    else:
        raise RuntimeError(f"QEMU generated an invalid DTB reserve map: {dtb_path}")

    compact_size = max(FDT_HEADER_SIZE, reserve_end,
                       struct_offset + struct_size,
                       strings_offset + strings_size)
    if compact_size > total_size:
        raise RuntimeError(f"QEMU generated an invalid DTB layout: {dtb_path}")

    compact = bytearray(data[:compact_size])
    compact[4:8] = compact_size.to_bytes(4, byteorder="big")
    dtb_path.write_bytes(compact)


def make_package_plan(target: ResolvedTarget, build_outputs: BuildOutputs, repo_root: Path) -> PackagePlan:
    packaged_dir = get_packaged_dir(target, repo_root)
    manifest_dir = get_manifest_dir(target, repo_root)

    return PackagePlan(
        target=target,
        build_outputs=build_outputs,
        packaged_dir=packaged_dir,
        manifest_dir=manifest_dir
    )


def _candidate_root_binary_paths(build_dir: Path, binary_name: str) -> list[Path]:
    paths = [
        build_dir / "core" / "services" / "core" / binary_name / binary_name,
        build_dir / "services" / "core" / binary_name / binary_name,
        build_dir / "core" / "services" / binary_name / binary_name,
        build_dir / "services" / binary_name / binary_name,
    ]
    if binary_name == "user_smoke":
        paths = [
            build_dir / "bharat_user" / "apps" / "user_smoke" / binary_name,
            build_dir / "experience" / "user" / "apps" / "user_smoke" / binary_name,
        ] + paths
    elif binary_name == "display_broker":
        paths = [build_dir / "core" / "services" / "system" / binary_name / binary_name] + paths
    elif binary_name == "mobile_telephony":
        paths = [build_dir / "core" / "services" / "mobile" / binary_name] + paths
    elif binary_name == "device_power":
        paths = [build_dir / "core" / "services" / "device_power" / binary_name] + paths
    elif binary_name == "input_service":
        paths = [build_dir / "core" / "services" / "device" / "inputmgr" / binary_name] + paths
    elif binary_name == "actuator_manager":
        paths = [build_dir / "core" / "services" / "device" / "actuator_mgr" / binary_name] + paths
    elif binary_name in ("gui_showcase", *WINDOW_PROGRAMS, "machine_controller", "conveyor_simulator",
                         *AI_EXECUTABLES, *ENERGY_EXECUTABLES):
        paths = [
            build_dir / "bharat_user" / "apps" / f"{binary_name}_build" / binary_name,
            build_dir / "experience" / "user" / "apps" / f"{binary_name}_build" / binary_name,
        ] + paths
    elif binary_name == "ecu_cooling_fan":
        paths = [
            build_dir / "bharat_user" / "apps" / "ecu_cooling_fan_build" / binary_name,
            build_dir / "experience" / "user" / "apps" / "ecu_cooling_fan_build" / binary_name,
            build_dir / "apps" / binary_name / binary_name,
        ] + paths
    return paths


def _find_required_root_binary(build_dir: Path, binary_name: str) -> Path:
    build_dir_resolved = Path(build_dir).resolve()
    for path in _candidate_root_binary_paths(build_dir, binary_name):
        if path.is_file():
            # Reject symlink escapes outside the build directory.
            if path.is_symlink():
                try:
                    path.resolve().relative_to(build_dir_resolved)
                except ValueError:
                    continue
            return path
        exe_path = path.with_suffix(".exe")
        if exe_path.is_file():
            if exe_path.is_symlink():
                try:
                    exe_path.resolve().relative_to(build_dir_resolved)
                except ValueError:
                    continue
            return exe_path

    candidates = ", ".join(str(path) for path in _candidate_root_binary_paths(build_dir, binary_name))
    raise RuntimeError(
        f"Required compiled root payload '{binary_name}' was not produced; "
        f"refusing to package a synthetic boot module. Checked: {candidates}"
    )


def execute_package(plan: PackagePlan, repo_root: Path) -> PackageOutputs:
    print(f"\n[Package] Starting packaging for {plan.target.name}")

    plan.packaged_dir.mkdir(parents=True, exist_ok=True)
    plan.manifest_dir.mkdir(parents=True, exist_ok=True)

    registry = ArtifactRegistry()

    # Fail-closed validation of transforms before invoking them.
    try:
        registry.validate_transforms(plan.target.package.transforms, plan.build_outputs.build_dir)
    except ValueError as e:
        print(f"Error validating transforms: {e}")
        raise RuntimeError(str(e))

    packaged_artifacts = list(plan.build_outputs.artifacts)

    # Process transforms
    boot_artifact_path = None
    for transform_cfg in plan.target.package.transforms:
        # Resolve inputs/outputs relative to build dir usually
        input_path = plan.build_outputs.build_dir / transform_cfg.input
        output_path = plan.build_outputs.build_dir / transform_cfg.output

        try:
            print(f"[Package] Applying transform {transform_cfg.type}: {input_path} -> {output_path}")
            registry.apply_transform(transform_cfg.type, input_path, output_path)

            # If the output matches our boot_artifact requirement, store it
            if plan.target.run and plan.target.run.boot_artifact:
                if transform_cfg.output == plan.target.run.boot_artifact:
                    boot_artifact_path = output_path

            if plan.target.flash and plan.target.flash.artifact:
                if transform_cfg.output == plan.target.flash.artifact:
                    packaged_artifacts.append(
                        ArtifactRecord(kind="flash_artifact", path=output_path, producer=f"transform_{transform_cfg.type}")
                    )

        except Exception as e:
            print(f"Error applying transform {transform_cfg.type}: {e}")
            raise e

    if boot_artifact_path:
        packaged_artifacts.append(
            ArtifactRecord(kind="run_boot_artifact", path=boot_artifact_path, producer="packager")
        )
    elif plan.target.run and plan.target.run.boot_artifact:
        # Fallback for when the artifact wasn't generated by a transform, e.g. it is the canonical elf
        boot_artifact_path = plan.build_outputs.build_dir / plan.target.run.boot_artifact
        packaged_artifacts.append(
            ArtifactRecord(kind="run_boot_artifact", path=boot_artifact_path, producer="packager_fallback")
        )

    # -------------------------------------------------------------
    # Package the single root selected by the orthogonal userspace model.
    # -------------------------------------------------------------
    import struct

    binary_name = plan.target.userspace.root_component
    src_binary = _find_required_root_binary(plan.build_outputs.build_dir, binary_name)

    init_module_path = plan.packaged_dir / "init_module.bin"

    payload_bytes = src_binary.read_bytes()
    print(f"[Package] Found compiled root payload '{binary_name}' for runtime model "
          f"'{plan.target.userspace.runtime_model}' at {src_binary} ({len(payload_bytes)} bytes)")

    # Create the versioned Bharat boot-module container header:
    magic = 0xB4A2D1A5
    abi_version = 0x0100
    header_size = 128
    module_kind = 1
    payload_offset = 128
    payload_size = len(payload_bytes)
    target_arch = 0
    elf_class = 0
    flags = 0
    name = (f"apps/{binary_name}" if binary_name in ("user_smoke", "ecu_cooling_fan")
            else f"services/{binary_name}")
    name_len = len(name)
    digest_algo = 0
    digest = b"\x00" * 32
    name_bytes = name.encode("utf-8")[:32].ljust(32, b"\x00")
    padding = b"\x00" * 20

    header = struct.pack(
        "<IIIIIIIIIII32s32s20s",
        magic, abi_version, header_size, module_kind, payload_offset, payload_size,
        target_arch, elf_class, flags, name_len, digest_algo, digest, name_bytes, padding
    )

    bundle = bytearray(header + payload_bytes)

    resolved_graph = plan.target.source_metadata.get("resolved_service_graph", {})

    if binary_name in ("init", "init-lite", "rt-supervisor"):
        for service_name, svc_data in resolved_graph.items():
            if service_name == "_metadata":
                continue
            boot_cls = svc_data["info"].get("boot_class")
            if boot_cls in ("CORE", "ON_REQUEST"):
                try:
                    executable = svc_data["info"].get("executable", service_name)
                    service_path = _find_required_root_binary(plan.build_outputs.build_dir, executable)
                    service_bytes = service_path.read_bytes()
                    module_id = svc_data["info"].get("module_id", service_name)
                    encoded_service_name = f"services/{module_id}".encode("utf-8")
                    service_header = struct.pack(
                        "<IIIIIIIIIII32s32s20s", magic, abi_version, header_size, 3,
                        payload_offset, len(service_bytes), target_arch, elf_class, flags,
                        len(encoded_service_name), digest_algo, digest, encoded_service_name.ljust(32, b"\x00"), padding)
                    bundle.extend(service_header)
                    bundle.extend(service_bytes)
                    print(f"[Package] Added real bootstrap executable {service_name}: {len(service_bytes)} bytes")
                except RuntimeError as e:
                    if svc_data["state"] == "required" and service_name in (
                            "namesvc", "process_manager", "rt_task", "rt_libc", "display_broker", "input_service",
                            "mobile_telephony", "device_power",
                            "gui_showcase", *WINDOW_PROGRAMS, *MACHINE_PROGRAMS, *ENERGY_PROGRAMS, *AI_PROGRAMS,
                            "linux_hello"):
                         raise RuntimeError(f"Required bootstrap executable '{service_name}' is missing: {e}")
                    print(f"[Package] Warning: Bootstrap executable {service_name} not found, skipping: {e}")

    init_module_path.write_bytes(bundle)
    print(f"[Package] Packaged and wrote Bharat boot-module container to {init_module_path}")

    pack = plan.target.source_metadata.get("pack")
    pack_report = plan.manifest_dir / image.REPORT_NAME
    pack_report.unlink(missing_ok=True)  # targets share this folder
    if pack:
        image.check_image(
            plan.target.name, pack, binary_name,
            {name: service["info"].get("module_id", name)
             for name, service in resolved_graph.items() if name != "_metadata"},
            plan.build_outputs.build_dir / plan.target.kernel.canonical_elf, init_module_path,
            plan.build_outputs.build_dir, pack_report, repo_root)

    service_manifest_path = plan.manifest_dir / "service-manifest.json"
    with open(service_manifest_path, "w") as f:
        import json
        json.dump(resolved_graph, f, indent=2)
    packaged_artifacts.append(
        ArtifactRecord(kind="service_manifest", path=service_manifest_path, producer="packager_boot_module")
    )

    packaged_artifacts.append(
        ArtifactRecord(kind="init_module", path=init_module_path,
                       producer="packager_boot_module",
                       metadata={"module_name": name,
                                 "runtime_model": plan.target.userspace.runtime_model})
    )

    manifest_paths = {}

    outputs = PackageOutputs(
        target=plan.target,
        artifacts=packaged_artifacts,
        manifest_paths=manifest_paths
    )

    if plan.target.boot.dtb.required and plan.target.boot.dtb.mode == "qemu_generated":
        dtb_path = plan.manifest_dir / "hw.dtb"
        qemu_bin_map = {
            "x86_64": "qemu-system-x86_64",
            "arm64": "qemu-system-aarch64",
            "riscv64": "qemu-system-riscv64",
            "arm32": "qemu-system-arm",
            "riscv32": "qemu-system-riscv32",
        }
        qemu_exe = qemu_bin_map.get(plan.target.arch, f"qemu-system-{plan.target.arch}")
        dtb_cmd = [qemu_exe]
        if plan.target.run and plan.target.run.machine:
            dtb_cmd.extend(["-machine", plan.target.run.machine + ",dumpdtb=" + str(dtb_path)])

        if plan.target.run and plan.target.run.cpu:
            dtb_cmd.extend(["-cpu", plan.target.run.cpu])

        if plan.target.run and plan.target.run.smp:
            dtb_cmd.extend(["-smp", str(plan.target.run.smp)])

        print(f"[Package] Generating QEMU DTB: {' '.join(dtb_cmd)}")
        import subprocess
        subprocess.run(dtb_cmd, capture_output=True, check=True)
        if dtb_path.exists():
            # QEMU pads dumpdtb output (commonly to 1 MiB).  On ARM virt the
            # blob is handed off at RAM base while the kernel starts only
            # 512 KiB later, so retaining that padding creates an overlapping
            # boot artifact.  Keep only the FDT header's declared total size.
            _compact_qemu_dtb(dtb_path)
            packaged_artifacts.append(
                ArtifactRecord(kind="dtb", path=dtb_path, producer="qemu_dumpdtb")
            )

    if plan.target.run:
        run_manifest_path = plan.manifest_dir / "run-manifest.json"
        manifest_paths["run"] = write_run_manifest(plan.target, outputs, run_manifest_path)

    if plan.target.flash:
        flash_manifest_path = plan.manifest_dir / "flash-manifest.json"
        manifest_paths["flash"] = write_flash_manifest(plan.target, outputs, flash_manifest_path)

    if plan.target.debug:
        debug_manifest_path = plan.manifest_dir / "debug-manifest.json"
        manifest_paths["debug"] = write_debug_manifest(plan.target, outputs, debug_manifest_path)

    footprint_report = _write_footprint_report(plan, packaged_artifacts)
    manifest_paths["footprint_report"] = footprint_report

    return outputs


def package_flash_xip_modules(
    plan: PackagePlan,
    *,
    flash_origin: int,
    flash_size: int,
    sram_origin: int,
    sram_size: int,
    modules: list[tuple[str, Path]],
    max_mpu_regions: int = 8,
    stack_bytes: int = 4096,
    min_region_align: int = 4,
    pad_to_flash_size: bool = False,
) -> tuple[Path, Path, dict]:
    """Package board-authorized native XIP ELF modules using flash_xip_packager."""
    from tools.package.flash_xip_packager import package_flash_xip_images

    out_bin = plan.packaged_dir / "flash_xip.bin"
    out_manifest = plan.manifest_dir / "flash-xip-manifest.json"
    manifest = package_flash_xip_images(
        flash_origin=flash_origin,
        flash_size=flash_size,
        sram_origin=sram_origin,
        sram_size=sram_size,
        modules=modules,
        output_bin=out_bin,
        output_manifest=out_manifest,
        max_mpu_regions=max_mpu_regions,
        stack_bytes=stack_bytes,
        min_region_align=min_region_align,
        pad_to_flash_size=pad_to_flash_size,
    )
    return out_bin, out_manifest, manifest


def _write_footprint_report(plan: PackagePlan, artifacts: list[ArtifactRecord]) -> Path:
    from tools.build.footprint import evaluate_target_footprint

    repo_root = Path(__file__).resolve().parents[2]
    report_path = plan.manifest_dir / "footprint-report.json"
    by_kind = {}
    elf_path = None
    for artifact in artifacts:
        size = artifact.path.stat().st_size if artifact.path.exists() else 0
        by_kind.setdefault(artifact.kind, 0)
        by_kind[artifact.kind] += size
        if artifact.kind in ("kernel_elf", "elf") and elf_path is None and artifact.path.exists():
            elf_path = artifact.path

    map_path = None
    if elf_path is not None:
        candidate_map = elf_path.with_suffix(".map")
        if candidate_map.is_file():
            map_path = candidate_map
        else:
            maps = sorted(plan.build_dir.glob("*.map"))
            if maps:
                map_path = maps[0]

    eval_result = evaluate_target_footprint(
        plan.target,
        repo_root,
        elf_path=elf_path,
        map_path=map_path,
        strict=False,
    )

    configuration = None
    configuration_error = None
    if eval_result.get("elf_measurement") is not None:
        try:
            if plan.build_outputs.build_dir is None:
                raise FootprintReportError("Package plan does not identify its build directory")
            configuration = build_configuration(plan.target, plan.build_outputs.build_dir)
            eval_result["elf_measurement"]["configuration"] = configuration
        except FootprintReportError as exc:
            configuration_error = str(exc)

    payload = {
        "target": plan.target.name,
        "arch": plan.target.arch,
        "footprint_profile": plan.target.footprint_profile,
        "status": eval_result["status"],
        "configuration": configuration,
        "configuration_error": configuration_error,
        "provenance": _footprint_provenance(repo_root),
        "binary_size_breakdown_bytes": by_kind,
        "total_artifact_size_bytes": sum(by_kind.values()),
        "elf_measurement": eval_result.get("elf_measurement"),
        "top_10_consumers": (eval_result.get("attribution") or {}).get("top_consumers", []),
        "region_validation": eval_result.get("region_validation"),
    }
    with open(report_path, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2, sort_keys=True)
    return report_path


def _footprint_provenance(repo_root: Path) -> dict[str, object]:
    """Record Git provenance without using it as a comparison compatibility key."""
    try:
        revision = subprocess.run(
            ["git", "-C", str(repo_root), "rev-parse", "--verify", "HEAD"],
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
        if revision.returncode != 0:
            return {}
        dirty = subprocess.run(
            ["git", "-C", str(repo_root), "diff-index", "--quiet", "HEAD", "--"],
            capture_output=True,
            timeout=5,
            check=False,
        )
        if dirty.returncode not in (0, 1):
            return {"revision": revision.stdout.strip()}
        return {
            "revision": revision.stdout.strip(),
            "dirty_tracked_files": dirty.returncode == 1,
        }
    except (OSError, subprocess.TimeoutExpired):
        return {}
