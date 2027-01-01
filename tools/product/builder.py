"""Product-oriented build orchestration delegating to the canonical tools/build.py pipeline (BH-HWP-001C)."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, Optional

from tools.build.paths import get_manifest_dir, get_output_root
from tools.build.target_resolver import resolve_yaml_target
from tools.pack_resolver.resolver import BLOCKED, REFUSED, RESOLVED
from tools.product.manifest import generate_product_manifest
from tools.product.planner import build_product_plan
from tools.product.target_selector import STATUS_SELECTED


def build_product(
    pack_id_or_path: str | Path,
    board_id: Optional[str] = None,
    explicit_target: Optional[str | Path] = None,
    memory_override: Optional[str] = None,
    mode: str = "development",
    smoke: bool = False,
    interactive: bool = False,
    build_only: bool = False,
    manifest_out: Optional[Path] = None,
    repo_root: Optional[Path] = None,
) -> tuple[int, Dict[str, Any]]:
    """Plan, build, package, optionally smoke-test, and emit product-manifest.json."""
    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()

    plan = build_product_plan(
        pack_id_or_path=pack_id_or_path,
        board_id=board_id,
        explicit_target=explicit_target,
        memory_override=memory_override,
        repo_root=root,
    )

    compat_result = plan["compatibility"]["result"]
    if compat_result == REFUSED:
        return 1, {
            "status": REFUSED,
            "plan": plan,
            "manifest_path": None,
            "reasons": plan["compatibility"]["refused_because"],
        }
    if compat_result == BLOCKED:
        return 3, {
            "status": BLOCKED,
            "plan": plan,
            "manifest_path": None,
            "reasons": plan["compatibility"]["blocked_because"],
        }

    tsel = plan["target_selection"]
    if tsel["status"] != STATUS_SELECTED or not tsel["selected_target"]:
        return 1, {
            "status": tsel["status"],
            "plan": plan,
            "manifest_path": None,
            "reasons": tsel["reasons"],
        }

    selected_target = tsel["selected_target"]
    action = "all" if (smoke or interactive) and not build_only else "build"

    cmd = [
        sys.executable,
        str(root / "tools" / "build.py"),
        action,
        "--target-yaml",
        selected_target,
        "--mode",
        mode,
    ]
    if smoke and action == "all":
        cmd.append("--smoke")
    if interactive and action == "all":
        cmd.append("--interactive")

    proc = subprocess.run(cmd, cwd=root)
    if proc.returncode != 0:
        return proc.returncode, {
            "status": "BUILD_OR_RUN_FAILED",
            "plan": plan,
            "manifest_path": None,
            "reasons": [f"tools/build.py {action} failed with exit code {proc.returncode}"],
        }

    # If build-only or build (without packaging), also run package so product-manifest has packaged artifacts & pack-report
    if action == "build":
        pkg_cmd = [
            sys.executable,
            str(root / "tools" / "build.py"),
            "package",
            "--target-yaml",
            selected_target,
        ]
        pkg_proc = subprocess.run(pkg_cmd, cwd=root)
        if pkg_proc.returncode != 0:
            return pkg_proc.returncode, {
                "status": "PACKAGE_FAILED",
                "plan": plan,
                "manifest_path": None,
                "reasons": [f"tools/build.py package failed with exit code {pkg_proc.returncode}"],
            }

    resolved_target = resolve_yaml_target((root / selected_target).resolve())
    build_dir = get_output_root(resolved_target, root)
    manifest_dir = get_manifest_dir(resolved_target, root)

    manifest_path = generate_product_manifest(
        plan=plan,
        build_dir=build_dir,
        manifest_dir=manifest_dir,
        build_mode=mode,
        repo_root=root,
        smoke_executed=(action == "all" and smoke),
        smoke_passed=(action == "all" and smoke and proc.returncode == 0),
        output_path=manifest_out,
    )

    return 0, {
        "status": RESOLVED,
        "plan": plan,
        "manifest_path": str(manifest_path),
        "reasons": [],
    }
