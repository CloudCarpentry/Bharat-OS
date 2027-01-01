"""Deterministic target YAML selection for Bharat-OS products (BH-HWP-001C)."""

from __future__ import annotations

from pathlib import Path
from typing import Any, Dict, List, Optional

import yaml

from tools.board.catalogue import CANONICAL_BOARD_ALIASES
from tools.pack_resolver import facts

TARGETS_ROOT = Path("delivery/targets")
TARGET_SUBDIRS = ("qemu", "renode", "hardware", "cloud")

STATUS_SELECTED = "SELECTED"
STATUS_MISSING = "MISSING_TARGET"
STATUS_AMBIGUOUS = "AMBIGUOUS_TARGET"
STATUS_MISMATCH = "TARGET_MISMATCH"
STATUS_UNSUPPORTED = "UNSUPPORTED_PRODUCT"


def _memory_kib(text: Any) -> Optional[int]:
    if text is None:
        return None
    raw = str(text).strip()
    if not raw:
        return None
    units = {"K": 1, "M": 1024, "G": 1024 * 1024}
    suffix = raw[-1].upper()
    if suffix in units and raw[:-1].isdigit():
        return int(raw[:-1]) * units[suffix]
    if raw.isdigit():
        return int(raw) // 1024
    return None


def discover_target_yamls(repo_root: Path) -> List[tuple[str, Dict[str, Any]]]:
    """Discover all target YAML definitions under delivery/targets/."""
    discovered: List[tuple[str, Dict[str, Any]]] = []
    targets_dir = repo_root / TARGETS_ROOT
    if not targets_dir.is_dir():
        return discovered

    for subdir in TARGET_SUBDIRS:
        sub_path = targets_dir / subdir
        if not sub_path.is_dir():
            continue
        for tfile in sorted(sub_path.glob("*.yaml")):
            try:
                raw = yaml.safe_load(tfile.read_text(encoding="utf-8"))
            except Exception:
                continue
            if not isinstance(raw, dict) or "name" not in raw or "arch" not in raw or "board" not in raw:
                continue
            discovered.append((tfile.relative_to(repo_root).as_posix(), raw))
    return discovered


def _canonical_board(raw_board: str) -> str:
    return CANONICAL_BOARD_ALIASES.get(raw_board, raw_board)


def _packaging_formats(raw_target: Dict[str, Any]) -> List[str]:
    formats: List[str] = []
    art_fmt = raw_target.get("boot", {}).get("artifact_format")
    if art_fmt:
        formats.append(str(art_fmt))
    for tr in raw_target.get("package", {}).get("transforms", []):
        if isinstance(tr, dict) and tr.get("output"):
            ext = Path(str(tr["output"])).suffix.lstrip(".")
            if ext and ext not in formats:
                formats.append(ext)
    if not formats:
        formats.append("elf")
    return formats


def _evaluate_target_match(
    rel_path: str,
    raw_target: Dict[str, Any],
    pack_id: str,
    board_id: str,
    arch: str,
    memory_model: str,
    execution_profile: str,
    personality: str,
    runtime_model: str,
    pack_cpus: int,
    board_available_cpus: int,
    pack_ram_kib: Optional[int],
    board_ram_kib: Optional[int],
) -> List[str]:
    """Return list of mismatch reasons (empty list means exact compatible match)."""
    reasons: List[str] = []

    target_pack = raw_target.get("pack")
    if not target_pack:
        reasons.append(f"{rel_path}: target does not declare a 'pack' binding")
    elif str(target_pack) != pack_id:
        reasons.append(f"{rel_path}: target binds pack '{target_pack}', not '{pack_id}'")

    target_board = _canonical_board(str(raw_target.get("board", "")))
    if target_board != board_id:
        reasons.append(f"{rel_path}: target board '{target_board}' does not match '{board_id}'")

    target_arch = str(raw_target.get("arch", ""))
    if target_arch != arch:
        reasons.append(f"{rel_path}: target arch '{target_arch}' does not match '{arch}'")

    try:
        target_mem = facts.target_memory_model(raw_target)
    except ValueError as exc:
        reasons.append(f"{rel_path}: invalid memory profile ({exc})")
        target_mem = ""
    if target_mem and target_mem != memory_model:
        reasons.append(f"{rel_path}: target memory model '{target_mem}' does not match '{memory_model}'")

    target_exec = str(raw_target.get("execution_profile", "")).upper()
    if target_exec != str(execution_profile).upper():
        reasons.append(f"{rel_path}: target execution_profile '{target_exec}' does not match '{execution_profile}'")

    target_pers = str(raw_target.get("personality_profile", "")).upper()
    if target_pers != str(personality).upper():
        reasons.append(f"{rel_path}: target personality_profile '{target_pers}' does not match '{personality}'")

    target_rt = str(raw_target.get("userspace", {}).get("runtime_model", "full"))
    if target_rt != runtime_model:
        reasons.append(f"{rel_path}: target runtime_model '{target_rt}' does not match '{runtime_model}'")

    target_smp = int(raw_target.get("run", {}).get("smp", 1) or 1)
    if target_smp > pack_cpus:
        reasons.append(f"{rel_path}: target smp {target_smp} exceeds pack cpus {pack_cpus}")
    if target_smp > board_available_cpus:
        reasons.append(f"{rel_path}: target smp {target_smp} exceeds board available_cpus {board_available_cpus}")

    target_ram_kib = _memory_kib(raw_target.get("run", {}).get("memory"))
    if target_ram_kib is not None:
        if pack_ram_kib is not None and target_ram_kib > pack_ram_kib:
            reasons.append(f"{rel_path}: target run.memory ({target_ram_kib} KiB) exceeds pack budget ({pack_ram_kib} KiB)")
        if board_ram_kib is not None and target_ram_kib > board_ram_kib:
            reasons.append(f"{rel_path}: target run.memory ({target_ram_kib} KiB) exceeds board RAM ({board_ram_kib} KiB)")

    return reasons


def select_target_for_product(
    compat_report: Dict[str, Any],
    board_available_cpus: int,
    board_ram_kib: Optional[int],
    repo_root: Path,
    explicit_target: Optional[str | Path] = None,
) -> Dict[str, Any]:
    """Select and validate a real existing target YAML for a validated product+board."""
    pack_id = compat_report["pack"]
    board_id = compat_report["board"]
    arch = compat_report["architecture"]
    memory_model = compat_report["memory_model"]
    execution_profile = compat_report["execution_profile"]
    personality = compat_report["personality"]
    runtime_model = compat_report["runtime_model"]

    resolution = compat_report.get("resolution", {})
    pack_cpus = int(resolution.get("target", {}).get("cpus", 1) or 1)
    pack_ram_kib = resolution.get("resource_budgets", {}).get("allowed", {}).get("ram_kib")

    if explicit_target is not None:
        cand_path = Path(explicit_target)
        if not cand_path.is_absolute():
            cand_path = (repo_root / cand_path).resolve()
        else:
            cand_path = cand_path.resolve()
        if not cand_path.is_file():
            return {
                "status": STATUS_MISSING,
                "selected_target": None,
                "target_name": None,
                "candidates": [],
                "reasons": [f"explicit target YAML not found: {explicit_target}"],
                "boot_protocol": None,
                "packaging_formats": [],
                "transforms": [],
                "run_backend": None,
                "target_smp": None,
                "target_memory": None,
            }
        try:
            rel_path = cand_path.relative_to(repo_root.resolve()).as_posix()
        except ValueError:
            rel_path = str(cand_path)
        raw_target = yaml.safe_load(cand_path.read_text(encoding="utf-8"))
        if not isinstance(raw_target, dict):
            return {
                "status": STATUS_MISMATCH,
                "selected_target": None,
                "target_name": None,
                "candidates": [rel_path],
                "reasons": [f"{rel_path}: invalid YAML target structure"],
                "boot_protocol": None,
                "packaging_formats": [],
                "transforms": [],
                "run_backend": None,
                "target_smp": None,
                "target_memory": None,
            }
        reasons = _evaluate_target_match(
            rel_path=rel_path,
            raw_target=raw_target,
            pack_id=pack_id,
            board_id=board_id,
            arch=arch,
            memory_model=memory_model,
            execution_profile=execution_profile,
            personality=personality,
            runtime_model=runtime_model,
            pack_cpus=pack_cpus,
            board_available_cpus=board_available_cpus,
            pack_ram_kib=pack_ram_kib,
            board_ram_kib=board_ram_kib,
        )
        if reasons:
            return {
                "status": STATUS_MISMATCH,
                "selected_target": None,
                "target_name": raw_target.get("name"),
                "candidates": [rel_path],
                "reasons": reasons,
                "boot_protocol": raw_target.get("boot", {}).get("protocol"),
                "packaging_formats": _packaging_formats(raw_target),
                "transforms": [t.get("type") for t in raw_target.get("package", {}).get("transforms", []) if isinstance(t, dict)],
                "run_backend": raw_target.get("run", {}).get("backend"),
                "target_smp": int(raw_target.get("run", {}).get("smp", 1) or 1),
                "target_memory": raw_target.get("run", {}).get("memory"),
            }
        return {
            "status": STATUS_SELECTED,
            "selected_target": rel_path,
            "target_name": raw_target.get("name"),
            "candidates": [rel_path],
            "reasons": [],
            "boot_protocol": raw_target.get("boot", {}).get("protocol"),
            "packaging_formats": _packaging_formats(raw_target),
            "transforms": [t.get("type") for t in raw_target.get("package", {}).get("transforms", []) if isinstance(t, dict)],
            "run_backend": raw_target.get("run", {}).get("backend"),
            "target_smp": int(raw_target.get("run", {}).get("smp", 1) or 1),
            "target_memory": raw_target.get("run", {}).get("memory"),
        }

    # Auto-discovery mode: find all exact pack-backed matches
    discovered = discover_target_yamls(repo_root)
    matches: List[tuple[str, Dict[str, Any]]] = []
    near_misses: List[str] = []

    for rel_path, raw_target in discovered:
        reasons = _evaluate_target_match(
            rel_path=rel_path,
            raw_target=raw_target,
            pack_id=pack_id,
            board_id=board_id,
            arch=arch,
            memory_model=memory_model,
            execution_profile=execution_profile,
            personality=personality,
            runtime_model=runtime_model,
            pack_cpus=pack_cpus,
            board_available_cpus=board_available_cpus,
            pack_ram_kib=pack_ram_kib,
            board_ram_kib=board_ram_kib,
        )
        if not reasons:
            matches.append((rel_path, raw_target))
        elif raw_target.get("pack") == pack_id:
            near_misses.extend(reasons)

    if len(matches) == 1:
        rel_path, raw_target = matches[0]
        return {
            "status": STATUS_SELECTED,
            "selected_target": rel_path,
            "target_name": raw_target.get("name"),
            "candidates": [rel_path],
            "reasons": [],
            "boot_protocol": raw_target.get("boot", {}).get("protocol"),
            "packaging_formats": _packaging_formats(raw_target),
            "transforms": [t.get("type") for t in raw_target.get("package", {}).get("transforms", []) if isinstance(t, dict)],
            "run_backend": raw_target.get("run", {}).get("backend"),
            "target_smp": int(raw_target.get("run", {}).get("smp", 1) or 1),
            "target_memory": raw_target.get("run", {}).get("memory"),
        }

    if len(matches) > 1:
        cand_paths = [rel for rel, _ in matches]
        return {
            "status": STATUS_AMBIGUOUS,
            "selected_target": None,
            "target_name": None,
            "candidates": cand_paths,
            "reasons": [
                f"multiple target YAMLs match pack '{pack_id}' on board '{board_id}': {', '.join(cand_paths)}; pass --target to select one"
            ],
            "boot_protocol": None,
            "packaging_formats": [],
            "transforms": [],
            "run_backend": None,
            "target_smp": None,
            "target_memory": None,
        }

    return {
        "status": STATUS_MISSING,
        "selected_target": None,
        "target_name": None,
        "candidates": [],
        "reasons": near_misses or [
            f"no qualified target YAML found under delivery/targets/ for pack '{pack_id}' on board '{board_id}' ({arch}, {memory_model})"
        ],
        "boot_protocol": None,
        "packaging_formats": [],
        "transforms": [],
        "run_backend": None,
        "target_smp": None,
        "target_memory": None,
    }
