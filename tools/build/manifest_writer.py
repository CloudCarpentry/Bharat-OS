import json
from pathlib import Path

from tools.build.boot_image_layout import validate_boot_program_image
from tools.build.models import BuildOutputs, PackageOutputs, ResolvedTarget


def write_build_manifest(outputs: BuildOutputs) -> Path:
    manifest_path = outputs.manifest_path

    data = {
        "target_name": outputs.target.name,
        "build_dir": str(outputs.build_dir),
        "artifacts": [
            {
                "kind": a.kind,
                "path": str(a.path),
                "producer": a.producer,
                "description": a.description,
                "metadata": a.metadata
            }
            for a in outputs.artifacts
        ]
    }

    with open(manifest_path, "w") as f:
        json.dump(data, f, indent=2)

    print(f"[Build] Emitted build manifest to {manifest_path}")
    return manifest_path


def write_run_manifest(target: ResolvedTarget, package_outputs: PackageOutputs, path: Path) -> Path:
    artifacts = {}
    for a in package_outputs.artifacts:
        # Very simple map for now. A real implementation might filter by kind.
        if a.kind == "run_boot_artifact":
            artifacts["boot_artifact"] = str(a.path)
        elif a.kind == "kernel_elf":
            artifacts["canonical_elf"] = str(a.path)

        elif a.kind == "dtb":
            artifacts["dtb_path"] = str(a.path)
        elif a.kind == "init_module":
            artifacts["init_module"] = str(a.path)
            artifacts["root_module_name"] = a.metadata.get("module_name", "")

    if not "boot_artifact" in artifacts:
        # Fallback to kernel elf if no transform produced a specific boot artifact
        artifacts["boot_artifact"] = artifacts.get("canonical_elf", "")

    run_cfg = target.run
    boot_image_validation = None
    if target.boot.init_module_region is not None:
        init_module = artifacts.get("init_module")
        if not init_module:
            raise RuntimeError(
                f"{target.name}: target declares an init-module RAM slot but the "
                "package has no init_module artifact"
            )
        region = target.boot.init_module_region
        boot_image_validation = validate_boot_program_image(
            target_name=target.name,
            artifact_path=init_module,
            region=region,
        )
        boot_image_validation["region"] = {
            "name": region.name,
            "origin": region.origin,
            "length": region.length,
            "alignment": region.alignment,
            "next_region": region.next_region,
        }
        print(
            f"[Package] Boot image validation {boot_image_validation['status']}: "
            f"target={target.name} artifact={boot_image_validation['artifact']} "
            f"size={boot_image_validation['artifact_size_bytes']} bytes "
            f"available={boot_image_validation['available_region_bytes']} bytes "
            f"headroom={boot_image_validation['remaining_headroom_bytes']} bytes"
        )
        if boot_image_validation["status"] != "PASS":
            reasons = "; ".join(boot_image_validation["violations"])
            raise RuntimeError(f"Boot image validation failed: {reasons}")

    data = {
        "target_name": target.name,
        "arch": target.arch,
        "board": target.board,
        "runner_type": run_cfg.backend,
        "run_config": {
            "machine": run_cfg.machine,
            "cpu": run_cfg.cpu,
            "memory": run_cfg.memory,
            "smp": run_cfg.smp if run_cfg.smp is not None else 1,
            "required_online_cpus": run_cfg.required_online_cpus,
            "ap_boot_timeout_ms": run_cfg.ap_boot_timeout_ms,
            "serial": run_cfg.serial,
            "display": run_cfg.display,
            "nographic": run_cfg.nographic,
            "extra_args": run_cfg.extra_args,
            "reboot_policy": run_cfg.reboot_policy
        },
        "artifacts": artifacts,
        "boot_image_validation": boot_image_validation,
        "boot_contract": {
            "protocol": target.boot.protocol,
            "cmdline": target.boot.cmdline,
            "dtb": {
                "mode": target.boot.dtb.mode,
                "required": target.boot.dtb.required,
                "path": artifacts.get("dtb_path", "")
            }
        }
    }

    with open(path, "w") as f:
        json.dump(data, f, indent=2)

    print(f"[Package] Emitted run manifest to {path}")
    return path


def write_flash_manifest(target: ResolvedTarget, package_outputs: PackageOutputs, path: Path) -> Path:
    artifacts = {}
    for a in package_outputs.artifacts:
        if a.kind == "flash_artifact":
            artifacts["flash_artifact"] = str(a.path)

    if not "flash_artifact" in artifacts:
        artifacts["flash_artifact"] = ""

    flash_cfg = target.flash
    data = {
        "target_name": target.name,
        "flash_config": {
            "backend": flash_cfg.backend,
            "probe": flash_cfg.probe,
            "verify": flash_cfg.verify,
            "reset_after_flash": flash_cfg.reset_after_flash,
        },
        "artifacts": artifacts
    }

    with open(path, "w") as f:
        json.dump(data, f, indent=2)

    print(f"[Package] Emitted flash manifest to {path}")
    return path


def write_debug_manifest(target: ResolvedTarget, package_outputs: PackageOutputs, path: Path) -> Path:
    artifacts = {}
    for a in package_outputs.artifacts:
        if a.kind == "kernel_elf":
            artifacts["canonical_elf"] = str(a.path)

    artifacts["symbols"] = artifacts.get("canonical_elf", "")

    debug_cfg = target.debug
    data = {
        "target_name": target.name,
        "debug_config": {
            "backend": debug_cfg.backend,
            "gdb_port": debug_cfg.gdb_port,
            "stop_on_entry": debug_cfg.stop_on_entry,
        },
        "artifacts": artifacts
    }

    with open(path, "w") as f:
        json.dump(data, f, indent=2)

    print(f"[Package] Emitted debug manifest to {path}")
    return path
