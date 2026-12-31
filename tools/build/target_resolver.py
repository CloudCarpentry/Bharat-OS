import sys
from pathlib import Path

from tools.build.path_aliases import resolve_target_yaml_alias
from tools.build.models import (
    BootConfig,
    BootImageRegion,
    BuildConfig,
    DebugConfig,
    DtbConfig,
    FlashConfig,
    ImplementationMaturityPolicy,
    KernelConfig,
    PackageConfig,
    PackageTransformConfig,
    ResolvedTarget,
    RunConfig,
    TargetInput,
    UserspaceConfig,
)

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SCHEMA_PATH = Path(__file__).parent.parent / "schemas" / "target.schema.yaml"

RUNTIME_ROOT_COMPONENTS = {
    "direct": "user_smoke",
    "static": "rt-supervisor",
    "light": "init-lite",
    "full": "init",
}

RUNTIME_MODEL_IDS = {name: index for index, name in enumerate(RUNTIME_ROOT_COMPONENTS)}

def _require_yaml_deps():
    try:
        import yaml  # type: ignore
        import jsonschema  # type: ignore
    except ModuleNotFoundError as exc:
        raise RuntimeError(
            "YAML target support requires optional Python dependencies "
            "(pyyaml and jsonschema). Install them or use --target for legacy "
            "build_config.json targets."
        ) from exc
    return yaml, jsonschema

def load_yaml_target(path: Path) -> dict:
    yaml, _ = _require_yaml_deps()
    resolved_path = resolve_target_yaml_path(path)
    if not resolved_path.exists():
        raise FileNotFoundError(f"Target YAML not found: {path}")
    with open(resolved_path, "r") as f:
        return yaml.safe_load(f)


def resolve_target_yaml_path(path: Path) -> Path:
    """
    Resolve YAML target path through migration aliases.
    Preferred location is delivery/targets/qemu, while tools/targets/qemu is
    kept as a legacy alias during transition.
    """
    resolved_path, used_alias = resolve_target_yaml_alias(path)
    if used_alias:
        print(f"[migration-warning] Using aliased target-yaml path: {path} -> {resolved_path}")
    return resolved_path

def validate_yaml_target(raw: dict) -> None:
    yaml, jsonschema = _require_yaml_deps()
    if not SCHEMA_PATH.exists():
        print(f"Error: Target schema not found at {SCHEMA_PATH}")
        sys.exit(1)

    with open(SCHEMA_PATH, "r") as f:
        schema = yaml.safe_load(f)

    try:
        jsonschema.validate(instance=raw, schema=schema)
    except jsonschema.exceptions.ValidationError as e:
        print(f"Schema Validation Error: {e.message}")
        sys.exit(1)

def augment_package_config(package_cfg: PackageConfig, arch: str, boot: BootConfig, kernel: KernelConfig) -> PackageConfig:
    transforms = list(package_cfg.transforms)
    existing_types = {t.type for t in transforms}

    # x86_64 Multiboot Quirk: Implied by protocol=multiboot2
    if arch == "x86_64" and boot.protocol == "multiboot2":
        if "multiboot_elf_fix" not in existing_types:
            transforms.append(PackageTransformConfig(
                type="multiboot_elf_fix",
                input=kernel.canonical_elf,
                output=kernel.canonical_elf.replace(".elf", ".elf32")
            ))
            # Note: We don't print here to keep resolver quiet, or use logging

    # Generic raw binary conversion: Implied by artifact_format=raw_bin
    if boot.artifact_format == "raw_bin" and "elf_to_bin" not in existing_types:
         transforms.append(PackageTransformConfig(
                type="elf_to_bin",
                input=kernel.canonical_elf,
                output=kernel.canonical_elf.replace(".elf", ".bin")
            ))

    return PackageConfig(transforms=transforms)

def resolve_yaml_target(path: Path) -> ResolvedTarget:
    resolved_path = resolve_target_yaml_path(path)
    raw = load_yaml_target(path)
    validate_yaml_target(raw)
    pack_answer = None
    if "pack" in raw:
        from tools.pack_resolver.target import apply_pack

        raw, pack_answer = apply_pack(raw, REPO_ROOT)

    # Map raw -> ResolvedTarget
    userspace_raw = raw.get("userspace", {})
    runtime_model = userspace_raw.get("runtime_model", "full")
    root_component = userspace_raw.get("root_component") or RUNTIME_ROOT_COMPONENTS[runtime_model]
    userspace_cfg = UserspaceConfig(
        runtime_model=runtime_model,
        root_component=root_component,
    )

    build_raw = raw.get("build", {})
    cmake_defs = dict(build_raw.get("cmake_defs", {}))
    cmake_defs["BHARAT_USERSPACE_RUNTIME_MODEL"] = runtime_model.upper()
    cmake_defs["BHARAT_USERSPACE_RUNTIME_MODEL_ID"] = RUNTIME_MODEL_IDS[runtime_model]

    from tools.build.service_graph import (AI_EXECUTABLES, DESKTOP_SERVICES, ENERGY_PROGRAMS,
                                           MACHINE_PROGRAMS, WINDOW_PROGRAMS, gui_level,
                                           resolve_service_graph)

    # Target tmp to pass to resolve_service_graph
    target_tmp = type('obj', (object,), {
        'userspace': type('obj', (object,), {'runtime_model': runtime_model}),
        'source_metadata': {"source_path": str(resolved_path)}
    })
    resolved_graph = resolve_service_graph(target_tmp, REPO_ROOT,
                                           raw["services"] if pack_answer else None)

    # Targets share build directories, and init asks for these: OFF must replace an earlier ON
    cmake_defs["BHARAT_GUI_LEVEL"] = gui_level(raw)
    for svc_name in (DESKTOP_SERVICES + WINDOW_PROGRAMS + MACHINE_PROGRAMS +
                     ENERGY_PROGRAMS + AI_EXECUTABLES):
        cmake_defs[f"BHARAT_BUILD_SVC_{svc_name.upper()}"] = "OFF"
    for svc_name, svc_data in resolved_graph.items():
        if svc_name != "_metadata":
            cmake_defs[f"BHARAT_BUILD_SVC_{svc_name.upper()}"] = "ON"

    
    execution_profile = raw.get("execution_profile")
    if execution_profile:
        cmake_defs["BHARAT_SYSTEM_PROFILE"] = execution_profile.upper()
    build_cfg = BuildConfig(
        cmake_preset=build_raw.get("cmake_preset", "unknown"),
        cmake_defs=cmake_defs
    )

    kernel_raw = raw.get("kernel", {})
    kernel_artifacts = kernel_raw.get("canonical_artifacts", {})
    kernel_cfg = KernelConfig(
        canonical_elf=kernel_artifacts.get("elf", "kernel/kernel.elf"),
        canonical_map=kernel_artifacts.get("map"),
        canonical_symbols=kernel_artifacts.get("symbols"),
    )

    boot_raw = raw.get("boot", {})
    dtb_raw = boot_raw.get("dtb", {})
    boot_cfg = BootConfig(
        protocol=boot_raw.get("protocol", "unknown"),
        artifact_format=boot_raw.get("artifact_format", "unknown"),
        dtb=DtbConfig(
            mode=dtb_raw.get("mode", "unknown"),
            required=dtb_raw.get("required", False),
            path=dtb_raw.get("path"),
            handoff_register=dtb_raw.get("handoff_register")
        ),
        cmdline=boot_raw.get("cmdline")
    )
    module_region = boot_raw.get("init_module_region")
    if module_region is not None:
        boot_cfg.init_module_region = BootImageRegion(
            name=module_region.get("name", "init_module"),
            origin=int(module_region["origin"]),
            length=int(module_region["length"]),
            alignment=int(module_region["alignment"]),
            next_region=module_region.get("next_region"),
        )

    package_raw = raw.get("package", {})
    transforms_list = []
    for t in package_raw.get("transforms", []):
        transforms_list.append(PackageTransformConfig(
            type=t.get("type"),
            input=t.get("input"),
            output=t.get("output"),
            options=t.get("options", {})
        ))
    package_cfg = PackageConfig(transforms=transforms_list)
    
    # Augment package config with implicit transforms derived from protocol/format
    package_cfg = augment_package_config(package_cfg, raw.get("arch"), boot_cfg, kernel_cfg)

    run_raw = raw.get("run")
    run_cfg = None
    if run_raw:
        run_cfg = RunConfig(
            backend=run_raw.get("backend"),
            machine=run_raw.get("machine"),
            cpu=run_raw.get("cpu"),
            memory=run_raw.get("memory"),
            smp=run_raw.get("smp"),
            required_online_cpus=run_raw.get("required_online_cpus"),
            ap_boot_timeout_ms=run_raw.get("ap_boot_timeout_ms"),
            boot_artifact=run_raw.get("boot_artifact"),
            serial=run_raw.get("serial", []),
            display=run_raw.get("display"),
            nographic=run_raw.get("nographic", False),
            extra_args=run_raw.get("extra_args", []),
            reboot_policy=run_raw.get("reboot_policy", "stop")
        )
        
        # Heuristic: If boot_artifact is missing but we just added a transform, pick the output of that transform
        if not run_cfg.boot_artifact:
            if package_cfg.transforms:
                 run_cfg.boot_artifact = package_cfg.transforms[-1].output

    flash_raw = raw.get("flash")
    flash_cfg = None
    if flash_raw:
        flash_cfg = FlashConfig(
            backend=flash_raw.get("backend"),
            artifact=flash_raw.get("artifact"),
            probe=flash_raw.get("probe"),
            transport=flash_raw.get("transport"),
            verify=flash_raw.get("verify", False),
            reset_after_flash=flash_raw.get("reset_after_flash", False),
            extra_args=flash_raw.get("extra_args", [])
        )
        if not flash_cfg.artifact and package_cfg.transforms:
            flash_cfg.artifact = package_cfg.transforms[-1].output

    debug_raw = raw.get("debug")
    debug_cfg = None
    if debug_raw:
        debug_cfg = DebugConfig(
            backend=debug_raw.get("backend"),
            symbols=debug_raw.get("symbols"),
            gdb_port=debug_raw.get("gdb_port"),
            stop_on_entry=debug_raw.get("stop_on_entry", False),
            extra_args=debug_raw.get("extra_args", [])
        )

    target_out = ResolvedTarget(
        name=raw.get("name", "unknown"),
        kind=raw.get("kind", "unknown"),
        arch=raw.get("arch", "unknown"),
        board=raw.get("board", "unknown"),
        device_profile=raw.get("device_profile", "unknown"),
        personality_profile=raw.get("personality_profile", "unknown"),
        execution_profile=raw.get("execution_profile"),
        userspace=userspace_cfg,
        build=build_cfg,
        kernel=kernel_cfg,
        boot=boot_cfg,
        package=package_cfg,
        run=run_cfg,
        flash=flash_cfg,
        debug=debug_cfg,
        footprint_profile=raw.get("footprint_profile"),
        implementation_maturity=ImplementationMaturityPolicy(
            profile=raw.get("implementation_maturity", {}).get("profile", ""),
            allow=raw.get("implementation_maturity", {}).get("allow", [])
        ),
        source_metadata={"source_kind": "yaml", "source_path": str(resolved_path)}
    )
    target_out.source_metadata["resolved_service_graph"] = resolved_graph
    if pack_answer:
        target_out.source_metadata["pack"] = pack_answer
    return target_out

def resolve_target_input(target: str | None, target_yaml: str | None) -> TargetInput:
    if target_yaml:
        return TargetInput(source_kind="yaml", source_ref=target_yaml)
    elif target:
        return TargetInput(source_kind="legacy", source_ref=target)
    else:
        raise ValueError("Either --target or --target-yaml must be provided.")
