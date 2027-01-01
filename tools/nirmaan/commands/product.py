"""Nirmaan CLI command: `nirmaan product {plan,build,verify}` (BH-HWP-001C / BH-DEL-002)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from tools.pack_resolver.registry import BrokenList
from tools.product.builder import build_product
from tools.product.manifest import verify_product_manifest
from tools.product.planner import build_product_plan

REPO_ROOT = Path(__file__).resolve().parents[3]


def _print_plan_text(plan: dict) -> None:
    prod = plan["product"]
    board = plan["board"]
    tsel = plan["target_selection"]
    compat = plan["compatibility"]

    print(f"Product:            {prod['pack']} ({prod['name']})")
    print(f"Board:              {board['board_id']} ({board['qualification_status']})")
    print(f"Architecture:       {plan['architecture']}")
    print(f"Memory Model:       {plan['memory_model']}")
    print(f"Execution Profile:  {plan['execution_profile']}")
    print(f"Personality:        {plan['personality']}")
    print(f"Runtime Model:      {plan['runtime_model']}")
    print(f"CPU Constraints:    pack={plan['cpu_constraints']['requested_cpus']}, "
          f"board_max={plan['cpu_constraints']['board_available_cpus']}, "
          f"target_smp={plan['cpu_constraints']['target_smp']}")
    print(f"Memory Budget:      {json.dumps(plan['memory_budget']['pack_policy'], sort_keys=True)}")
    print(f"Kernel Facilities:  required={', '.join(plan['kernel_facilities']['required']) or 'none'}")
    print(f"                    excluded={', '.join(plan['kernel_facilities']['excluded']) or 'none'}")
    print(f"Drivers:            required={', '.join(plan['drivers']['required']) or 'none'}")
    print(f"Services:           required={', '.join(plan['services']['required']) or 'none'}")
    if plan["services"]["resolved_services"]:
        print(f"Resolved Services:  {', '.join(plan['services']['resolved_services'])}")
    print(f"Capability Grants:  {json.dumps(plan['capability_grants'], sort_keys=True)}")
    print(f"Target Selection:   {tsel['status']} -> {tsel['selected_target'] or 'none'}")
    print(f"Boot Protocol:      {plan['boot_protocol'] or 'unspecified'}")
    print(f"Packaging Format:   {', '.join(plan['packaging_format']) or 'none'}")
    print(f"Validation Checks:  {', '.join(plan['validation']['require']) or 'none'}")
    print(f"Compatibility:      {compat['result']} (plan_ready={plan['plan_ready']})")
    if compat["refused_because"]:
        print("Refused because:")
        for reason in compat["refused_because"]:
            print(f"  - {reason}")
    if compat["blocked_because"]:
        print("Blocked because:")
        for reason in compat["blocked_because"]:
            print(f"  - {reason}")
    if tsel["reasons"]:
        print("Target selection notes:")
        for reason in tsel["reasons"]:
            print(f"  - {reason}")


def _cmd_plan(args) -> int:
    plan = build_product_plan(
        pack_id_or_path=args.pack,
        board_id=args.board,
        explicit_target=args.target,
        memory_override=args.memory,
        repo_root=REPO_ROOT,
    )
    if args.format == "json":
        print(json.dumps(plan, indent=2, sort_keys=True))
    else:
        _print_plan_text(plan)

    if plan["compatibility"]["result"] == "REFUSED":
        return 1
    if plan["compatibility"]["result"] == "BLOCKED":
        return 3
    if not plan["plan_ready"]:
        return 1
    return 0


def _cmd_build(args) -> int:
    manifest_out = Path(args.manifest_out).resolve() if args.manifest_out else None
    code, result = build_product(
        pack_id_or_path=args.pack,
        board_id=args.board,
        explicit_target=args.target,
        memory_override=args.memory,
        mode=args.mode,
        smoke=args.smoke,
        interactive=args.interactive,
        build_only=args.build_only,
        manifest_out=manifest_out,
        repo_root=REPO_ROOT,
    )
    if args.format == "json":
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        if code == 0:
            print(f"[Product] Build succeeded: {result['manifest_path']}")
        else:
            print(f"[Product] Build stopped ({result['status']}):", file=sys.stderr)
            for r in result.get("reasons", []):
                print(f"  - {r}", file=sys.stderr)
    return code


def _cmd_verify(args) -> int:
    report = verify_product_manifest(
        manifest_path=Path(args.manifest).resolve(),
        repo_root=REPO_ROOT,
        require_emulator=args.require_emulator,
    )
    if args.format == "json":
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        print(f"Manifest:               {report['manifest_path']}")
        print(f"Artifact Verification:  {report['artifact_verification']}")
        print(f"Emulator Qualification: {report['emulator_qualification']}")
        print(f"Hardware Qualification: {report['hardware_qualification']}")
        for chk in report["checks"]:
            tag = "[PASS]" if chk["status"] == "PASS" else "[FAIL]"
            print(f"  {tag} {chk['name']}: {chk['detail']}")
    return 0 if report["passed"] else 1


def run(args) -> int:
    parser = argparse.ArgumentParser(
        prog="nirmaan product",
        description="Plan, build, and verify Bharat-OS products.",
    )
    sub = parser.add_subparsers(dest="subcommand", required=True)

    p_plan = sub.add_parser("plan", help="Resolve a deterministic, non-destructive product build plan")
    p_plan.add_argument("--pack", required=True, help="Pack ID (e.g. industrial/monitor) or YAML path")
    p_plan.add_argument("--board", help="Target board ID or alias from the unified board catalogue")
    p_plan.add_argument("--target", help="Explicit target YAML path to validate/use")
    p_plan.add_argument("--memory", choices=["MMU_FULL", "MMU_LITE", "MPU_ONLY", "PMP_ONLY"], help="Override memory model")
    p_plan.add_argument("--format", choices=["text", "json"], default="text")

    p_build = sub.add_parser("build", help="Build, package, and emit product-manifest.json for a product")
    p_build.add_argument("--pack", required=True, help="Pack ID (e.g. industrial/monitor) or YAML path")
    p_build.add_argument("--board", help="Target board ID or alias from the unified board catalogue")
    p_build.add_argument("--target", help="Explicit target YAML path (required if multiple targets match)")
    p_build.add_argument("--memory", choices=["MMU_FULL", "MMU_LITE", "MPU_ONLY", "PMP_ONLY"], help="Override memory model")
    p_build.add_argument("--mode", choices=["development", "demo", "release"], default="development", help="Build mode")
    p_build.add_argument("--smoke", action="store_true", help="Run QEMU/Renode smoke test after building")
    p_build.add_argument("--interactive", action="store_true", help="Launch interactive emulator session")
    p_build.add_argument("--build-only", action="store_true", help="Build and package without running emulator")
    p_build.add_argument("--manifest-out", help="Optional custom output path for product-manifest.json")
    p_build.add_argument("--format", choices=["text", "json"], default="text")

    p_verify = sub.add_parser("verify", help="Verify built artifacts against a product-manifest.json")
    p_verify.add_argument("--manifest", required=True, help="Path to product-manifest.json")
    p_verify.add_argument("--require-emulator", action="store_true", help="Also require emulator qualification == PASS")
    p_verify.add_argument("--format", choices=["text", "json"], default="text")

    parsed = parser.parse_args(args)
    try:
        if parsed.subcommand == "plan":
            return _cmd_plan(parsed)
        if parsed.subcommand == "build":
            return _cmd_build(parsed)
        return _cmd_verify(parsed)
    except (FileNotFoundError, BrokenList, OSError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
