import sys
import os
from pathlib import Path

# Add repo root to sys.path so we can import from tools.*
REPO_ROOT = Path(__file__).resolve().parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build.cli import parse_args
from tools.build.target_resolver import resolve_target_input, resolve_yaml_target
from tools.build.legacy_adapter import resolve_legacy_target
from tools.build.validators import validate_resolved_target
from tools.pack_resolver.target import PackProblem
from tools.pack_resolver.image import ImageProblem

from tools.build.build_executor import make_build_plan, execute_build
from tools.package.packager import make_package_plan, execute_package
from tools.run.runner_qemu import run_qemu
from tools.check_implementation_maturity import check_manifest, load_manifest


def validate_implementation_maturity(target, repo_root):
    """Gate every build plan before the linker can consume placeholder code."""
    preset = target.build.cmake_preset.upper()
    inferred_profile = "HARDENED" if "HARDENED" in preset else "RELEASE" if "RELEASE" in preset else "DEVELOPMENT"
    allowed = set()
    policy = getattr(target, "implementation_maturity", None)
    profile = policy.profile if policy and policy.profile else inferred_profile
    if policy:
        allowed.update(policy.allow)
    manifest_path = repo_root / "interface/contracts/implementation_maturity.json"
    errors = check_manifest(load_manifest(manifest_path), profile, allowed, repo_root)
    if errors:
        details = "\n".join(f"  - {error}" for error in errors)
        raise ValueError(f"implementation maturity gate rejected {target.name} ({profile}):\n{details}")

def load_existing_build_outputs(target, repo_root):
    from tools.build.models import BuildOutputs, ArtifactRecord
    from tools.build.paths import get_output_root
    build_dir = get_output_root(target, repo_root)
    # Mocking for simplicity if we didn't just build it.
    return BuildOutputs(
        target=target,
        build_dir=build_dir,
        artifacts=[ArtifactRecord(kind="kernel_elf", path=build_dir / target.kernel.canonical_elf, producer="manual")]
    )

def load_existing_package_outputs(target, repo_root):
    from tools.build.models import PackageOutputs
    from tools.build.paths import get_manifest_dir
    manifest_dir = get_manifest_dir(target, repo_root)
    return PackageOutputs(target=target, manifest_paths={"run": manifest_dir / "run-manifest.json"})

def main() -> int:
    args = parse_args()

    target_input = resolve_target_input(args.target, getattr(args, "target_yaml", None))

    repo_root = REPO_ROOT

    if target_input.source_kind == "yaml":
        try:
            target = resolve_yaml_target(Path(target_input.source_ref))
        except PackProblem as exc:
            print(f"ERROR: {exc}")
            return 1
    else:
        target = resolve_legacy_target(target_input.source_ref, repo_root)

    # CLI CPU count override
    if getattr(args, "cpus", None) is not None and target.run:
        # Reconstruct RunConfig to allow mutation if frozen
        from dataclasses import replace
        target.run = replace(target.run, smp=args.cpus)

    validate_resolved_target(target, repo_root)

    if args.command in ("configure", "build", "all"):
        try:
            validate_implementation_maturity(target, repo_root)
        except ValueError as exc:
            print(f"ERROR: {exc}")
            return 1

    build_outputs = None
    if args.command in ("configure", "build", "all"):
        build_mode = getattr(args, "mode", None)
        build_plan = make_build_plan(target, repo_root, build_mode=build_mode)
        build_outputs = execute_build(build_plan, repo_root)
    else:
        build_outputs = load_existing_build_outputs(target, repo_root)

    package_outputs = None
    if args.command in ("package", "all", "run", "flash", "debug"):
        package_plan = make_package_plan(target, build_outputs, repo_root)
        package_outputs = execute_package(package_plan, repo_root)
    else:
        package_outputs = load_existing_package_outputs(target, repo_root)

    if args.command in ("run", "all"):
        if not target.run:
            print("Error: Target does not support 'run' action.")
            return 1

        mode_override = "smoke" if getattr(args, "smoke", False) else "interactive" if getattr(args, "interactive", False) else None
        display_override = "gui" if getattr(args, "gui", False) else "headless" if getattr(args, "headless", False) else None

        if target.run.backend == "renode":
            from tools.runners.runner_renode import run_renode
            return run_renode(package_outputs.manifest_paths["run"], mode_override=mode_override, display_override=display_override)

        return run_qemu(package_outputs.manifest_paths["run"], mode_override=mode_override, display_override=display_override)

    if args.command == "flash":
        if not target.flash:
            print("Error: Target does not support 'flash' action.")
            return 1
        from tools.flash.flasher import execute_flash
        return execute_flash(package_outputs.manifest_paths["flash"], dry_run=getattr(args, "dry_run", False))

    if args.command == "debug":
        if not target.debug:
            print("Error: Target does not support 'debug' action.")
            return 1
        print("Debug workflow not fully implemented yet.")
        return 0

    return 0

if __name__ == "__main__":
    try:
        sys.exit(main())
    except ImageProblem as problem:
        sys.exit(f"ERROR: {problem}")
