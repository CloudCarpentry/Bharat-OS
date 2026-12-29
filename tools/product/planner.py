"""Deterministic, non-destructive product planning for Bharat-OS (BH-HWP-001C)."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Any, Dict, Optional

from tools.board.catalogue import BoardCatalogue, load_board_catalogue
from tools.pack_resolver.compat import find_pack_path, validate_pack_for_board
from tools.pack_resolver.registry import Registry, load_registry
from tools.pack_resolver.resolver import REFUSED, RESOLVED, load_pack
from tools.product.target_selector import (
    STATUS_SELECTED,
    STATUS_UNSUPPORTED,
    select_target_for_product,
)


def _checksum(value: Any) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def build_product_plan(
    pack_id_or_path: str | Path,
    board_id: Optional[str] = None,
    explicit_target: Optional[str | Path] = None,
    memory_override: Optional[str] = None,
    repo_root: Optional[Path] = None,
    registry: Optional[Registry] = None,
    catalogue: Optional[BoardCatalogue] = None,
) -> Dict[str, Any]:
    """Resolve a deterministic, non-destructive product build plan."""
    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()
    reg = registry or load_registry(root)
    cat = catalogue or load_board_catalogue(root)

    compat = validate_pack_for_board(
        pack_id_or_path=pack_id_or_path,
        board_id=board_id,
        repo_root=root,
        memory_override=memory_override,
        registry=reg,
        catalogue=cat,
    )

    pack_path = find_pack_path(pack_id_or_path, root)
    raw_pack = load_pack(pack_path)
    if not isinstance(raw_pack, dict):
        raw_pack = {}

    resolved_board_id = compat.get("board")
    board_entry = cat.get(resolved_board_id) if resolved_board_id else None
    resolution = compat.get("resolution", {})

    # Target selection runs only when board+pack compatibility is not REFUSED
    # (or if explicit_target is provided we still report why it can/cannot be used).
    if board_entry is not None and compat["result"] != REFUSED:
        target_selection = select_target_for_product(
            compat_report=compat,
            board_available_cpus=board_entry.available_cpus,
            board_ram_kib=board_entry.ram_kib,
            repo_root=root,
            explicit_target=explicit_target,
        )
    else:
        target_selection = {
            "status": STATUS_UNSUPPORTED,
            "selected_target": None,
            "target_name": None,
            "candidates": [],
            "reasons": list(compat.get("refused_because", [])) or [
                "product configuration is refused by compatibility checks"
            ],
            "boot_protocol": None,
            "packaging_formats": [],
            "transforms": [],
            "run_backend": None,
            "target_smp": None,
            "target_memory": None,
        }

    included_components = resolution.get("included_components", {})
    component_maturity = {
        comp_id: {
            "section": info.get("section"),
            "maturity": info.get("maturity", "REAL"),
            "shown_by": info.get("shown_by", []),
            "because": info.get("because", []),
        }
        for comp_id, info in sorted(included_components.items())
    }

    pack_kf = raw_pack.get("kernel_facilities", {})
    pack_drv = raw_pack.get("drivers", {})
    pack_svc = raw_pack.get("services", {})
    pack_apps = raw_pack.get("applications", {})
    resolved_services = resolution.get("build", {}).get("services", [])

    req_cpus = int(raw_pack.get("target", {}).get("cpus", 1) or 1)
    cpu_constraints = {
        "requested_cpus": req_cpus,
        "board_available_cpus": board_entry.available_cpus if board_entry else None,
        "target_smp": target_selection.get("target_smp"),
    }

    memory_budget = {
        "pack_policy": raw_pack.get("resource_policy", {}),
        "least_use": resolution.get("resource_budgets", {}).get("least_use", {}),
        "board_ram_kib": board_entry.ram_kib if board_entry else None,
        "board_flash_kib": board_entry.flash_kib if board_entry else None,
        "target_run_memory": target_selection.get("target_memory"),
    }

    boot_protocol = target_selection.get("boot_protocol") or (
        board_entry.boot_protocols[0] if board_entry and board_entry.boot_protocols else None
    )
    packaging_formats = target_selection.get("packaging_formats") or (
        list(board_entry.supported_image_formats) if board_entry else []
    )

    plan_ready = (
        compat["result"] == RESOLVED
        and target_selection["status"] == STATUS_SELECTED
    )

    plan: Dict[str, Any] = {
        "schema_version": 1,
        "product": {
            "name": compat.get("product"),
            "pack": compat.get("pack"),
            "pack_path": pack_path.relative_to(root).as_posix() if pack_path.is_relative_to(root) else str(pack_path),
        },
        "board": {
            "board_id": resolved_board_id,
            "requested": compat.get("board_requested"),
            "display_name": board_entry.display_name if board_entry else None,
            "qualification_status": compat.get("board_qualification_status"),
            "simulated": board_entry.simulated if board_entry else None,
        },
        "architecture": compat.get("architecture"),
        "memory_model": compat.get("memory_model"),
        "execution_profile": compat.get("execution_profile"),
        "personality": compat.get("personality"),
        "runtime_model": compat.get("runtime_model"),
        "display": raw_pack.get("profiles", {}).get("display"),
        "cpu_constraints": cpu_constraints,
        "memory_budget": memory_budget,
        "kernel_facilities": {
            "required": list(pack_kf.get("required", [])),
            "optional": list(pack_kf.get("optional", [])),
            "excluded": list(pack_kf.get("excluded", [])),
        },
        "drivers": {
            "required": list(pack_drv.get("required", [])),
            "optional": list(pack_drv.get("optional", [])),
            "excluded": list(pack_drv.get("excluded", [])),
        },
        "services": {
            "required": list(pack_svc.get("required", [])),
            "optional": list(pack_svc.get("optional", [])),
            "excluded": list(pack_svc.get("excluded", [])),
            "applications_required": list(pack_apps.get("required", [])),
            "resolved_services": resolved_services,
        },
        "capability_grants": resolution.get("capability_grants", {}),
        "component_maturity": component_maturity,
        "excluded_components": resolution.get("excluded_components", []),
        "target_selection": target_selection,
        "boot_protocol": boot_protocol,
        "packaging_format": packaging_formats,
        "validation": {
            "require": list(raw_pack.get("validation", {}).get("require", [])),
            "acceptance": raw_pack.get("validation", {}).get("acceptance", {}),
        },
        "compatibility": {
            "result": compat["result"],
            "production_ready": compat["production_ready"],
            "refused_because": compat["refused_because"],
            "blocked_because": compat["blocked_because"],
            "problems": compat["problems"],
            "compatibility_checks": compat["compatibility_checks"],
            "result_sha256": compat["result_sha256"],
        },
        "plan_ready": plan_ready,
    }
    plan["plan_sha256"] = _checksum(plan)
    return plan
