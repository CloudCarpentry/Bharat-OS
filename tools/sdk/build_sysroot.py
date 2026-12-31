#!/usr/bin/env python3
"""Validate an existing CMake preset and build or plan an SDK sysroot.

Dry-run mode only reads CMakePresets.json and resolves a deterministic plan.
It does not run CMake, compile, install or write any file.
"""

from __future__ import annotations

import argparse
import copy
import json
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, Optional

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.sdk.sdk_checks import (  # noqa: E402
    SdkToolError,
    resolve_sysroot_plan,
    write_sysroot_manifest,
)


def make_plan(args: argparse.Namespace) -> Dict[str, Any]:
    root = Path(args.repo_root).resolve() if getattr(args, "repo_root", None) else REPO_ROOT
    presets_file = Path(args.presets_file) if getattr(args, "presets_file", None) else None
    return resolve_sysroot_plan(
        arch=args.arch,
        profile=args.profile,
        preset=args.preset,
        build_type=args.build_type,
        backend=args.backend,
        out_dir=args.out_dir,
        repo_root=root,
        presets_file=presets_file,
        sdk_project=bool(getattr(args, "sdk_project", False)),
        memory_model=getattr(args, "memory_model", None),
        toolchain_file=getattr(args, "toolchain_file", None),
    )


def execute_plan(plan: Dict[str, Any], repo_root: Optional[Path] = None) -> Dict[str, Any]:
    """Execute a resolved plan. Only this path runs CMake and writes files."""
    root = (repo_root or REPO_ROOT).resolve()
    out_text = plan["output_dir"]
    out_path = Path(out_text)
    if not out_path.is_absolute():
        out_path = root / out_path
    commands = plan["commands"]
    subprocess.run(commands["configure"], cwd=root, check=True)
    subprocess.run(commands["build"], cwd=root, check=True)
    subprocess.run(commands["install"], cwd=root, check=True)
    write_sysroot_manifest(out_path, plan, root)
    result = copy.deepcopy(plan)
    result.update(
        {
            "mode": "build",
            "status": "INSTALLED",
            "executed": True,
            "build_status": "BUILT",
            "install_status": "INSTALLED",
            "manifest_written": True,
            "notes": [
                "Configure, build and install commands completed.",
                "Manifest records only observed installed files and available provenance.",
            ],
        }
    )
    return result


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Bharat-OS SDK Sysroot Builder")
    parser.add_argument("--arch", help="Target architecture (x86_64, arm64, riscv64, arm32, riscv32)")
    parser.add_argument("--profile", help="Target device profile from existing CMake presets")
    parser.add_argument("--preset", help="Explicit existing configure preset name")
    parser.add_argument("--backend", help="SDK backend (HOST or NATIVE)")
    parser.add_argument("--build-type", default=None, help="CMake build type (Debug/Release/RelWithDebInfo/MinSizeRel)")
    parser.add_argument("--out-dir", required=True, help="Safe output directory for the sysroot")
    parser.add_argument("--dry-run", action="store_true", help="Print the deterministic plan without executing or writing")
    parser.add_argument("--sdk-project", action="store_true", help="Plan/build the standalone interface/sdk project instead of the root preset build")
    parser.add_argument("--memory-model", default=None, help="NATIVE memory model (MMU_FULL, MMU_LITE, MPU_ONLY)")
    parser.add_argument("--toolchain-file", default=None, help="Toolchain file override (for example delivery/cmake/toolchains/x86_64-gcc.cmake)")
    parser.add_argument("--repo-root", default=None, help="Repository root containing CMakePresets.json")
    parser.add_argument("--presets-file", default=None, help="Alternative CMakePresets.json for the plan")
    return parser


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        plan = make_plan(args)
        if args.dry_run:
            print(json.dumps(plan, indent=2, sort_keys=True))
            return 0
        root = Path(args.repo_root).resolve() if args.repo_root else REPO_ROOT
        out_path = Path(plan["output_dir"])
        if not out_path.is_absolute():
            out_path = root / out_path
        result = plan
        for step, label in (("configure", "Configuring sysroot build..."),
                            ("build", "Building sysroot components..."),
                            ("install", "Installing to sysroot...")):
            print(label)
            print(" ".join(plan["commands"][step]))
            # The manifest is written by execute_plan after all commands succeed.
            subprocess.run(plan["commands"][step], cwd=root, check=True)
            if step == "install":
                write_sysroot_manifest(out_path, plan, root)
                result = copy.deepcopy(plan)
                result.update({
                    "mode": "build", "status": "INSTALLED", "executed": True,
                    "build_status": "BUILT", "install_status": "INSTALLED",
                    "manifest_written": True,
                    "notes": [
                        "Configure, build and install commands completed.",
                        "Manifest records only observed installed files and available provenance.",
                    ],
                })
        print(f"SDK sysroot installed at {result['output_dir']}")
        return 0
    except SdkToolError as exc:
        print(f"Error [{exc.code}]: {exc.message}", file=sys.stderr)
        return 2
    except subprocess.CalledProcessError as exc:
        print(f"Error: command failed with exit code {exc.returncode}: {' '.join(exc.cmd)}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
