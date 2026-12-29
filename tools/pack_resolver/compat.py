"""Board-pack compatibility checker built directly over tools.pack_resolver (BH-DEL-001).

Evaluates architecture, memory protection model, CPU count, RAM budgets,
hardware capabilities, component maturity, runtime boot evidence, and explicit
exclusions by combining the Unified Board Catalogue with the canonical
tools.pack_resolver.resolver.resolve_pack() engine.
"""

from __future__ import annotations

import copy
import hashlib
import json
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

from tools.board.catalogue import BoardCatalogue, BoardEntry, load_board_catalogue
from tools.pack_resolver.registry import Registry, load_registry
from tools.pack_resolver.resolver import (
    BLOCKED,
    NO_EVIDENCE,
    NOT_FINISHED,
    PACKS,
    PROBLEM_KINDS,
    REFUSED,
    RESOLVED,
    UNSUPPORTED,
    WRONG_PACK,
    load_pack,
    pack_files,
    resolve_pack,
)


def _checksum(value: Any) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def find_pack_path(pack_id_or_path: str | Path, repo_root: Path) -> Path:
    """Resolve a pack ID (e.g. 'industrial/monitor') or YAML path to a file."""
    candidate = Path(pack_id_or_path)
    if candidate.is_file():
        return candidate
    rel_under_root = repo_root / candidate
    if rel_under_root.is_file():
        return rel_under_root
    pack_id = str(pack_id_or_path).strip().removesuffix(".yaml")
    by_id = repo_root / PACKS / f"{pack_id}.yaml"
    if by_id.is_file():
        return by_id
    raise FileNotFoundError(
        f"Product pack '{pack_id_or_path}' not found (checked {candidate} and {by_id})"
    )


def pack_id_from_path(path: Path, repo_root: Path) -> Optional[str]:
    try:
        return path.resolve().relative_to((repo_root / PACKS).resolve()).with_suffix("").as_posix()
    except ValueError:
        return None


def _registry_with_board(registry: Registry, board_entry: BoardEntry) -> Registry:
    """Return a Registry whose boards dict includes board_entry when missing from components.yaml."""
    if board_entry.board_id in registry.boards:
        return registry
    # Shallow copy with extra board entry so resolve_pack evaluates all components against it
    updated_boards = dict(registry.boards)
    updated_boards[board_entry.board_id] = {
        "architectures": list(board_entry.architectures),
        "simulated": board_entry.simulated,
        "hardware": list(board_entry.hardware_capabilities),
    }
    return Registry(
        parts=registry.parts,
        architectures=registry.architectures,
        boards=updated_boards,
        boot_tests=registry.boot_tests,
        capability_kinds=registry.capability_kinds,
        inputs=registry.inputs,
    )


def _evaluate_board_constraints(
    pack: Dict[str, Any],
    board: BoardEntry,
    effective_arch: str,
    effective_memory: str,
) -> Tuple[Dict[str, Dict[str, Any]], List[str]]:
    """Evaluate board-specific physical/architectural constraints before/with pack resolution."""
    checks: Dict[str, Dict[str, Any]] = {}
    refusals: List[str] = []

    # 1. Architecture compatibility
    if effective_arch in board.architectures:
        checks["architecture"] = {
            "status": "PASS",
            "detail": f"board {board.board_id} supports {effective_arch}",
        }
    else:
        reason = (
            f"board {board.board_id} supports {', '.join(board.architectures)}, "
            f"not {effective_arch}"
        )
        checks["architecture"] = {"status": "FAIL", "detail": reason}
        refusals.append(reason)

    # 2. Memory protection model compatibility
    if effective_memory in board.supported_memory_models:
        checks["memory_model"] = {
            "status": "PASS",
            "detail": f"board {board.board_id} supports {effective_memory}",
        }
    else:
        reason = (
            f"board {board.board_id} supports {', '.join(board.supported_memory_models) or 'none'}, "
            f"not {effective_memory}"
        )
        checks["memory_model"] = {"status": "FAIL", "detail": reason}
        refusals.append(reason)

    # 3. CPU count compatibility
    req_cpus = int(pack.get("target", {}).get("cpus", 1))
    if req_cpus <= board.available_cpus:
        checks["cpu_count"] = {
            "status": "PASS",
            "detail": f"pack needs {req_cpus} CPU(s), board provides up to {board.available_cpus}",
        }
    else:
        reason = (
            f"board {board.board_id} provides up to {board.available_cpus} CPU(s), "
            f"pack requires {req_cpus}"
        )
        checks["cpu_count"] = {"status": "FAIL", "detail": reason}
        refusals.append(reason)

    # 4. RAM budget compatibility
    policy = pack.get("resource_policy", {})
    req_ram_kib = policy.get("ram_kib")
    req_kernel_ram_kib = policy.get("kernel_ram_kib")
    if board.ram_kib is None:
        checks["ram_budget"] = {"status": "NOT_CHECKED", "detail": "board RAM size unspecified"}
    else:
        ram_ok = True
        if req_ram_kib is not None and req_ram_kib > board.ram_kib:
            reason = (
                f"board {board.board_id} has {board.ram_kib} KiB RAM, "
                f"pack resource_policy.ram_kib requires {req_ram_kib} KiB"
            )
            refusals.append(reason)
            ram_ok = False
        if req_kernel_ram_kib is not None and req_kernel_ram_kib > board.ram_kib:
            reason = (
                f"board {board.board_id} has {board.ram_kib} KiB RAM, "
                f"pack kernel_ram_kib requires {req_kernel_ram_kib} KiB"
            )
            refusals.append(reason)
            ram_ok = False
        if ram_ok:
            checks["ram_budget"] = {
                "status": "PASS",
                "detail": f"pack budget ({req_ram_kib} KiB) fits within board RAM ({board.ram_kib} KiB)",
            }
        else:
            checks["ram_budget"] = {"status": "FAIL", "detail": refusals[-1]}

    # 5. Hardware capability compatibility (pack-level explicit required hardware)
    req_hw = set(pack.get("hardware", {}).get("required", []))
    avail_hw = set(board.hardware_capabilities)
    missing_hw = sorted(req_hw - avail_hw)
    if not missing_hw:
        checks["hardware_capabilities"] = {
            "status": "PASS",
            "detail": f"all declared required hardware available on {board.board_id}",
        }
    else:
        reason = f"board {board.board_id} lacks required hardware: {', '.join(missing_hw)}"
        checks["hardware_capabilities"] = {"status": "FAIL", "detail": reason}
        refusals.append(reason)

    return checks, refusals


def validate_pack_for_board(
    pack_id_or_path: str | Path,
    board_id: Optional[str] = None,
    repo_root: Optional[Path] = None,
    memory_override: Optional[str] = None,
    registry: Optional[Registry] = None,
    catalogue: Optional[BoardCatalogue] = None,
) -> Dict[str, Any]:
    """Validate a product pack against its declared board or a requested target board."""
    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()
    reg = registry or load_registry(root)
    cat = catalogue or load_board_catalogue(root)

    pack_path = find_pack_path(pack_id_or_path, root)
    expected_id = pack_id_from_path(pack_path, root)
    raw_pack = load_pack(pack_path)
    effective_pack = copy.deepcopy(raw_pack) if isinstance(raw_pack, dict) else raw_pack

    # Resolve target board (default to pack's declared board when board_id is omitted)
    declared_board = (
        effective_pack.get("target", {}).get("board")
        if isinstance(effective_pack, dict)
        else None
    )
    requested_board = board_id or declared_board
    board_entry = cat.get(requested_board) if requested_board else None

    if isinstance(effective_pack, dict) and memory_override:
        effective_pack.setdefault("profiles", {})["memory"] = memory_override

    problems = {kind: [] for kind in PROBLEM_KINDS}
    refusals: List[str] = []
    blockers: List[str] = []
    checks: Dict[str, Dict[str, Any]] = {}

    if board_entry is None:
        reason = f"board: unknown board '{requested_board}' (not found in unified board catalogue)"
        refusals.append(reason)
        problems[WRONG_PACK].append(reason)
        answer = {
            "product": effective_pack.get("product", {}).get("name") if isinstance(effective_pack, dict) else None,
            "pack": expected_id or (effective_pack.get("product", {}).get("pack") if isinstance(effective_pack, dict) else str(pack_id_or_path)),
            "board": requested_board,
            "board_requested": requested_board,
            "board_qualification_status": "UNSUPPORTED",
            "architecture": effective_pack.get("target", {}).get("architecture") if isinstance(effective_pack, dict) else None,
            "memory_model": effective_pack.get("profiles", {}).get("memory") if isinstance(effective_pack, dict) else None,
            "runtime_model": effective_pack.get("profiles", {}).get("runtime") if isinstance(effective_pack, dict) else None,
            "execution_profile": effective_pack.get("profiles", {}).get("execution") if isinstance(effective_pack, dict) else None,
            "personality": effective_pack.get("profiles", {}).get("personality") if isinstance(effective_pack, dict) else None,
            "result": REFUSED,
            "refused_because": refusals,
            "blocked_because": [],
            "problems": problems,
            "compatibility_checks": {"board_lookup": {"status": "FAIL", "detail": reason}},
            "production_ready": False,
        }
        answer["result_sha256"] = _checksum(answer)
        return answer

    # Apply requested board to effective pack for resolver evaluation
    effective_arch = effective_pack.get("target", {}).get("architecture", "")
    effective_memory = effective_pack.get("profiles", {}).get("memory", "")

    checks, board_refusals = _evaluate_board_constraints(
        effective_pack, board_entry, effective_arch, effective_memory
    )
    for r in board_refusals:
        refusals.append(r)
        problems[UNSUPPORTED].append(r)

    # Resolve through canonical tools.pack_resolver.resolver.resolve_pack()
    effective_pack.setdefault("target", {})["board"] = board_entry.board_id
    eff_registry = _registry_with_board(reg, board_entry)
    resolution = resolve_pack(effective_pack, eff_registry, root, expected_id)

    for kind in PROBLEM_KINDS:
        for reason in resolution.get("problems", {}).get(kind, []):
            if reason not in problems[kind]:
                problems[kind].append(reason)
    for reason in resolution.get("refused_because", []):
        if reason not in refusals:
            refusals.append(reason)
    for reason in resolution.get("blocked_because", []):
        if reason not in blockers:
            blockers.append(reason)

    checks["pack_resolution"] = {
        "status": "PASS" if resolution["result"] == RESOLVED else resolution["result"],
        "detail": (
            "all required components resolved with CI boot evidence"
            if resolution["result"] == RESOLVED
            else f"{len(resolution.get('refused_because', []))} refusal(s), {len(resolution.get('blocked_because', []))} blocker(s)"
        ),
    }

    outcome = REFUSED if refusals else BLOCKED if blockers else RESOLVED

    result = {
        "product": resolution.get("product"),
        "pack": resolution.get("requested_pack") or expected_id,
        "board": board_entry.board_id,
        "board_requested": requested_board,
        "board_qualification_status": board_entry.qualification_status,
        "architecture": effective_arch,
        "memory_model": effective_memory,
        "runtime_model": effective_pack.get("profiles", {}).get("runtime"),
        "execution_profile": effective_pack.get("profiles", {}).get("execution"),
        "personality": effective_pack.get("profiles", {}).get("personality"),
        "result": outcome,
        "refused_because": sorted(refusals),
        "blocked_because": sorted(blockers),
        "problems": {kind: sorted(reasons) for kind, reasons in problems.items()},
        "compatibility_checks": checks,
        "production_ready": outcome == RESOLVED,
        "resolution": resolution,
    }
    result["result_sha256"] = _checksum(result)
    return result


def list_packs(
    repo_root: Optional[Path] = None,
    industry: Optional[str] = None,
    status: Optional[str] = None,
) -> List[Dict[str, Any]]:
    """Discover all product packs and summarize their current canonical resolution status."""
    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()
    registry = load_registry(root)
    catalogue = load_board_catalogue(root)
    items = []
    for pfile in pack_files(root):
        pid = pack_id_from_path(pfile, root)
        if not pid:
            continue
        pack_industry = pid.split("/", 1)[0]
        if industry and pack_industry != industry:
            continue
        report = validate_pack_for_board(pid, repo_root=root, registry=registry, catalogue=catalogue)
        if status and report["result"] != status:
            continue
        items.append({
            "pack": pid,
            "industry": pack_industry,
            "product": report["product"],
            "board": report["board"],
            "architecture": report["architecture"],
            "memory_model": report["memory_model"],
            "runtime_model": report["runtime_model"],
            "execution_profile": report["execution_profile"],
            "result": report["result"],
            "refusal_count": len(report["refused_because"]),
            "blocker_count": len(report["blocked_because"]),
            "path": pfile.relative_to(root).as_posix(),
        })
    return items
