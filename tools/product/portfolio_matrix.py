"""Deterministic product portfolio compatibility matrix and dependency analysis (BH-DEL-015A).

This module is read-only analysis over existing repository authorities:

- product packs: ``delivery/packs/<industry>/<name>.yaml``
- component registry: ``tools.pack_resolver.registry`` / ``components.yaml``
- unified board catalogue: ``tools.board.catalogue``
- canonical compatibility checker: ``tools.pack_resolver.compat.validate_pack_for_board``
- product planner and target selector: ``tools.product.planner`` / ``tools.product.target_selector``

It does not create a second resolver, board catalogue, build system or emulator runner.
It never rewrites a pack's declared architecture or profile to force compatibility.

Important honesty rules:
- RESOLVED means only that component resolution succeeded for the selected board.
- RESOLVED is never reported as built, booted, emulator-qualified, hardware-qualified or
  production-ready. No compilation or emulator is invoked anywhere in this module.
- The ranked backlog is analytical advice based on affected product counts and configuration
  counts. It is not an estimate of implementation effort, schedule or product completion.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import io
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Sequence, Tuple

from tools.board.catalogue import BoardCatalogue, BoardEntry, load_board_catalogue
from tools.pack_resolver.compat import pack_id_from_path, validate_pack_for_board
from tools.pack_resolver.registry import (
    SECTIONS,
    BrokenList,
    Registry,
    load_registry,
)
from tools.pack_resolver.resolver import (
    BLOCKED,
    NO_EVIDENCE,
    NOT_FINISHED,
    REFUSED,
    RESOLVED,
    UNSUPPORTED,
    WRONG_PACK,
    load_pack,
    pack_files,
)
from tools.product.planner import build_product_plan
from tools.product.target_selector import discover_target_yamls

REPO_ROOT = Path(__file__).resolve().parents[2]

MATRIX_KIND = "product_portfolio_matrix"
BLOCKER_KIND = "product_blocker_report"
DEPENDENCY_KIND = "product_dependency_summary"
COMPARISON_KIND = "product_portfolio_comparison"
SCHEMA_VERSION = "1.0.0"

PROBLEM_KINDS = (WRONG_PACK, UNSUPPORTED, NOT_FINISHED, NO_EVIDENCE)
STATUSES = (RESOLVED, BLOCKED, REFUSED)

ARCHITECTURES = {"arm32", "arm64", "riscv32", "riscv64", "x86_64"}
MEMORY_MODELS = {"MMU_FULL", "MMU_LITE", "MPU_ONLY", "PMP_ONLY"}

DISCLAIMER = (
    "This report is analytical evidence derived from repository configuration only. "
    "RESOLVED proves component resolution for the declared board and profiles; it does not "
    "prove the product was built, booted, emulator-qualified, hardware-qualified or is "
    "production-ready. No build, emulator or hardware test was executed to produce this report."
)
ADVISORY_NOTE = (
    "Ranking is analytical advice based on the number of distinct affected products and "
    "affected configurations. It is not an estimate of implementation effort, schedule, "
    "or product completion."
)

META_KEYS = ("schema_version", "kind", "source_revision", "inputs_sha256")


# ---------------------------------------------------------------------------
# Small deterministic helpers
# ---------------------------------------------------------------------------


def _checksum(value: Any) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _as_dict(value: Any) -> Dict[str, Any]:
    return value if isinstance(value, dict) else {}


def _as_list(value: Any) -> List[Any]:
    return list(value) if isinstance(value, (list, tuple)) else []


def _sorted_strings(value: Any) -> List[str]:
    return sorted({str(item) for item in _as_list(value)})


def _flatten_section_map(mapping: Dict[str, List[str]]) -> List[str]:
    values: set = set()
    for section in SECTIONS:
        values.update(_as_list(mapping.get(section)))
    return sorted(values)


def _declared_components(raw: Dict[str, Any]) -> Dict[str, Dict[str, List[str]]]:
    declared: Dict[str, Dict[str, List[str]]] = {}
    for wish in ("required", "optional", "excluded"):
        declared[wish] = {}
        for section in SECTIONS:
            choice = _as_dict(raw.get(section))
            declared[wish][section] = _sorted_strings(choice.get(wish, []))
    return declared


def _source_revision(repo_root: Path) -> str:
    try:
        completed = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=str(repo_root),
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return "unknown"
    revision = completed.stdout.strip()
    return revision if completed.returncode == 0 and revision else "unknown"


def _board_canonical(board_id: Optional[str], catalogue: BoardCatalogue) -> Optional[str]:
    if not board_id:
        return None
    return catalogue.resolve_id(board_id) or board_id


def _package_board_dict(entry: BoardEntry) -> Dict[str, Any]:
    full = entry.to_dict()
    keys = (
        "board_id",
        "display_name",
        "architectures",
        "architecture",
        "available_cpus",
        "ram_kib",
        "flash_kib",
        "supported_memory_models",
        "hardware_capabilities",
        "supported_simulators",
        "target_configs",
        "simulated",
        "qualification_status",
        "qualification_evidence",
        "manifest_path",
    )
    return {key: full.get(key) for key in keys}


# ---------------------------------------------------------------------------
# Dependency graph helpers
# ---------------------------------------------------------------------------


def _part_edges(registry: Registry, part_id: str) -> List[str]:
    part = registry.parts.get(part_id)
    if part is None:
        return []
    edges = set(part.requires)
    for source in part.comes_with:
        if ":" not in source and source in registry.parts:
            edges.add(source)
    return sorted(edges)


def dependency_closure(registry: Registry, part_id: str) -> Tuple[List[str], List[str], List[List[str]]]:
    """Return ``(direct, transitive, cycles)`` dependencies for a component.

    Uses an explicit stack and a visited set, so a cyclic synthetic registry cannot cause
    infinite recursion. Cycles that are found are returned instead of being ignored.
    """
    if part_id not in registry.parts:
        return [], [], []
    direct = _part_edges(registry, part_id)
    transitive: set = set()
    cycles: List[List[str]] = []
    seen_cycles: set = set()
    stack: List[Tuple[str, List[str]]] = [(part_id, [part_id])]
    while stack:
        current, path = stack.pop()
        for needed in _part_edges(registry, current):
            if needed in path:
                cycle = path[path.index(needed):] + [needed]
                key = tuple(cycle)
                if key not in seen_cycles:
                    seen_cycles.add(key)
                    cycles.append(cycle)
                continue
            if needed == part_id or needed in transitive:
                continue
            transitive.add(needed)
            stack.append((needed, path + [needed]))
    transitive.discard(part_id)
    transitive_only = sorted(transitive - set(direct))
    return direct, transitive_only, cycles


# ---------------------------------------------------------------------------
# Discovery
# ---------------------------------------------------------------------------


def discover_products(repo_root: Path) -> List[Dict[str, Any]]:
    """Discover all product packs and load their declared metadata."""
    root = repo_root.resolve()
    products: List[Dict[str, Any]] = []
    for path in pack_files(root):
        pack_id = pack_id_from_path(path, root)
        if not pack_id:
            continue
        relative = path.relative_to(root).as_posix()
        industry = pack_id.split("/", 1)[0]
        product: Dict[str, Any] = {
            "pack": pack_id,
            "industry": industry,
            "path": relative,
            "name": None,
            "declared_board": None,
            "declared_architecture": None,
            "declared_memory_model": None,
            "declared_execution_profile": None,
            "declared_runtime_model": None,
            "declared_personality": None,
            "declared_cpus": None,
            "required_hardware": [],
            "error": None,
            "raw": None,
        }
        try:
            raw = load_pack(path)
        except Exception as exc:  # malformed YAML must not stop portfolio discovery
            product["error"] = f"{type(exc).__name__}: {exc}"
            products.append(product)
            continue
        if not isinstance(raw, dict):
            product["error"] = "pack file is not a mapping"
            products.append(product)
            continue
        product["raw"] = raw
        product_meta = _as_dict(raw.get("product"))
        target = _as_dict(raw.get("target"))
        profiles = _as_dict(raw.get("profiles"))
        product["name"] = product_meta.get("name")
        product["declared_board"] = target.get("board")
        product["declared_architecture"] = target.get("architecture")
        product["declared_memory_model"] = profiles.get("memory")
        product["declared_execution_profile"] = profiles.get("execution")
        product["declared_runtime_model"] = profiles.get("runtime")
        product["declared_personality"] = profiles.get("personality")
        cpus = target.get("cpus")
        product["declared_cpus"] = cpus if isinstance(cpus, int) else None
        product["required_hardware"] = _sorted_strings(
            _as_dict(raw.get("hardware")).get("required", [])
        )
        products.append(product)
    return sorted(products, key=lambda item: item["pack"])


def discover_boards(catalogue: BoardCatalogue) -> List[Dict[str, Any]]:
    return sorted(
        (_package_board_dict(entry) for entry in catalogue.entries.values()),
        key=lambda board: board["board_id"],
    )


def _public_product(product: Dict[str, Any]) -> Dict[str, Any]:
    return {
        key: product.get(key)
        for key in (
            "pack",
            "industry",
            "path",
            "name",
            "declared_board",
            "declared_architecture",
            "declared_memory_model",
            "declared_execution_profile",
            "declared_runtime_model",
            "declared_personality",
            "declared_cpus",
            "required_hardware",
            "error",
        )
    }


# ---------------------------------------------------------------------------
# Blocker classification and aggregation
# ---------------------------------------------------------------------------


def _component_in_reason(reason: str, registry: Registry) -> Optional[str]:
    token = reason.split(":", 1)[0].strip()
    if token in registry.parts:
        return token
    for word in re.findall(r"[a-z][a-z0-9_]*", reason):
        if word in registry.parts:
            return word
    return None


def _normalise_reason(
    reason: str,
    board_ids: Iterable[str],
    board_names: Iterable[str],
) -> str:
    text = " ".join(reason.split())
    replacements: List[Tuple[str, str]] = []
    for board_id in board_ids:
        if board_id:
            replacements.append((str(board_id), "<board>"))
    for board_name in board_names:
        if board_name:
            replacements.append((str(board_name), "<board>"))
    replacements.sort(key=lambda pair: len(pair[0]), reverse=True)
    for old, new in replacements:
        text = text.replace(old, new)
    return text


def _hardware_items(text: str) -> List[str]:
    items = [item.strip() for item in re.split(r",|\band\b", text) if item.strip()]
    return items


def _classify_reason(
    reason: str,
    kind: str,
    registry: Registry,
    board_ids: Iterable[str],
    board_names: Iterable[str],
) -> List[Dict[str, Any]]:
    """Classify one canonical resolver/compat reason into one or more blocker descriptors."""
    component = _component_in_reason(reason, registry)
    low = reason.lower()
    normalized = _normalise_reason(reason, board_ids, board_names)

    def one(category: str, key: str, comp: Optional[str] = component) -> List[Dict[str, Any]]:
        return [{
            "key": key,
            "kind": kind,
            "category": category,
            "component": comp,
            "normalised": normalized,
        }]

    # Security and exclusion policy conflicts
    if "security, which no pack can leave out" in low:
        return one(
            "security_component_exclusion",
            f"{kind}:security_component_exclusion:{component or normalized}",
        )
    if "is both required and excluded" in low:
        return one(
            "required_excluded_conflict",
            f"{kind}:required_excluded_conflict:{component or normalized}",
        )
    if "every image has this part" in low:
        return one(
            "invalid_component_exclusion",
            f"{kind}:invalid_component_exclusion:{component or normalized}",
        )
    if "cannot be together with" in low:
        return one(
            "component_conflict",
            f"{kind}:component_conflict:{component or normalized}",
        )
    if "excluded by the pack" in low:
        return one(
            "required_excluded_conflict",
            f"{kind}:required_excluded_conflict:{component or normalized}",
        )

    # Unknown references
    match = re.search(r"unknown part ([a-z][a-z0-9_]*)", low)
    if match:
        return one(
            "unknown_component",
            f"{kind}:unknown_component:{match.group(1)}",
            comp=None,
        )
    if "unknown architecture" in low or "unknown board" in low:
        return one("unknown_reference", f"{kind}:unknown_reference:{normalized}")
    if "unknown profile" in low or "unknown footprint" in low:
        return one("unknown_reference", f"{kind}:unknown_reference:{normalized}")

    # Architecture incompatibility
    match = re.match(r"target: the board \S+ is not ([a-z0-9_]+)", low)
    if match:
        return one(
            "architecture_incompatible",
            f"{kind}:architecture_incompatible:{match.group(1)}",
        )
    match = re.search(r"board \S+ supports (.+), not ([a-z0-9_]+)$", low)
    if match:
        required = match.group(2)
        required_upper = required.upper()
        if required_upper in MEMORY_MODELS:
            return one(
                "memory_model_incompatible",
                f"{kind}:memory_model_incompatible:{required_upper}",
            )
        if required in ARCHITECTURES:
            return one(
                "architecture_incompatible",
                f"{kind}:architecture_incompatible:{required}",
            )
    match = re.search(r"does not run on ([a-z0-9_]+)", low)
    if match:
        return one(
            "component_architecture_incompatible",
            f"{kind}:component_architecture_incompatible:{component or match.group(1)}",
        )

    # Memory protection model incompatibility
    for pattern in (
        r"has no (MMU_FULL|MMU_LITE|MPU_ONLY|PMP_ONLY)",
        r"does not work with (MMU_FULL|MMU_LITE|MPU_ONLY|PMP_ONLY)",
        r"supports [^,]+, not (MMU_FULL|MMU_LITE|MPU_ONLY|PMP_ONLY)",
    ):
        match = re.search(pattern, reason)
        if match:
            return one(
                "memory_model_incompatible",
                f"{kind}:memory_model_incompatible:{match.group(1)}",
            )

    # CPU count restrictions
    if re.search(r"\bcpus?\b", low):
        match = re.search(r"pack requires (\d+)", low)
        if match:
            return one(
                "cpu_count_limit",
                f"{kind}:cpu_count_limit:requires:{match.group(1)}",
            )
        match = re.search(r"exceeds pack cpus (\d+)", low)
        if match:
            return one(
                "cpu_count_limit",
                f"{kind}:cpu_count_limit:requires:{match.group(1)}",
            )
        return one("cpu_count_limit", f"{kind}:cpu_count_limit:{normalized}")

    # RAM capacity restrictions
    if re.search(r"\bram\b", low) or "kib" in low:
        match = re.search(
            r"pack (?:resource_policy\.)?(ram_kib|kernel_ram_kib|kernel_file_kib) requires (\d+) kib",
            low,
        )
        if match:
            return one(
                "memory_capacity_limit",
                f"{kind}:memory_capacity_limit:{match.group(1)}:{match.group(2)}",
            )
        match = re.search(r"exceeds pack budget \((\d+) kib\)", low)
        if match:
            return one(
                "memory_capacity_limit",
                f"{kind}:memory_capacity_limit:target_budget:{match.group(1)}",
            )
        if re.search(r"\bram\b", low):
            return one("memory_capacity_limit", f"{kind}:memory_capacity_limit:{normalized}")

    # A part that needs another part which the finished image does not include
    if "which the image does not have" in low:
        return one(
            "component_dependency_missing",
            f"{kind}:component_dependency_missing:{normalized}",
        )

    # Hardware capability requirements
    if "lacks required hardware:" in low:
        tail = reason.split(":", 1)[1] if ":" in reason else ""
        descriptors = []
        for item in _hardware_items(tail):
            descriptors.append({
                "key": f"{kind}:hardware_capability:{item}",
                "kind": kind,
                "category": "hardware_capability_missing",
                "component": component,
                "normalised": normalized,
            })
        if descriptors:
            return descriptors
    match = re.search(r"hardware: \S+ has no ([a-z][a-z0-9_]*)", low)
    if match:
        return one(
            "hardware_capability_missing",
            f"{kind}:hardware_capability:{match.group(1)}",
        )
    match = re.search(r"needs ([^,()]+), which \S+ does not have", low)
    if match:
        descriptors = []
        for item in _hardware_items(match.group(1)):
            descriptors.append({
                "key": f"{kind}:hardware_capability:{item}",
                "kind": kind,
                "category": "hardware_capability_missing",
                "component": component,
                "normalised": normalized,
            })
        if descriptors:
            return descriptors

    # Missing components, services and evidence
    if "is not written yet" in low or "cannot be put into an image yet" in low or re.search(
        r"is (stub|test_only|unsupported) in the maturity list", low
    ):
        category = (
            "missing_service_integration"
            if "services catalog" in low
            else "missing_component_implementation"
        )
        return one(category, f"{kind}:{category}:{component or normalized}")
    if "not shown at work by any boot test" in low:
        return one(
            "missing_boot_evidence",
            f"missing_evidence:missing_boot_evidence:{component or normalized}",
        )
    if "the pack has no acceptance test" in low:
        return one(
            "missing_acceptance_evidence",
            f"missing_evidence:missing_acceptance_evidence:{component or normalized}",
        )
    if "cannot start in the" in low:
        return one(
            "runtime_incompatible",
            f"{kind}:runtime_incompatible:{component or normalized}",
        )
    if "display" in low and "simulator" in low:
        return one("unsupported_profile", f"{kind}:unsupported_profile:{normalized}")
    if "grants:" in low:
        return one("capability_grant_mismatch", f"{kind}:capability_grant_mismatch:{normalized}")
    if "validation: acceptance names" in low:
        return one("acceptance_reference_invalid", f"{kind}:acceptance_reference_invalid:{normalized}")
    if "resource_policy:" in low:
        return one("resource_budget_limit", f"{kind}:resource_budget_limit:{normalized}")
    if "footprint:" in low:
        return one("footprint_mismatch", f"{kind}:footprint_mismatch:{normalized}")
    if "profiles:" in low:
        return one("unsupported_profile", f"{kind}:unsupported_profile:{normalized}")

    return one("configuration_problem", f"{kind}:configuration_problem:{normalized}")


def _problem_reasons(config: Dict[str, Any]) -> List[Tuple[str, str]]:
    resolution = _as_dict(config.get("component_resolution"))
    problems = _as_dict(resolution.get("problems"))
    collected: List[Tuple[str, str]] = []
    seen: set = set()
    for kind in PROBLEM_KINDS:
        for reason in _sorted_strings(problems.get(kind, [])):
            marker = (kind, reason)
            if marker not in seen:
                seen.add(marker)
                collected.append(marker)
    for reason in _sorted_strings(resolution.get("refused_because", [])):
        if not any(existing_reason == reason for _, existing_reason in collected):
            kind = UNSUPPORTED if any(
                word in reason.lower()
                for word in ("architecture", "memory", "ram", "cpu", "hardware", "target:", "does not", "has no")
            ) else WRONG_PACK
            collected.append((kind, reason))
    for reason in _sorted_strings(resolution.get("blocked_because", [])):
        if not any(existing_reason == reason for _, existing_reason in collected):
            kind = NO_EVIDENCE if (
                "not shown" in reason.lower() or "acceptance" in reason.lower()
            ) else NOT_FINISHED
            collected.append((kind, reason))
    return collected


def _security_reasons(config: Dict[str, Any]) -> List[str]:
    reasons = set()
    for kind, reason in _problem_reasons(config):
        if "security, which no pack can leave out" in reason.lower():
            reasons.add(reason)
    return sorted(reasons)


def analyse_blockers(
    configurations: List[Dict[str, Any]],
    registry: Registry,
    catalogue: Optional[BoardCatalogue],
    board_lookup: Optional[Dict[str, Dict[str, Any]]] = None,
) -> Dict[str, Any]:
    """Aggregate deduplicated blockers, dependency hints and optional omissions."""
    board_ids = sorted({
        str(_as_dict(config.get("board")).get("board_id"))
        for config in configurations
        if _as_dict(config.get("board")).get("board_id")
    })
    board_names = sorted({
        str(_as_dict(config.get("board")).get("display_name"))
        for config in configurations
        if _as_dict(config.get("board")).get("display_name")
    })

    aggregated: Dict[str, Dict[str, Any]] = {}
    for config in sorted(
        configurations,
        key=lambda c: (
            str(_as_dict(c.get("product")).get("pack") or ""),
            str(_as_dict(c.get("board")).get("board_id") or ""),
        ),
    ):
        product = _as_dict(config.get("product"))
        board = _as_dict(config.get("board"))
        pack_id = str(product.get("pack") or "")
        board_id = str(board.get("board_id") or "")
        for kind, reason in _problem_reasons(config):
            descriptors = _classify_reason(reason, kind, registry, board_ids, board_names)
            for descriptor in descriptors:
                key = descriptor["key"]
                entry = aggregated.setdefault(key, {
                    "blocker_id": key,
                    "kind": descriptor["kind"],
                    "category": descriptor["category"],
                    "component": descriptor["component"],
                    "reason_examples": set(),
                    "affected_products": set(),
                    "affected_boards": set(),
                    "affected_configurations": set(),
                    "_descriptors": set(),
                })
                entry["reason_examples"].add(reason)
                entry["affected_products"].add(pack_id)
                if board_id:
                    entry["affected_boards"].add(board_id)
                    entry["affected_configurations"].add(f"{pack_id}@{board_id}")
                else:
                    entry["_descriptors"].add(f"{pack_id}@<unknown>")
                entry["_descriptors"].add(descriptor["normalised"])

    # Merge keys that classify to the same canonical concept.
    blockers: Dict[str, Dict[str, Any]] = {}
    for key, entry in aggregated.items():
        blockers[key] = entry

    keys_by_component: Dict[str, set] = {}
    for key, entry in blockers.items():
        if entry.get("component"):
            keys_by_component.setdefault(entry["component"], set()).add(key)

    final: List[Dict[str, Any]] = []
    board_evidence_map: Dict[str, List[str]] = {}
    if catalogue is not None:
        for board_id, board_entry in catalogue.entries.items():
            board_evidence_map[board_id] = list(board_entry.qualification_evidence)
    if board_lookup:
        for board_id, board_info in board_lookup.items():
            board_evidence_map.setdefault(
                board_id, _sorted_strings(board_info.get("qualification_evidence", []))
            )

    for key in sorted(blockers):
        entry = blockers[key]
        component = entry.get("component")
        direct: List[str] = []
        transitive: List[str] = []
        if component and component in registry.parts:
            direct, transitive, _ = dependency_closure(registry, component)
        evidence: set = set()
        if component and component in registry.parts:
            part = registry.parts[component]
            for line in part.proof:
                evidence.add(f"boot_marker: {line}")
            for source in part.sources:
                evidence.add(f"source: {source}")
        affected_boards = sorted(entry["affected_boards"])
        for board_id in affected_boards:
            for item in board_evidence_map.get(board_id, []):
                evidence.add(f"board_qualification: {item}")
        dependent_blockers: set = set()
        if component:
            deps = set(direct) | set(transitive)
            for dependency in deps:
                dependent_blockers.update(keys_by_component.get(dependency, set()))
            dependent_blockers.discard(key)
            if entry["category"] in ("missing_boot_evidence", "missing_acceptance_evidence"):
                for other_key in keys_by_component.get(component, set()):
                    if other_key == key:
                        continue
                    other = blockers.get(other_key, {})
                    if other.get("category") in (
                        "missing_component_implementation",
                        "missing_service_integration",
                        "component_architecture_incompatible",
                        "memory_model_incompatible",
                        "runtime_incompatible",
                    ):
                        dependent_blockers.add(other_key)
        final.append({
            "blocker_id": key,
            "kind": entry["kind"],
            "category": entry["category"],
            "component": component,
            "reason_examples": sorted(entry["reason_examples"]),
            "affected_products": sorted(entry["affected_products"]),
            "affected_product_count": len(entry["affected_products"]),
            "affected_boards": affected_boards,
            "affected_configurations": sorted(entry["affected_configurations"]),
            "affected_configuration_count": len(entry["affected_configurations"]),
            "direct_dependencies": direct,
            "transitive_dependencies": transitive,
            "evidence_references": sorted(evidence),
            "requires_first": bool(dependent_blockers),
            "depends_on_blockers": sorted(dependent_blockers),
        })

    final.sort(key=lambda item: item["blocker_id"])

    optional_groups: Dict[str, Dict[str, Any]] = {}
    for config in configurations:
        product = _as_dict(config.get("product"))
        board = _as_dict(config.get("board"))
        pack_id = str(product.get("pack") or "")
        board_id = str(board.get("board_id") or "")
        components = _as_dict(config.get("components"))
        for component_id, reason in sorted(_as_dict(components.get("optional_left_out")).items()):
            group = optional_groups.setdefault(component_id, {
                "component": component_id,
                "affected_products": set(),
                "reasons": set(),
            })
            group["affected_products"].add(pack_id)
            group["reasons"].add(f"{pack_id}@{board_id}: {reason}" if board_id else f"{pack_id}: {reason}")
    optional_omissions = [
        {
            "component": group["component"],
            "affected_products": sorted(group["affected_products"]),
            "affected_product_count": len(group["affected_products"]),
            "reasons": sorted(group["reasons"]),
        }
        for group in sorted(optional_groups.values(), key=lambda item: item["component"])
    ]

    ranked = sorted(
        final,
        key=lambda item: (
            -item["affected_product_count"],
            -item["affected_configuration_count"],
            item["kind"],
            item["component"] or "",
            item["blocker_id"],
        ),
    )
    backlog_items = []
    for rank, item in enumerate(ranked, start=1):
        backlog_items.append({
            "rank": rank,
            "blocker_id": item["blocker_id"],
            "kind": item["kind"],
            "category": item["category"],
            "component": item["component"],
            "affected_product_count": item["affected_product_count"],
            "affected_products": item["affected_products"],
            "affected_configuration_count": item["affected_configuration_count"],
            "affected_boards": item["affected_boards"],
            "requires_first": item["requires_first"],
            "depends_on_blockers": item["depends_on_blockers"],
            "direct_dependencies": item["direct_dependencies"],
            "transitive_dependencies": item["transitive_dependencies"],
            "evidence_references": item["evidence_references"],
        })

    return {
        "blockers": final,
        "ranked_backlog": {
            "advisory_only": True,
            "advisory_note": ADVISORY_NOTE,
            "items": backlog_items,
        },
        "optional_omissions": optional_omissions,
    }


# ---------------------------------------------------------------------------
# Dependency summary
# ---------------------------------------------------------------------------


def build_dependency_summary(
    registry: Registry,
    products: List[Dict[str, Any]],
    configurations: List[Dict[str, Any]],
) -> Dict[str, Any]:
    graph: Dict[str, Dict[str, Any]] = {}
    all_cycles: set = set()
    for part_id in sorted(registry.parts):
        part = registry.parts[part_id]
        direct, transitive, cycles = dependency_closure(registry, part_id)
        for cycle in cycles:
            all_cycles.add(tuple(cycle))
        graph[part_id] = {
            "section": part.section,
            "exists": part.exists,
            "requires": sorted(part.requires),
            "conflicts": sorted(part.conflicts),
            "comes_with": sorted(part.comes_with),
            "direct_dependencies": direct,
            "transitive_dependencies": transitive,
        }

    required_by_pack: Dict[str, set] = {}
    for product in products:
        raw = _as_dict(product.get("raw"))
        declared = _declared_components(raw)
        required_by_pack[product["pack"]] = set(_flatten_section_map(declared["required"]))

    missing_implementations = []
    for part_id in sorted(registry.parts):
        part = registry.parts[part_id]
        if part.exists:
            continue
        missing_implementations.append({
            "component": part_id,
            "section": part.section,
            "required_by_products": sorted(
                pack_id for pack_id, required in required_by_pack.items() if part_id in required
            ),
        })

    security_components = []
    for part_id in sorted(registry.parts):
        part = registry.parts[part_id]
        if not part.always_on:
            continue
        included_in: set = set()
        excluded_by: set = set()
        refused_by: set = set()
        for config in configurations:
            product = _as_dict(config.get("product"))
            pack_id = str(product.get("pack") or "")
            components = _as_dict(config.get("components"))
            if part_id in _as_list(components.get("included")):
                included_in.add(pack_id)
            if part_id in _as_list(components.get("excluded_declared")):
                excluded_by.add(pack_id)
            for reason in _security_reasons(config):
                if reason.startswith(f"{part_id}:"):
                    refused_by.add(pack_id)
        security_components.append({
            "component": part_id,
            "always_on": True,
            "included_in_products": sorted(included_in),
            "excluded_by_products": sorted(excluded_by),
            "refused_products": sorted(refused_by),
        })

    product_dependencies: Dict[str, Dict[str, Any]] = {}
    for product in products:
        raw = _as_dict(product.get("raw"))
        declared = _declared_components(raw)
        product_dependencies[product["pack"]] = {
            "industry": product.get("industry"),
            "required": _flatten_section_map(declared["required"]),
            "optional": _flatten_section_map(declared["optional"]),
            "excluded": _flatten_section_map(declared["excluded"]),
            "required_by_section": declared["required"],
            "optional_by_section": declared["optional"],
            "excluded_by_section": declared["excluded"],
        }

    return {
        "dependency_graph": graph,
        "dependency_cycles": [list(cycle) for cycle in sorted(all_cycles)],
        "missing_component_implementations": missing_implementations,
        "security_components": security_components,
        "product_dependencies": product_dependencies,
    }


# ---------------------------------------------------------------------------
# Configuration evaluation
# ---------------------------------------------------------------------------


def _fallback_target_selection(reason: str) -> Dict[str, Any]:
    return {
        "status": "UNSUPPORTED",
        "selected_target": None,
        "target_name": None,
        "candidates": [],
        "reasons": [reason],
        "boot_protocol": None,
        "packaging_formats": [],
        "transforms": [],
        "run_backend": None,
        "target_smp": None,
        "target_memory": None,
    }


def _qualification_evidence(
    raw: Dict[str, Any],
    board_entry: Optional[BoardEntry],
    compat: Dict[str, Any],
) -> Dict[str, Any]:
    validation = _as_dict(raw.get("validation"))
    acceptance = _as_dict(validation.get("acceptance"))
    normalised_acceptance = {
        name: _sorted_strings(lines) for name, lines in sorted(acceptance.items())
    }
    return {
        "board_qualification_status": (
            board_entry.qualification_status if board_entry else "UNSUPPORTED"
        ),
        "board_qualification_evidence": (
            list(board_entry.qualification_evidence) if board_entry else []
        ),
        "declared_validation_require": _sorted_strings(validation.get("require", [])),
        "declared_acceptance": normalised_acceptance,
        "runtime_qualified": False,
        "hardware_qualified": False,
        "emulator_verified": False,
        "built": False,
        "note": (
            "Repository declarations only. RESOLVED is component resolution; this report "
            "does not establish a build, boot, emulator run, or physical hardware qualification."
        ),
    }


def _malformed_configuration(product: Dict[str, Any], reason: str) -> Dict[str, Any]:
    board_id = product.get("declared_board")
    board = {
        "board_id": board_id,
        "display_name": None,
        "known": False,
    } if board_id else {
        "board_id": None,
        "display_name": None,
        "known": False,
    }
    declared = _declared_components({})
    return {
        "product": {
            "pack": product.get("pack"),
            "name": product.get("name"),
            "industry": product.get("industry"),
        },
        "board": board,
        "declared_board": board_id,
        "declared_combination": False,
        "architecture": None,
        "memory_model": None,
        "execution_profile": None,
        "runtime_model": None,
        "personality": None,
        "requested_cpus": None,
        "required_hardware": [],
        "available_hardware": [],
        "missing_hardware": [],
        "components": {
            "declared": declared,
            "required": [],
            "optional": [],
            "excluded_declared": [],
            "included": [],
            "excluded_applied": [],
            "optional_left_out": {},
            "not_included": [],
            "missing_implementations": [],
            "boot_evidence": {},
        },
        "component_resolution": {
            "result": REFUSED,
            "refused_because": [reason],
            "blocked_because": [],
            "problems": {kind: [] for kind in PROBLEM_KINDS} | {WRONG_PACK: [reason]},
            "compatibility_checks": {},
        },
        "target_availability": _fallback_target_selection("pack could not be loaded"),
        "product_planning": {
            "plan_ready": False,
            "plan_sha256": None,
            "target_status": "UNSUPPORTED",
            "reasons": ["pack could not be loaded"],
        },
        "qualification_evidence": _qualification_evidence({}, None, {}),
        "production_ready": False,
        "result": REFUSED,
    }


def _evaluate_configuration(
    repo_root: Path,
    product: Dict[str, Any],
    board_entry: Optional[BoardEntry],
    board_id: Optional[str],
    registry: Registry,
    catalogue: BoardCatalogue,
) -> Dict[str, Any]:
    if product.get("error"):
        return _malformed_configuration(
            product, f"pack: cannot read {product['path']}: {product['error']}"
        )
    raw = _as_dict(product.get("raw"))
    pack_id = product["pack"]
    requested_board = board_id or product.get("declared_board")
    if requested_board is None:
        requested_board = raw.get("product", {}).get("pack") if isinstance(raw.get("product"), dict) else None

    compat = validate_pack_for_board(
        pack_id,
        board_id=requested_board,
        repo_root=repo_root,
        registry=registry,
        catalogue=catalogue,
    )
    try:
        plan = build_product_plan(
            pack_id,
            board_id=requested_board,
            repo_root=repo_root,
            registry=registry,
            catalogue=catalogue,
        )
        target_selection = _as_dict(plan.get("target_selection"))
        if not target_selection:
            target_selection = _fallback_target_selection("planner returned no target selection")
        planning_ready = bool(plan.get("plan_ready", False))
        planning_sha = plan.get("plan_sha256")
    except Exception as exc:  # a malformed pack must not abort the whole portfolio
        target_selection = _fallback_target_selection(f"planner error: {type(exc).__name__}: {exc}")
        planning_ready = False
        planning_sha = None

    resolution = _as_dict(compat.get("resolution"))
    declared = _declared_components(raw)
    target_raw = _as_dict(raw.get("target"))
    profiles_raw = _as_dict(raw.get("profiles"))
    requested_cpus = target_raw.get("cpus")
    if not isinstance(requested_cpus, int):
        requested_cpus = None

    required_declared = _sorted_strings(_as_dict(raw.get("hardware")).get("required", []))
    required_by_parts = _sorted_strings(resolution.get("required_hardware", []))
    required_hardware = sorted(set(required_declared) | set(required_by_parts))
    available_hardware = sorted(board_entry.hardware_capabilities) if board_entry else []
    missing_hardware = sorted(
        item for item in required_hardware if item not in set(available_hardware)
    ) if board_entry else required_hardware

    included_components = _as_dict(resolution.get("included_components"))
    boot_evidence = {
        component_id: _sorted_strings(_as_dict(info).get("shown_by", []))
        for component_id, info in sorted(included_components.items())
        if _sorted_strings(_as_dict(info).get("shown_by", []))
    }
    missing_implementations = sorted(
        component_id
        for component_id in included_components
        if component_id in registry.parts and not registry.parts[component_id].exists
    )
    board_public = _package_board_dict(board_entry) if board_entry else {
        "board_id": requested_board,
        "display_name": None,
        "known": False,
        "qualification_status": "UNSUPPORTED",
        "qualification_evidence": [],
    }
    board_public["known"] = board_entry is not None

    declared_board = product.get("declared_board")
    canonical_declared = _board_canonical(declared_board, catalogue)
    outcome = compat.get("result", REFUSED)
    config = {
        "product": {
            "pack": pack_id,
            "name": product.get("name") or compat.get("product"),
            "industry": product.get("industry"),
        },
        "board": board_public,
        "declared_board": declared_board,
        "declared_combination": bool(
            board_entry is not None
            and canonical_declared is not None
            and board_public.get("board_id") == canonical_declared
        ),
        "architecture": compat.get("architecture") or target_raw.get("architecture"),
        "memory_model": compat.get("memory_model") or profiles_raw.get("memory"),
        "execution_profile": compat.get("execution_profile") or profiles_raw.get("execution"),
        "runtime_model": compat.get("runtime_model") or profiles_raw.get("runtime"),
        "personality": compat.get("personality") or profiles_raw.get("personality"),
        "requested_cpus": requested_cpus,
        "required_hardware": required_hardware,
        "required_hardware_declared": required_declared,
        "required_hardware_by_parts": required_by_parts,
        "available_hardware": available_hardware,
        "missing_hardware": missing_hardware,
        "components": {
            "declared": declared,
            "required": _flatten_section_map(declared["required"]),
            "optional": _flatten_section_map(declared["optional"]),
            "excluded_declared": _flatten_section_map(declared["excluded"]),
            "included": sorted(included_components),
            "excluded_applied": _sorted_strings(resolution.get("excluded_components", [])),
            "optional_left_out": {
                key: str(value)
                for key, value in sorted(_as_dict(resolution.get("optional_left_out")).items())
            },
            "not_included": _sorted_strings(resolution.get("not_included_components", [])),
            "missing_implementations": missing_implementations,
            "boot_evidence": boot_evidence,
        },
        "component_resolution": {
            "result": outcome,
            "refused_because": _sorted_strings(compat.get("refused_because", [])),
            "blocked_because": _sorted_strings(compat.get("blocked_because", [])),
            "problems": {
                kind: _sorted_strings(_as_dict(compat.get("problems")).get(kind, []))
                for kind in PROBLEM_KINDS
            },
            "compatibility_checks": _as_dict(compat.get("compatibility_checks")),
        },
        "target_availability": {
            "status": target_selection.get("status"),
            "selected_target": target_selection.get("selected_target"),
            "target_name": target_selection.get("target_name"),
            "candidates": _sorted_strings(target_selection.get("candidates", [])),
            "reasons": _sorted_strings(target_selection.get("reasons", [])),
            "run_backend": target_selection.get("run_backend"),
            "target_smp": target_selection.get("target_smp"),
            "target_memory": target_selection.get("target_memory"),
            "boot_protocol": target_selection.get("boot_protocol"),
            "packaging_formats": _sorted_strings(target_selection.get("packaging_formats", [])),
        },
        "product_planning": {
            "plan_ready": planning_ready,
            "plan_sha256": planning_sha,
            "target_status": target_selection.get("status"),
            "reasons": _sorted_strings(target_selection.get("reasons", [])),
        },
        "qualification_evidence": _qualification_evidence(raw, board_entry, compat),
        "production_ready": False,
        "result": outcome,
    }
    return config


# ---------------------------------------------------------------------------
# Portfolio report
# ---------------------------------------------------------------------------


def build_portfolio_report(
    repo_root: Optional[Path] = None,
    industry: Optional[str] = None,
    arch: Optional[str] = None,
    board: Optional[str] = None,
    include_all: bool = False,
    registry: Optional[Registry] = None,
    catalogue: Optional[BoardCatalogue] = None,
) -> Dict[str, Any]:
    """Build the deterministic portfolio matrix report for repository packs and boards."""
    root = (repo_root or REPO_ROOT).resolve()
    reg = registry or load_registry(root)
    cat = catalogue or load_board_catalogue(root)

    products = discover_products(root)
    if industry:
        products = [item for item in products if item.get("industry") == industry]
    if arch:
        products = [
            item for item in products
            if item.get("error") is None and item.get("declared_architecture") == arch
        ]

    boards = sorted(cat.entries.values(), key=lambda entry: entry.board_id)
    boards_public = discover_boards(cat)
    targets = discover_target_yamls(root)

    board_filter_entry: Optional[BoardEntry] = None
    if board:
        board_filter_entry = cat.get(board)
        if board_filter_entry is None:
            raise ValueError(f"unknown board '{board}' (not found in unified board catalogue)")

    configurations: List[Dict[str, Any]] = []
    for product in products:
        if product.get("error"):
            configurations.append(_evaluate_configuration(
                root, product, None, product.get("declared_board"), reg, cat
            ))
            continue
        if board_filter_entry is not None:
            selected_boards: List[Tuple[Optional[BoardEntry], Optional[str]]] = [
                (board_filter_entry, board_filter_entry.board_id)
            ]
        elif include_all:
            selected_boards = [(entry, entry.board_id) for entry in boards]
            declared = product.get("declared_board")
            canonical_declared = _board_canonical(declared, cat)
            if declared and canonical_declared not in cat.entries:
                selected_boards.append((None, declared))
        else:
            declared = product.get("declared_board")
            entry = cat.get(declared) if declared else None
            if entry is not None:
                selected_boards = [(entry, entry.board_id)]
            elif declared:
                selected_boards = [(None, declared)]
            else:
                selected_boards = [(None, None)]
        for entry, board_id in selected_boards:
            configurations.append(
                _evaluate_configuration(root, product, entry, board_id, reg, cat)
            )

    configurations.sort(
        key=lambda item: (
            str(_as_dict(item.get("product")).get("pack") or ""),
            str(_as_dict(item.get("board")).get("board_id") or ""),
        )
    )

    board_lookup = {item["board_id"]: item for item in boards_public}
    analysis = analyse_blockers(configurations, reg, cat, board_lookup)
    dependency_summary = build_dependency_summary(reg, products, configurations)

    result_counts = {status: 0 for status in STATUSES}
    for config in configurations:
        status = config.get("result")
        if status in result_counts:
            result_counts[status] += 1

    declared_public = [_public_product(item) for item in products]
    discovered = {
        "products": declared_public,
        "boards": boards_public,
        "targets": [rel for rel, _ in sorted(targets, key=lambda pair: pair[0])],
    }
    selection = {
        "industry": industry,
        "arch": arch,
        "board": board_filter_entry.board_id if board_filter_entry else board,
        "all": bool(include_all),
        "products": [item["pack"] for item in products],
        "boards": [entry.board_id for entry in boards],
    }
    summary = {
        "products": len(products),
        "boards": len(boards),
        "targets": len(targets),
        "configurations": len(configurations),
        "declared_combinations": sum(1 for c in configurations if c.get("declared_combination")),
        "RESOLVED": result_counts[RESOLVED],
        "BLOCKED": result_counts[BLOCKED],
        "REFUSED": result_counts[REFUSED],
        "plan_ready": sum(
            1 for c in configurations if _as_dict(c.get("product_planning")).get("plan_ready")
        ),
        "runtime_qualified": 0,
        "hardware_qualified": 0,
    }
    inputs = {"discovered": discovered, "configurations": configurations, "selection": {
        "industry": industry, "arch": arch, "board": selection["board"], "all": bool(include_all)
    }}
    report = {
        "schema_version": SCHEMA_VERSION,
        "kind": MATRIX_KIND,
        "source_revision": _source_revision(root),
        "inputs_sha256": _checksum(inputs),
        "selection": selection,
        "disclaimer": DISCLAIMER,
        "summary": summary,
        "discovered": discovered,
        "configurations": configurations,
        "blockers": analysis["blockers"],
        "ranked_backlog": analysis["ranked_backlog"],
        "optional_omissions": analysis["optional_omissions"],
        "dependency_summary": dependency_summary,
    }
    report["result_sha256"] = _checksum(report)
    return report


def blocker_report(report: Dict[str, Any]) -> Dict[str, Any]:
    """Return the focused ranked blocker report derived from a matrix report."""
    blockers = _as_list(report.get("blockers"))
    affected_products: set = set()
    for blocker in blockers:
        affected_products.update(blocker.get("affected_products", []))
    payload = {
        "schema_version": SCHEMA_VERSION,
        "kind": BLOCKER_KIND,
        "source_revision": report.get("source_revision"),
        "inputs_sha256": report.get("inputs_sha256"),
        "selection": report.get("selection"),
        "advisory_only": True,
        "advisory_note": ADVISORY_NOTE,
        "disclaimer": DISCLAIMER,
        "summary": {
            "blockers": len(blockers),
            "affected_products": len(affected_products),
            "ranked_items": len(_as_dict(report.get("ranked_backlog")).get("items", [])),
        },
        "blockers": blockers,
        "ranked_backlog": report.get("ranked_backlog", {
            "advisory_only": True,
            "advisory_note": ADVISORY_NOTE,
            "items": [],
        }),
        "optional_omissions": report.get("optional_omissions", []),
        "security_components": _as_dict(report.get("dependency_summary")).get(
            "security_components", []
        ),
    }
    payload["result_sha256"] = _checksum(payload)
    return payload


def dependency_report(report: Dict[str, Any]) -> Dict[str, Any]:
    """Return the focused dependency summary report derived from a matrix report."""
    summary = report.get("dependency_summary", {})
    payload = {
        "schema_version": SCHEMA_VERSION,
        "kind": DEPENDENCY_KIND,
        "source_revision": report.get("source_revision"),
        "inputs_sha256": report.get("inputs_sha256"),
        "selection": report.get("selection"),
        "disclaimer": DISCLAIMER,
        "dependency_summary": summary,
        "dependency_graph_summary": {
            "components": len(_as_dict(summary.get("dependency_graph"))),
            "cycles": summary.get("dependency_cycles", []),
            "missing_component_implementations": summary.get(
                "missing_component_implementations", []
            ),
            "security_components": summary.get("security_components", []),
            "product_dependencies": summary.get("product_dependencies", {}),
        },
    }
    payload["result_sha256"] = _checksum(payload)
    return payload


# ---------------------------------------------------------------------------
# Report comparison (WP4)
# ---------------------------------------------------------------------------


def _validate_report(report: Any, label: str) -> None:
    if not isinstance(report, dict):
        raise ValueError(f"malformed {label} report: expected a JSON object")
    if not isinstance(report.get("configurations"), list):
        raise ValueError(f"malformed {label} report: missing 'configurations' list")
    if not isinstance(report.get("discovered"), dict):
        raise ValueError(f"malformed {label} report: missing 'discovered' object")
    for index, config in enumerate(report["configurations"]):
        if not isinstance(config, dict):
            raise ValueError(f"malformed {label} report: configuration #{index} is not an object")
        product = config.get("product")
        board = config.get("board")
        if not isinstance(product, dict) or not product.get("pack"):
            raise ValueError(f"malformed {label} report: configuration #{index} has no product.pack")
        if not isinstance(board, dict) or "board_id" not in board:
            raise ValueError(f"malformed {label} report: configuration #{index} has no board.board_id")
        if config.get("result") not in STATUSES:
            raise ValueError(
                f"malformed {label} report: configuration #{index} has invalid result "
                f"{config.get('result')!r}"
            )


def _report_ids(items: Any, key: str) -> List[str]:
    result = []
    for item in _as_list(items):
        if isinstance(item, dict):
            value = item.get(key)
        else:
            value = item
        if value is not None:
            result.append(str(value))
    return sorted(set(result))


def _config_key(config: Dict[str, Any]) -> Tuple[str, str]:
    product = _as_dict(config.get("product"))
    board = _as_dict(config.get("board"))
    return str(product.get("pack") or ""), str(board.get("board_id") or "")


def _config_map(report: Dict[str, Any]) -> Dict[Tuple[str, str], Dict[str, Any]]:
    mapping: Dict[Tuple[str, str], Dict[str, Any]] = {}
    for config in report.get("configurations", []):
        mapping[_config_key(config)] = config
    return mapping


def _section_map_diff(
    before_map: Dict[str, Any], after_map: Dict[str, Any]
) -> Tuple[Dict[str, List[str]], Dict[str, List[str]]]:
    before = {section: _sorted_strings(_as_list(_as_dict(before_map).get(section))) for section in SECTIONS}
    after = {section: _sorted_strings(_as_list(_as_dict(after_map).get(section))) for section in SECTIONS}
    added: Dict[str, List[str]] = {}
    removed: Dict[str, List[str]] = {}
    for section in SECTIONS:
        extra = sorted(set(after[section]) - set(before[section]))
        gone = sorted(set(before[section]) - set(after[section]))
        if extra:
            added[section] = extra
        if gone:
            removed[section] = gone
    return added, removed


def _declared_validation(config: Dict[str, Any]) -> Dict[str, Any]:
    evidence = _as_dict(config.get("qualification_evidence"))
    return {
        "require": _sorted_strings(evidence.get("declared_validation_require", [])),
        "acceptance": {
            name: _sorted_strings(lines)
            for name, lines in sorted(_as_dict(evidence.get("declared_acceptance")).items())
        },
        "boot_evidence": {
            name: _sorted_strings(lines)
            for name, lines in sorted(
                _as_dict(_as_dict(config.get("components")).get("boot_evidence")).items()
            )
        },
    }


def compare_reports(before: Dict[str, Any], after: Dict[str, Any]) -> Dict[str, Any]:
    """Compare two generated portfolio reports without making speed or size claims."""
    _validate_report(before, "before")
    _validate_report(after, "after")
    before_configs = _config_map(before)
    after_configs = _config_map(after)

    added_configurations = []
    removed_configurations = []
    changed_results = []
    newly_resolved = []
    newly_blocked = []
    newly_refused = []
    component_dependency_changes = []
    changed_required_components = []
    changed_excluded_components = []
    new_security_policy_conflicts = []
    changed_qualification_evidence = []

    for key in sorted(set(before_configs) | set(after_configs)):
        pack_id, board_id = key
        before_config = before_configs.get(key)
        after_config = after_configs.get(key)
        if before_config is None and after_config is not None:
            added_configurations.append({"pack": pack_id, "board": board_id})
            after_result = after_config.get("result")
            if after_result == RESOLVED:
                newly_resolved.append({"pack": pack_id, "board": board_id, "before": None, "after": RESOLVED})
            elif after_result == BLOCKED:
                newly_blocked.append({"pack": pack_id, "board": board_id, "before": None, "after": BLOCKED})
            elif after_result == REFUSED:
                newly_refused.append({"pack": pack_id, "board": board_id, "before": None, "after": REFUSED})
            continue
        if after_config is None and before_config is not None:
            removed_configurations.append({"pack": pack_id, "board": board_id})
            continue
        if before_config is None or after_config is None:
            continue

        before_result = before_config.get("result")
        after_result = after_config.get("result")
        if before_result != after_result:
            record = {
                "pack": pack_id,
                "board": board_id,
                "before": before_result,
                "after": after_result,
            }
            changed_results.append(record)
            if after_result == RESOLVED:
                newly_resolved.append(record)
            elif after_result == BLOCKED:
                newly_blocked.append(record)
            elif after_result == REFUSED:
                newly_refused.append(record)

        before_components = _as_dict(before_config.get("components"))
        after_components = _as_dict(after_config.get("components"))
        before_included = set(_as_list(before_components.get("included")))
        after_included = set(_as_list(after_components.get("included")))
        before_left_out = set(_as_dict(before_components.get("optional_left_out")))
        after_left_out = set(_as_dict(after_components.get("optional_left_out")))
        dependency_change = {
            "pack": pack_id,
            "board": board_id,
            "added_included": sorted(after_included - before_included),
            "removed_included": sorted(before_included - after_included),
            "added_optional_left_out": sorted(after_left_out - before_left_out),
            "removed_optional_left_out": sorted(before_left_out - after_left_out),
        }
        if any(dependency_change[field] for field in (
            "added_included",
            "removed_included",
            "added_optional_left_out",
            "removed_optional_left_out",
        )):
            component_dependency_changes.append(dependency_change)

        before_declared = _as_dict(before_components.get("declared"))
        after_declared = _as_dict(after_components.get("declared"))
        added, removed = _section_map_diff(
            _as_dict(before_declared.get("required")),
            _as_dict(after_declared.get("required")),
        )
        if added or removed:
            changed_required_components.append({
                "pack": pack_id,
                "board": board_id,
                "added": added,
                "removed": removed,
            })
        added, removed = _section_map_diff(
            _as_dict(before_declared.get("excluded")),
            _as_dict(after_declared.get("excluded")),
        )
        if added or removed:
            changed_excluded_components.append({
                "pack": pack_id,
                "board": board_id,
                "added": added,
                "removed": removed,
            })

        before_security = set(_security_reasons(before_config))
        after_security = set(_security_reasons(after_config))
        new_conflicts = sorted(after_security - before_security)
        if new_conflicts:
            new_security_policy_conflicts.append({
                "pack": pack_id,
                "board": board_id,
                "conflicts": new_conflicts,
            })

        before_validation = _declared_validation(before_config)
        after_validation = _declared_validation(after_config)
        if before_validation != after_validation:
            changed_qualification_evidence.append({
                "scope": "configuration",
                "pack": pack_id,
                "board": board_id,
                "before": before_validation,
                "after": after_validation,
            })

    before_products = _report_ids(_as_dict(before.get("discovered")).get("products"), "pack")
    after_products = _report_ids(_as_dict(after.get("discovered")).get("products"), "pack")
    before_boards = _report_ids(_as_dict(before.get("discovered")).get("boards"), "board_id")
    after_boards = _report_ids(_as_dict(after.get("discovered")).get("boards"), "board_id")
    removed_packs = sorted(set(before_products) - set(after_products))
    added_packs = sorted(set(after_products) - set(before_products))
    removed_boards = sorted(set(before_boards) - set(after_boards))
    added_boards = sorted(set(after_boards) - set(before_boards))

    before_board_evidence = {
        item.get("board_id"): item
        for item in _as_list(_as_dict(before.get("discovered")).get("boards"))
        if isinstance(item, dict) and item.get("board_id")
    }
    after_board_evidence = {
        item.get("board_id"): item
        for item in _as_list(_as_dict(after.get("discovered")).get("boards"))
        if isinstance(item, dict) and item.get("board_id")
    }
    for board_id in sorted(set(before_board_evidence) & set(after_board_evidence)):
        before_board = before_board_evidence[board_id]
        after_board = after_board_evidence[board_id]
        before_sig = (
            before_board.get("qualification_status"),
            tuple(_sorted_strings(before_board.get("qualification_evidence", []))),
        )
        after_sig = (
            after_board.get("qualification_status"),
            tuple(_sorted_strings(after_board.get("qualification_evidence", []))),
        )
        if before_sig != after_sig:
            changed_qualification_evidence.append({
                "scope": "board",
                "board": board_id,
                "before_status": before_sig[0],
                "after_status": after_sig[0],
                "before_evidence": list(before_sig[1]),
                "after_evidence": list(after_sig[1]),
            })

    format_differences: Dict[str, Dict[str, Any]] = {}
    for meta_key in META_KEYS:
        if before.get(meta_key) != after.get(meta_key):
            format_differences[meta_key] = {
                "before": before.get(meta_key),
                "after": after.get(meta_key),
            }

    semantic_lists = {
        "newly_resolved": newly_resolved,
        "newly_blocked": newly_blocked,
        "newly_refused": newly_refused,
        "removed_packs": removed_packs,
        "added_packs": added_packs,
        "removed_boards": removed_boards,
        "added_boards": added_boards,
        "removed_configurations": removed_configurations,
        "added_configurations": added_configurations,
        "changed_results": changed_results,
        "component_dependency_changes": component_dependency_changes,
        "changed_required_components": changed_required_components,
        "changed_excluded_components": changed_excluded_components,
        "new_security_policy_conflicts": new_security_policy_conflicts,
        "changed_qualification_evidence": changed_qualification_evidence,
    }
    semantic_change_count = sum(
        len(value) for value in semantic_lists.values()
    )
    reporting_only = semantic_change_count == 0 and bool(format_differences)
    identical = semantic_change_count == 0 and not format_differences
    if semantic_change_count:
        note = (
            "Semantic product configuration changes were detected. Differences limited to "
            "report metadata are listed separately in format_differences."
        )
    elif reporting_only:
        note = (
            "Differences are limited to report metadata or format; no product configuration "
            "change was detected."
        )
    else:
        note = "No product configuration or report metadata changes were detected."
    payload: Dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "kind": COMPARISON_KIND,
        "reporting_only": reporting_only,
        "identical": identical,
        "note": note,
        "measured_runtime_or_size_claims": False,
        "format_differences": format_differences,
    }
    payload.update(semantic_lists)
    payload["summary"] = {
        "semantic_changes": semantic_change_count,
        "format_differences": len(format_differences),
    }
    payload["result_sha256"] = _checksum(payload)
    return payload


def load_report(path: Path) -> Dict[str, Any]:
    text = Path(path).read_text(encoding="utf-8")
    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError(f"malformed report {path}: expected a JSON object")
    return data


# ---------------------------------------------------------------------------
# Rendering
# ---------------------------------------------------------------------------


def _md_cell(value: Any) -> str:
    text = "" if value is None else str(value)
    return text.replace("|", "\\|").replace("\n", " ")


def _render_matrix_markdown(report: Dict[str, Any]) -> str:
    lines = [
        "# Product Portfolio Compatibility Matrix (BH-DEL-015A)",
        "",
        f"- Source revision: `{report.get('source_revision')}`",
        f"- Input checksum: `{report.get('inputs_sha256')}`",
        f"- Selection: industry={report.get('selection', {}).get('industry') or 'all'}, "
        f"arch={report.get('selection', {}).get('arch') or 'all'}, "
        f"board={report.get('selection', {}).get('board') or 'all'}, "
        f"all_combinations={report.get('selection', {}).get('all')}",
        "",
        f"> {report.get('disclaimer')}",
        "",
        "## Summary",
        "",
        "| Metric | Count |",
        "|---|---|",
    ]
    for key, value in sorted(_as_dict(report.get("summary")).items()):
        lines.append(f"| {_md_cell(key)} | {_md_cell(value)} |")
    lines += [
        "",
        "## Matrix",
        "",
        "| Product | Industry | Board | Arch | Memory | Execution | CPUs | Result | "
        "Target | Plan ready | Board evidence |",
        "|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for config in report.get("configurations", []):
        product = _as_dict(config.get("product"))
        board = _as_dict(config.get("board"))
        target = _as_dict(config.get("target_availability"))
        planning = _as_dict(config.get("product_planning"))
        evidence = _as_dict(config.get("qualification_evidence"))
        lines.append(
            "| "
            + " | ".join(
                _md_cell(value)
                for value in (
                    product.get("pack"),
                    product.get("industry"),
                    board.get("board_id"),
                    config.get("architecture"),
                    config.get("memory_model"),
                    config.get("execution_profile"),
                    config.get("requested_cpus"),
                    config.get("result"),
                    target.get("selected_target") or target.get("status"),
                    planning.get("plan_ready"),
                    evidence.get("board_qualification_status"),
                )
            )
            + " |"
        )
    lines += [
        "",
        "## Top Common Blockers (advisory)",
        "",
        f"> {ADVISORY_NOTE}",
        "",
        "| Rank | Blocker | Component | Affected products | Configurations | Requires first |",
        "|---|---|---|---|---|---|",
    ]
    for item in _as_dict(report.get("ranked_backlog")).get("items", [])[:25]:
        lines.append(
            "| "
            + " | ".join(
                _md_cell(value)
                for value in (
                    item.get("rank"),
                    item.get("blocker_id"),
                    item.get("component") or "-",
                    item.get("affected_product_count"),
                    item.get("affected_configuration_count"),
                    item.get("requires_first"),
                )
            )
            + " |"
        )
    return "\n".join(lines) + "\n"


def _render_matrix_text(report: Dict[str, Any]) -> str:
    summary = _as_dict(report.get("summary"))
    lines = [
        f"Product portfolio matrix: {summary.get('configurations', 0)} configuration(s), "
        f"{summary.get('products', 0)} product(s), {summary.get('boards', 0)} board(s)",
        f"Source revision: {report.get('source_revision')}",
        f"RESOLVED={summary.get('RESOLVED', 0)} BLOCKED={summary.get('BLOCKED', 0)} "
        f"REFUSED={summary.get('REFUSED', 0)} plan_ready={summary.get('plan_ready', 0)}",
    ]
    for config in report.get("configurations", []):
        product = _as_dict(config.get("product"))
        board = _as_dict(config.get("board"))
        target = _as_dict(config.get("target_availability"))
        planning = _as_dict(config.get("product_planning"))
        lines.append(
            f"{config.get('result'):<8} {product.get('pack')} @ {board.get('board_id')}: "
            f"arch={config.get('architecture')} memory={config.get('memory_model')} "
            f"cpus={config.get('requested_cpus')} target={target.get('status')} "
            f"plan_ready={planning.get('plan_ready')}"
        )
    items = _as_dict(report.get("ranked_backlog")).get("items", [])
    if items:
        lines.append("")
        lines.append("Top blockers (advisory advice only):")
        for item in items[:10]:
            lines.append(
                f"  {item.get('rank')}. {item.get('blocker_id')} "
                f"(products={item.get('affected_product_count')}, "
                f"configurations={item.get('affected_configuration_count')}, "
                f"requires_first={item.get('requires_first')})"
            )
    return "\n".join(lines) + "\n"


def _render_blockers_markdown(report: Dict[str, Any]) -> str:
    lines = [
        "# Common Product Blockers (BH-DEL-015A)",
        "",
        f"- Source revision: `{report.get('source_revision')}`",
        f"- Input checksum: `{report.get('inputs_sha256')}`",
        f"- Advisory only: `{report.get('advisory_only')}`",
        "",
        f"> {report.get('disclaimer')}",
        "",
        f"> {report.get('advisory_note')}",
        "",
        "## Ranked Engineering Backlog (analytical advice)",
        "",
        "| Rank | Blocker | Category | Component | Affected products | Configurations | Boards | Requires first |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for item in report.get("ranked_backlog", {}).get("items", []):
        lines.append(
            "| "
            + " | ".join(
                _md_cell(value)
                for value in (
                    item.get("rank"),
                    item.get("blocker_id"),
                    item.get("category"),
                    item.get("component") or "-",
                    item.get("affected_product_count"),
                    item.get("affected_configuration_count"),
                    ", ".join(item.get("affected_boards", [])),
                    item.get("requires_first"),
                )
            )
            + " |"
        )
    lines += ["", "## Blocker Details", ""]
    for blocker in report.get("blockers", []):
        lines += [
            f"### `{blocker.get('blocker_id')}`",
            "",
            f"- Kind: `{blocker.get('kind')}`",
            f"- Category: `{blocker.get('category')}`",
            f"- Component: `{blocker.get('component')}`",
            f"- Affected products ({blocker.get('affected_product_count')}): "
            f"{', '.join(blocker.get('affected_products', [])) or 'none'}",
            f"- Affected boards: {', '.join(blocker.get('affected_boards', [])) or 'none'}",
            f"- Affected configurations ({blocker.get('affected_configuration_count')}): "
            f"{', '.join(blocker.get('affected_configurations', [])) or 'none'}",
            f"- Direct dependencies: {', '.join(blocker.get('direct_dependencies', [])) or 'none'}",
            f"- Transitive dependencies: {', '.join(blocker.get('transitive_dependencies', [])) or 'none'}",
            f"- Requires first: `{blocker.get('requires_first')}` "
            f"({', '.join(blocker.get('depends_on_blockers', [])) or 'no prior blockers'})",
            f"- Evidence references: {', '.join(blocker.get('evidence_references', [])) or 'none'}",
            "- Reason examples:",
        ]
        for reason in blocker.get("reason_examples", []):
            lines.append(f"  - {reason}")
        lines.append("")
    lines += ["## Optional Component Omissions", ""]
    if report.get("optional_omissions"):
        lines += ["| Component | Affected products | Reasons |", "|---|---|---|"]
        for omission in report.get("optional_omissions", []):
            lines.append(
                f"| {_md_cell(omission.get('component'))} | "
                f"{_md_cell(', '.join(omission.get('affected_products', [])))} | "
                f"{_md_cell('; '.join(omission.get('reasons', [])))} |"
            )
    else:
        lines.append("No optional components were omitted by the resolver.")
    lines += ["", "## Mandatory Security Components", ""]
    if report.get("security_components"):
        lines += [
            "| Component | Included in products | Excluded by products | Refused products |",
            "|---|---|---|---|",
        ]
        for item in report.get("security_components", []):
            lines.append(
                "| "
                + " | ".join(
                    _md_cell(value)
                    for value in (
                        item.get("component"),
                        ", ".join(item.get("included_in_products", [])) or "none",
                        ", ".join(item.get("excluded_by_products", [])) or "none",
                        ", ".join(item.get("refused_products", [])) or "none",
                    )
                )
                + " |"
            )
    else:
        lines.append("No mandatory security components are declared in the registry.")
    return "\n".join(lines) + "\n"


def _render_blockers_text(report: Dict[str, Any]) -> str:
    summary = _as_dict(report.get("summary"))
    lines = [
        f"Common blockers: {summary.get('blockers', 0)} "
        f"(affected products: {summary.get('affected_products', 0)})",
        f"Advisory only: {report.get('advisory_only')}. {report.get('advisory_note')}",
        "",
        "Ranked backlog (analytical advice):",
    ]
    for item in _as_dict(report.get("ranked_backlog")).get("items", []):
        lines.append(
            f"  {item.get('rank')}. {item.get('blocker_id')} "
            f"[products={item.get('affected_product_count')}, "
            f"configurations={item.get('affected_configuration_count')}, "
            f"requires_first={item.get('requires_first')}]"
        )
    if report.get("optional_omissions"):
        lines.append("")
        lines.append("Optional omissions:")
        for item in report.get("optional_omissions", []):
            lines.append(
                f"  - {item.get('component')} ({', '.join(item.get('affected_products', []))}): "
                f"{'; '.join(item.get('reasons', []))}"
            )
    return "\n".join(lines) + "\n"


def _render_dependency_markdown(report: Dict[str, Any]) -> str:
    summary = _as_dict(report.get("dependency_summary"))
    lines = [
        "# Product Dependency Summary (BH-DEL-015A)",
        "",
        f"- Source revision: `{report.get('source_revision')}`",
        f"- Input checksum: `{report.get('inputs_sha256')}`",
        "",
        f"> {report.get('disclaimer')}",
        "",
        "## Product Dependencies",
        "",
        "| Product | Industry | Required | Optional | Excluded |",
        "|---|---|---|---|---|",
    ]
    for pack_id, info in sorted(_as_dict(summary.get("product_dependencies")).items()):
        lines.append(
            "| "
            + " | ".join(
                _md_cell(value)
                for value in (
                    pack_id,
                    info.get("industry"),
                    ", ".join(info.get("required", [])) or "none",
                    ", ".join(info.get("optional", [])) or "none",
                    ", ".join(info.get("excluded", [])) or "none",
                )
            )
            + " |"
        )
    lines += ["", "## Missing Component Implementations", ""]
    missing = summary.get("missing_component_implementations", [])
    if missing:
        lines += ["| Component | Section | Required by products |", "|---|---|---|"]
        for item in missing:
            lines.append(
                f"| {_md_cell(item.get('component'))} | {_md_cell(item.get('section'))} | "
                f"{_md_cell(', '.join(item.get('required_by_products', [])) or 'none listed')} |"
            )
    else:
        lines.append("No registry components are declared as not written yet.")
    lines += ["", "## Mandatory Security Components", ""]
    if summary.get("security_components"):
        lines += ["| Component | Included in products | Excluded by products |", "|---|---|---|"]
        for item in summary.get("security_components", []):
            lines.append(
                f"| {_md_cell(item.get('component'))} | "
                f"{_md_cell(', '.join(item.get('included_in_products', [])) or 'none')} | "
                f"{_md_cell(', '.join(item.get('excluded_by_products', [])) or 'none')} |"
            )
    lines += ["", "## Dependency Cycles", ""]
    cycles = summary.get("dependency_cycles", [])
    if cycles:
        for cycle in cycles:
            lines.append(f"- {' > '.join(cycle)}")
    else:
        lines.append("No dependency cycles detected in the registry graph.")
    lines += [
        "",
        "## Component Graph",
        "",
        "| Component | Section | Exists | Direct dependencies | Transitive dependencies |",
        "|---|---|---|---|---|",
    ]
    for component_id, info in sorted(_as_dict(summary.get("dependency_graph")).items()):
        lines.append(
            "| "
            + " | ".join(
                _md_cell(value)
                for value in (
                    component_id,
                    info.get("section"),
                    info.get("exists"),
                    ", ".join(info.get("direct_dependencies", [])) or "none",
                    ", ".join(info.get("transitive_dependencies", [])) or "none",
                )
            )
            + " |"
        )
    return "\n".join(lines) + "\n"


def _render_dependency_text(report: Dict[str, Any]) -> str:
    summary = _as_dict(report.get("dependency_summary"))
    graph = _as_dict(summary.get("dependency_graph"))
    missing = summary.get("missing_component_implementations", [])
    cycles = summary.get("dependency_cycles", [])
    lines = [
        f"Product dependency summary: {len(_as_dict(summary.get('product_dependencies')))} product(s), "
        f"{len(graph)} component(s), {len(missing)} missing implementation(s), "
        f"{len(cycles)} cycle(s)",
        f"Source revision: {report.get('source_revision')}",
    ]
    for item in missing:
        lines.append(
            f"missing: {item.get('component')} ({item.get('section')}) required by "
            f"{', '.join(item.get('required_by_products', [])) or 'no declared pack'}"
        )
    for cycle in cycles:
        lines.append(f"cycle: {' > '.join(cycle)}")
    return "\n".join(lines) + "\n"


def _render_comparison_markdown(report: Dict[str, Any]) -> str:
    lines = [
        "# Product Portfolio Comparison (BH-DEL-015A)",
        "",
        f"- Reporting-only differences: `{report.get('reporting_only')}`",
        f"- Identical reports: `{report.get('identical')}`",
        "",
        f"> {report.get('note')}",
        "",
        "## Summary",
        "",
        f"- Semantic changes: {_as_dict(report.get('summary')).get('semantic_changes', 0)}",
        f"- Format/metadata differences: {_as_dict(report.get('summary')).get('format_differences', 0)}",
        "",
    ]
    if report.get("format_differences"):
        lines += ["## Report Format / Metadata Differences", ""]
        for key, change in sorted(report["format_differences"].items()):
            lines.append(f"- `{key}`: `{change.get('before')}` -> `{change.get('after')}`")
        lines.append("")
    sections = [
        ("Newly Resolved", "newly_resolved"),
        ("Newly Blocked", "newly_blocked"),
        ("Newly Refused", "newly_refused"),
        ("Changed Results", "changed_results"),
        ("Removed Packs", "removed_packs"),
        ("Added Packs", "added_packs"),
        ("Removed Boards", "removed_boards"),
        ("Added Boards", "added_boards"),
        ("Added Configurations", "added_configurations"),
        ("Removed Configurations", "removed_configurations"),
        ("Component Dependency Changes", "component_dependency_changes"),
        ("Changed Required Components", "changed_required_components"),
        ("Changed Excluded Components", "changed_excluded_components"),
        ("New Security Policy Conflicts", "new_security_policy_conflicts"),
        ("Changed Qualification Evidence", "changed_qualification_evidence"),
    ]
    for title, key in sections:
        value = report.get(key, [])
        lines += [f"## {title}", ""]
        if not value:
            lines.append("None.")
        else:
            for item in value:
                lines.append(f"- `{json.dumps(item, sort_keys=True)}`")
        lines.append("")
    return "\n".join(lines) + "\n"


def _render_comparison_text(report: Dict[str, Any]) -> str:
    summary = _as_dict(report.get("summary"))
    lines = [
        f"Portfolio comparison: semantic_changes={summary.get('semantic_changes', 0)} "
        f"format_differences={summary.get('format_differences', 0)} "
        f"reporting_only={report.get('reporting_only')} identical={report.get('identical')}",
        str(report.get("note")),
    ]
    for key in (
        "newly_resolved",
        "newly_blocked",
        "newly_refused",
        "removed_packs",
        "added_packs",
        "removed_boards",
        "added_boards",
        "changed_required_components",
        "changed_excluded_components",
        "new_security_policy_conflicts",
        "changed_qualification_evidence",
    ):
        value = report.get(key, [])
        if value:
            lines.append(f"{key}:")
            for item in value:
                lines.append(f"  - {json.dumps(item, sort_keys=True)}")
    return "\n".join(lines) + "\n"


def render(report: Dict[str, Any], fmt: str, mode: str = "matrix") -> str:
    if fmt == "json":
        return json.dumps(report, indent=2, sort_keys=True) + "\n"
    if mode == "comparison":
        return _render_comparison_markdown(report) if fmt == "markdown" else _render_comparison_text(report)
    if mode == "blockers":
        return _render_blockers_markdown(report) if fmt == "markdown" else _render_blockers_text(report)
    if mode == "dependencies":
        return _render_dependency_markdown(report) if fmt == "markdown" else _render_dependency_text(report)
    return _render_matrix_markdown(report) if fmt == "markdown" else _render_matrix_text(report)


def matrix_csv(report: Dict[str, Any]) -> str:
    buffer = io.StringIO()
    fieldnames = [
        "product_pack",
        "industry",
        "board_id",
        "declared_combination",
        "architecture",
        "memory_model",
        "execution_profile",
        "runtime_model",
        "requested_cpus",
        "result",
        "target_status",
        "selected_target",
        "plan_ready",
        "board_qualification_status",
        "included_components",
        "excluded_components",
        "optional_left_out",
        "required_hardware",
        "missing_hardware",
    ]
    writer = csv.DictWriter(buffer, fieldnames=fieldnames)
    writer.writeheader()
    for config in report.get("configurations", []):
        product = _as_dict(config.get("product"))
        board = _as_dict(config.get("board"))
        target = _as_dict(config.get("target_availability"))
        planning = _as_dict(config.get("product_planning"))
        evidence = _as_dict(config.get("qualification_evidence"))
        components = _as_dict(config.get("components"))
        writer.writerow({
            "product_pack": product.get("pack"),
            "industry": product.get("industry"),
            "board_id": board.get("board_id"),
            "declared_combination": config.get("declared_combination"),
            "architecture": config.get("architecture"),
            "memory_model": config.get("memory_model"),
            "execution_profile": config.get("execution_profile"),
            "runtime_model": config.get("runtime_model"),
            "requested_cpus": config.get("requested_cpus"),
            "result": config.get("result"),
            "target_status": target.get("status"),
            "selected_target": target.get("selected_target"),
            "plan_ready": planning.get("plan_ready"),
            "board_qualification_status": evidence.get("board_qualification_status"),
            "included_components": ";".join(components.get("included", [])),
            "excluded_components": ";".join(components.get("excluded_applied", [])),
            "optional_left_out": ";".join(sorted(_as_dict(components.get("optional_left_out")))),
            "required_hardware": ";".join(config.get("required_hardware", [])),
            "missing_hardware": ";".join(config.get("missing_hardware", [])),
        })
    return buffer.getvalue()


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="python3 -m tools.product.portfolio_matrix",
        description=(
            "Generate a deterministic product compatibility matrix, ranked common blockers "
            "and dependency summary from repository packs, boards and target configuration."
        ),
        epilog=(
            "Exit codes: 0 analysis completed, 2 tool error or malformed input. "
            "The report is analysis only and never runs builds or emulators."
        ),
    )
    parser.add_argument("--industry", help="Restrict to one industry directory (e.g. automotive)")
    parser.add_argument("--arch", help="Restrict to packs declaring this architecture")
    parser.add_argument("--board", help="Restrict to one board id or alias from the board catalogue")
    parser.add_argument(
        "--all",
        action="store_true",
        help="Evaluate every pack against every discovered board, keeping pack profiles unchanged",
    )
    parser.add_argument(
        "--blockers",
        action="store_true",
        help="Emit the ranked common-blocker report (evaluates all boards unless filtered)",
    )
    parser.add_argument(
        "--deps",
        action="store_true",
        help="Emit the component dependency summary report",
    )
    parser.add_argument(
        "--compare",
        nargs=2,
        metavar=("BEFORE_JSON", "AFTER_JSON"),
        help="Compare two generated JSON portfolio reports",
    )
    parser.add_argument(
        "--format",
        choices=["text", "markdown", "json"],
        default="text",
        help="Output format (default: text)",
    )
    parser.add_argument("--report", type=Path, help="Also write the rendered report to this path")
    parser.add_argument("--csv", type=Path, help="Write the compatibility matrix as CSV")
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT, help=argparse.SUPPRESS)
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.compare and (args.blockers or args.deps or args.all or args.csv):
        print("ERROR: --compare cannot be combined with --blockers, --deps, --all or --csv", file=sys.stderr)
        return 2
    if args.blockers and args.deps:
        print("ERROR: choose either --blockers or --deps", file=sys.stderr)
        return 2
    if args.csv and (args.blockers or args.deps):
        print("ERROR: --csv is only available for the compatibility matrix", file=sys.stderr)
        return 2

    try:
        if args.compare:
            before = load_report(Path(args.compare[0]))
            after = load_report(Path(args.compare[1]))
            report = compare_reports(before, after)
            mode = "comparison"
        else:
            include_all = bool(args.all or args.blockers)
            matrix = build_portfolio_report(
                repo_root=args.repo_root,
                industry=args.industry,
                arch=args.arch,
                board=args.board,
                include_all=include_all,
            )
            if args.blockers:
                report = blocker_report(matrix)
                mode = "blockers"
            elif args.deps:
                report = dependency_report(matrix)
                mode = "dependencies"
            else:
                report = matrix
                mode = "matrix"
            if args.csv:
                args.csv.parent.mkdir(parents=True, exist_ok=True)
                args.csv.write_text(matrix_csv(matrix), encoding="utf-8", newline="")
    except (OSError, ValueError, BrokenList, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    output = render(report, args.format, mode=mode)
    sys.stdout.write(output)
    if args.report:
        try:
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(output, encoding="utf-8")
        except OSError as exc:
            print(f"ERROR: cannot write report: {exc}", file=sys.stderr)
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
