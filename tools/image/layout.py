#!/usr/bin/env python3
"""Deterministic dry-run RAW and SD-card image layout planner (BH-DEL-003A).

The planner reads board-declared layout offsets, sizes, alignment and storage
bounds from the canonical board manifest (``platform/boards/*/board.yaml``).
It never creates an image file, writes to a disk, partitions storage, formats a
filesystem or talks to hardware. It only produces a deterministic JSON plan and
a human-readable dry-run report.

Boards without an ``image_layouts`` declaration are refused as ``BLOCKED``.
The planner never invents a boot offset for an unsupported board.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple, Union

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.catalogue import load_board_catalogue
from tools.board.manifest import BoardManifest, ImageLayout, ImageRegion, load_board_manifest

UINT64_MAX = (1 << 64) - 1
SCHEMA_VERSION = 1
KIND = "bharat_image_layout_plan"
SUPPORTED_LAYOUTS = ("raw", "sd_card")

STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_BLOCKED = "BLOCKED"

QUALIFICATION = "DRY_RUN_ONLY"
IMAGE_GENERATED = False
FLASHING = "NOT_PERFORMED"
HARDWARE_BOOT = "NOT_TESTED"


class ImageLayoutError(ValueError):
    """A fatal input, board lookup or artifact-manifest error."""


@dataclass(frozen=True)
class ArtifactSpec:
    """A supplied artifact to place in the planned image."""

    name: str
    path: Path
    expected_sha256: Optional[str] = None
    expected_size: Optional[int] = None
    source: str = "cli"


ArtifactMap = Dict[str, Union[ArtifactSpec, List[ArtifactSpec]]]


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _sha256_json(value: Any) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _resolve_path(raw: str | Path, repo_root: Path) -> Path:
    path = Path(raw)
    if path.is_absolute():
        return path
    return (repo_root / path).resolve()


def _rel_path(path: Path, repo_root: Path) -> str:
    try:
        return path.resolve().relative_to(repo_root.resolve()).as_posix()
    except ValueError:
        return str(path.resolve())


def _normalize_sha256(value: Optional[str], label: str) -> Optional[str]:
    if value is None:
        return None
    text = str(value).strip().lower()
    if len(text) != 64 or any(ch not in "0123456789abcdef" for ch in text):
        raise ImageLayoutError(f"{label}: SHA-256 must be 64 hexadecimal characters")
    return text


def make_artifact(
    name: str,
    path: str | Path,
    repo_root: Optional[Path] = None,
    expected_sha256: Optional[str] = None,
    expected_size: Optional[int] = None,
    source: str = "cli",
) -> ArtifactSpec:
    root = (repo_root or REPO_ROOT).resolve()
    if expected_size is not None and expected_size < 0:
        raise ImageLayoutError(f"artifact '{name}': size must not be negative")
    return ArtifactSpec(
        name=name,
        path=_resolve_path(path, root),
        expected_sha256=_normalize_sha256(expected_sha256, f"artifact '{name}'"),
        expected_size=expected_size,
        source=source,
    )


def _artifact_list(value: Union[ArtifactSpec, List[ArtifactSpec]]) -> List[ArtifactSpec]:
    return list(value) if isinstance(value, list) else [value]


def load_artifacts_file(path: str | Path, repo_root: Optional[Path] = None) -> Dict[str, List[ArtifactSpec]]:
    """Load an explicit dry-run artifact descriptor.

    Format (schema_version 1)::

        {
          "schema_version": 1,
          "synthetic": true,
          "artifacts": [
            {"name": "kernel_bin", "path": "...", "sha256": "...", "size_bytes": 123}
          ]
        }

    Relative artifact paths are resolved from the repository root.
    """
    root = (repo_root or REPO_ROOT).resolve()
    descriptor = _resolve_path(path, root)
    if not descriptor.is_file():
        raise ImageLayoutError(f"artifact descriptor not found: {descriptor}")
    try:
        data = json.loads(descriptor.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ImageLayoutError(f"invalid artifact descriptor {descriptor}: {exc}") from exc
    if not isinstance(data, dict) or data.get("schema_version") != SCHEMA_VERSION:
        raise ImageLayoutError(f"artifact descriptor {descriptor} must use schema_version {SCHEMA_VERSION}")
    records = data.get("artifacts")
    if not isinstance(records, list):
        raise ImageLayoutError(f"artifact descriptor {descriptor} must contain an 'artifacts' list")

    result: Dict[str, List[ArtifactSpec]] = {}
    seen: set[str] = set()
    for index, record in enumerate(records):
        if not isinstance(record, dict) or not record.get("name") or not record.get("path"):
            raise ImageLayoutError(f"artifact descriptor entry #{index} needs 'name' and 'path'")
        name = str(record["name"])
        if name in seen:
            raise ImageLayoutError(f"artifact descriptor has duplicate artifact name '{name}'")
        seen.add(name)
        size_bytes = record.get("size_bytes")
        if size_bytes is not None and (not isinstance(size_bytes, int) or isinstance(size_bytes, bool)):
            raise ImageLayoutError(f"artifact '{name}': size_bytes must be an integer")
        spec = make_artifact(
            name,
            record["path"],
            repo_root=root,
            expected_sha256=record.get("sha256"),
            expected_size=size_bytes,
            source=f"descriptor:{_rel_path(descriptor, root)}",
        )
        result[name] = [spec]
    return result


def load_product_manifest_artifacts(
    path: str | Path, repo_root: Optional[Path] = None
) -> Tuple[Dict[str, List[ArtifactSpec]], Dict[str, Any]]:
    """Reuse an existing product-manifest.json artifact records.

    Artifacts are keyed by their recorded ``kind``. A kind that occurs more than
    once stays ambiguous and is rejected when a layout region names it.
    """
    root = (repo_root or REPO_ROOT).resolve()
    manifest_path = _resolve_path(path, root)
    if not manifest_path.is_file():
        raise ImageLayoutError(f"product manifest not found: {manifest_path}")
    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ImageLayoutError(f"invalid product manifest {manifest_path}: {exc}") from exc
    if not isinstance(data, dict):
        raise ImageLayoutError(f"product manifest {manifest_path} must be a JSON object")
    records = data.get("artifacts")
    if not isinstance(records, list):
        raise ImageLayoutError(f"product manifest {manifest_path} has no artifact list")

    result: Dict[str, List[ArtifactSpec]] = {}
    for index, record in enumerate(records):
        if not isinstance(record, dict) or not record.get("kind") or not record.get("path"):
            raise ImageLayoutError(f"product manifest artifact #{index} needs 'kind' and 'path'")
        kind = str(record["kind"])
        size_bytes = record.get("size_bytes")
        if size_bytes is not None and (not isinstance(size_bytes, int) or isinstance(size_bytes, bool)):
            raise ImageLayoutError(f"product manifest artifact '{kind}': size_bytes must be an integer")
        spec = make_artifact(
            kind,
            record["path"],
            repo_root=root,
            expected_sha256=record.get("sha256"),
            expected_size=size_bytes,
            source=f"product_manifest:{_rel_path(manifest_path, root)}",
        )
        result.setdefault(kind, []).append(spec)

    product = data.get("product") if isinstance(data.get("product"), dict) else {}
    provenance = data.get("provenance") if isinstance(data.get("provenance"), dict) else {}
    product_info = {
        "name": product.get("name"),
        "pack": product.get("pack"),
        "board": product.get("board"),
        "architecture": product.get("architecture"),
        "memory_model": product.get("memory_model"),
        "target_yaml": product.get("target_yaml"),
        "source_revision": provenance.get("commit"),
        "product_identity_sha256": data.get("product_identity_sha256"),
        "manifest_path": _rel_path(manifest_path, root),
        "manifest_sha256": _sha256_file(manifest_path),
    }
    return result, product_info


def merge_artifact_maps(*maps: Dict[str, List[ArtifactSpec]]) -> Dict[str, List[ArtifactSpec]]:
    merged: Dict[str, List[ArtifactSpec]] = {}
    for mapping in maps:
        for name, specs in mapping.items():
            merged.setdefault(name, []).extend(specs)
    return merged


def _is_power_of_two(value: int) -> bool:
    return value > 0 and (value & (value - 1)) == 0


def _align_up(value: int, alignment: int) -> int:
    if alignment <= 1:
        return value
    return ((value + alignment - 1) // alignment) * alignment


def _board_lookup(
    board_id: Optional[str],
    board_manifest: Optional[str | Path],
    repo_root: Path,
) -> Tuple[Optional[BoardManifest], Optional[Path], Optional[str], Optional[Dict[str, int]]]:
    """Return (manifest, manifest_path, reported_board_id, board_record)."""
    if board_manifest is not None:
        manifest_path = _resolve_path(board_manifest, repo_root)
        if not manifest_path.is_file():
            raise ImageLayoutError(f"board manifest not found: {manifest_path}")
        manifest = load_board_manifest(manifest_path, repo_root=repo_root)
        record = {
            "board_id": board_id or manifest.board,
            "manifest_board": manifest.board,
            "manifest": _rel_path(manifest_path, repo_root),
            "manifest_sha256": _sha256_file(manifest_path),
        }
        return manifest, manifest_path, record["board_id"], record

    if not board_id:
        raise ImageLayoutError("either a board id or a board manifest path is required")

    catalogue = load_board_catalogue(repo_root)
    entry = catalogue.get(board_id)
    if entry is None:
        raise ImageLayoutError(f"unknown board '{board_id}' in the unified board catalogue")
    record = {
        "board_id": entry.board_id,
        "manifest_board": None,
        "manifest": entry.manifest_path,
        "manifest_sha256": None,
    }
    if not entry.manifest_path:
        return None, None, entry.board_id, record
    manifest_path = (repo_root / entry.manifest_path).resolve()
    if not manifest_path.is_file():
        raise ImageLayoutError(f"board manifest not found: {manifest_path}")
    manifest = load_board_manifest(manifest_path, repo_root=repo_root)
    record["manifest_board"] = manifest.board
    record["manifest_sha256"] = _sha256_file(manifest_path)
    return manifest, manifest_path, entry.board_id, record


def _base_plan(
    layout_type: str,
    board_record: Optional[Dict[str, Any]],
    product: Optional[Dict[str, Any]],
) -> Dict[str, Any]:
    return {
        "schema_version": SCHEMA_VERSION,
        "kind": KIND,
        "planner": "tools/image/layout.py",
        "status": STATUS_BLOCKED,
        "qualification": QUALIFICATION,
        "image_generated": IMAGE_GENERATED,
        "flashing": FLASHING,
        "hardware_boot": HARDWARE_BOOT,
        "layout": layout_type,
        "board": board_record,
        "product": product,
        "storage": None,
        "alignment": None,
        "required_image_size_bytes": 0,
        "required_image_size_hex": "0x0",
        "placements": [],
        "artifacts_not_used": [],
        "violations": [],
        "warnings": [],
    }


def _finish(plan: Dict[str, Any]) -> Dict[str, Any]:
    plan["plan_sha256"] = _sha256_json(plan)
    return plan


def build_blocked_plan(
    layout_type: str,
    reason: str,
    board_record: Optional[Dict[str, Any]] = None,
    product: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    plan = _base_plan(layout_type, board_record, product)
    plan["violations"] = [reason]
    return _finish(plan)


def plan_image_layout(
    board_manifest: Optional[BoardManifest],
    layout_type: str,
    artifacts: Optional[ArtifactMap] = None,
    board_record: Optional[Dict[str, Any]] = None,
    product: Optional[Dict[str, Any]] = None,
    repo_root: Optional[Path] = None,
) -> Dict[str, Any]:
    """Build a deterministic dry-run image layout plan.

    ``artifacts`` maps a logical artifact name to one ArtifactSpec (or a list
    when a product manifest has several entries with the same kind).
    """
    root = (repo_root or REPO_ROOT).resolve()
    if layout_type not in SUPPORTED_LAYOUTS:
        raise ImageLayoutError(f"unsupported layout '{layout_type}'; expected one of: {', '.join(SUPPORTED_LAYOUTS)}")

    board_record = dict(board_record or {})
    plan = _base_plan(layout_type, board_record, product)
    if board_manifest is None:
        plan["violations"] = ["the board has no manifest, so it declares no image layout; boot offsets are not invented"]
        return _finish(plan)

    board_record.setdefault("board_id", board_manifest.board)
    board_record.setdefault("architecture", board_manifest.architecture)
    plan["board"] = board_record

    layout: Optional[ImageLayout] = board_manifest.image_layouts.get(layout_type)
    if layout is None:
        declared = ", ".join(sorted(board_manifest.image_layouts)) or "none"
        plan["violations"] = [
            f"board '{board_manifest.board}' does not declare a '{layout_type}' image layout "
            f"(declared: {declared}); boot offsets are not invented"
        ]
        return _finish(plan)

    violations: List[str] = []
    warnings: List[str] = []

    if product and product.get("board") and product.get("board") != board_record.get("board_id"):
        violations.append(
            f"product manifest board '{product.get('board')}' does not match board "
            f"'{board_record.get('board_id')}'"
        )

    layout_alignment = layout.alignment
    if not isinstance(layout_alignment, int) or isinstance(layout_alignment, bool) or not _is_power_of_two(layout_alignment):
        violations.append(f"layout '{layout_type}' alignment {layout_alignment!r} is not a positive power of two")
        layout_alignment = 1

    storage: Dict[str, Any]
    storage_size: Optional[int] = None
    if layout.memory_region is not None:
        region = board_manifest.memory.get(layout.memory_region)
        if region is None:
            violations.append(
                f"layout '{layout_type}' names unknown board memory region '{layout.memory_region}'"
            )
            storage = {
                "kind": "memory_region",
                "memory_region": layout.memory_region,
                "base_address": None,
                "base_address_hex": None,
                "size_bytes": None,
                "size_hex": None,
            }
        else:
            storage_size = region.length
            storage = {
                "kind": "memory_region",
                "memory_region": layout.memory_region,
                "base_address": region.origin,
                "base_address_hex": hex(region.origin),
                "size_bytes": region.length,
                "size_hex": hex(region.length),
            }
    else:
        storage_size = layout.size
        storage = {
            "kind": "explicit_size",
            "memory_region": None,
            "base_address": 0,
            "base_address_hex": hex(0),
            "size_bytes": layout.size,
            "size_hex": hex(layout.size) if layout.size is not None else None,
        }
    plan["storage"] = storage
    plan["alignment"] = layout_alignment

    if storage_size is None or storage_size <= 0:
        violations.append(f"layout '{layout_type}' storage bound is missing or not positive ({storage_size!r})")

    artifact_lists: Dict[str, List[ArtifactSpec]] = {
        name: _artifact_list(value) for name, value in (artifacts or {}).items()
    }
    used_names: set[str] = set()

    seen_names: set[str] = set()
    region_entries: List[Tuple[ImageRegion, int, int, int]] = []
    for region in sorted(layout.regions, key=lambda item: (item.offset, item.name)):
        if region.name in seen_names:
            violations.append(f"duplicate region name '{region.name}' in layout '{layout_type}'")
            continue
        seen_names.add(region.name)

        region_alignment = region.alignment if region.alignment is not None else layout_alignment
        if not isinstance(region_alignment, int) or isinstance(region_alignment, bool) or not _is_power_of_two(region_alignment):
            violations.append(
                f"region '{region.name}' alignment {region_alignment!r} is not a positive power of two"
            )
            region_alignment = 1

        if not isinstance(region.offset, int) or isinstance(region.offset, bool) or region.offset < 0:
            violations.append(f"region '{region.name}' offset {region.offset!r} must be a non-negative integer")
            continue
        if not isinstance(region.size, int) or isinstance(region.size, bool) or region.size <= 0:
            violations.append(f"region '{region.name}' size {region.size!r} must be a positive integer")
            continue
        if region.offset % region_alignment != 0:
            violations.append(
                f"region '{region.name}' offset {hex(region.offset)} is not aligned to {region_alignment}"
            )
        if region.offset + region.size > UINT64_MAX:
            violations.append(
                f"arithmetic overflow: region '{region.name}' offset {hex(region.offset)} + "
                f"size {hex(region.size)} exceeds 64-bit address space"
            )
            continue
        region_end = region.offset + region.size
        if storage_size is not None and region_end > storage_size:
            violations.append(
                f"region '{region.name}' end {hex(region_end)} exceeds storage bound {hex(storage_size)}"
            )
        region_entries.append((region, region.offset, region.size, region_alignment))

    # Overlap check over declared regions after arithmetic validation.
    ordered_intervals = sorted((r.offset, r.offset + r.size, r.name) for r, _, _, _ in region_entries)
    for index in range(len(ordered_intervals)):
        start_a, end_a, name_a = ordered_intervals[index]
        for other in ordered_intervals[index + 1:]:
            start_b, end_b, name_b = other
            if start_b >= end_a:
                break
            overlap_end = min(end_a, end_b)
            violations.append(
                f"regions '{name_a}' and '{name_b}' overlap at "
                f"[{hex(start_b)}, {hex(overlap_end)})"
            )

    placements: List[Dict[str, Any]] = []
    max_required_end = 0
    for region, offset, region_size, region_alignment in region_entries:
        specs = artifact_lists.get(region.artifact, [])
        placement: Dict[str, Any] = {
            "name": region.name,
            "artifact": region.artifact,
            "offset": offset,
            "offset_hex": hex(offset),
            "length": 0,
            "alignment": region_alignment,
            "sha256": None,
            "end": offset,
            "region_size": region_size,
            "path": None,
            "source": None,
        }
        if not specs:
            violations.append(
                f"region '{region.name}' requires missing artifact '{region.artifact}'"
            )
            placements.append(placement)
            max_required_end = max(max_required_end, offset)
            continue
        if len(specs) > 1:
            violations.append(
                f"region '{region.name}' artifact '{region.artifact}' is ambiguous "
                f"({len(specs)} supplied entries)"
            )
            placements.append(placement)
            max_required_end = max(max_required_end, offset)
            continue

        used_names.add(region.artifact)
        spec = specs[0]
        placement["path"] = _rel_path(spec.path, root)
        placement["source"] = spec.source
        if not spec.path.is_file():
            violations.append(
                f"artifact '{region.artifact}' file not found: {placement['path']}"
            )
            placements.append(placement)
            max_required_end = max(max_required_end, offset)
            continue

        actual_size = spec.path.stat().st_size
        actual_sha256 = _sha256_file(spec.path)
        placement["length"] = actual_size
        placement["sha256"] = actual_sha256
        placement["end"] = offset + actual_size
        if offset + actual_size > UINT64_MAX:
            violations.append(
                f"arithmetic overflow: artifact '{region.artifact}' at offset {hex(offset)} "
                f"with length {hex(actual_size)} exceeds 64-bit address space"
            )
        elif actual_size > region_size:
            violations.append(
                f"artifact '{region.artifact}' length {actual_size} exceeds region "
                f"'{region.name}' capacity {region_size}"
            )
        if spec.expected_size is not None and actual_size != spec.expected_size:
            violations.append(
                f"stale artifact size for '{region.artifact}': manifest says {spec.expected_size}, "
                f"file is {actual_size}"
            )
        if spec.expected_sha256 is not None and actual_sha256 != spec.expected_sha256:
            violations.append(
                f"stale artifact hash for '{region.artifact}': manifest says {spec.expected_sha256}, "
                f"file is {actual_sha256}"
            )
        if offset + actual_size <= UINT64_MAX:
            max_required_end = max(max_required_end, offset + actual_size)
        placements.append(placement)

    required_size = _align_up(max_required_end, layout_alignment)
    if required_size > UINT64_MAX:
        violations.append("arithmetic overflow: required image size exceeds 64-bit range")
    if storage_size is not None and required_size > storage_size:
        violations.append(
            f"required image size {hex(required_size)} exceeds storage bound {hex(storage_size)}"
        )

    plan["required_image_size_bytes"] = required_size
    plan["required_image_size_hex"] = hex(required_size)
    plan["placements"] = placements
    plan["artifacts_not_used"] = sorted(set(artifact_lists) - used_names)
    plan["violations"] = violations
    plan["warnings"] = sorted(set(warnings))
    plan["status"] = STATUS_FAIL if violations else STATUS_PASS
    return _finish(plan)


def plan_from_inputs(
    layout_type: str,
    board_id: Optional[str] = None,
    board_manifest: Optional[str | Path] = None,
    product_manifest: Optional[str | Path] = None,
    artifacts_file: Optional[str | Path] = None,
    artifacts: Optional[Dict[str, ArtifactSpec]] = None,
    repo_root: Optional[Path] = None,
) -> Dict[str, Any]:
    """Resolve inputs and produce a plan. Raises ImageLayoutError for fatal input errors."""
    root = (repo_root or REPO_ROOT).resolve()
    manifest, _, resolved_board_id, board_record = _board_lookup(board_id, board_manifest, root)

    product_info: Optional[Dict[str, Any]] = None
    artifact_maps: List[Dict[str, List[ArtifactSpec]]] = []
    if product_manifest is not None:
        product_artifacts, product_info = load_product_manifest_artifacts(product_manifest, root)
        artifact_maps.append(product_artifacts)
    if artifacts_file is not None:
        artifact_maps.append(load_artifacts_file(artifacts_file, root))
    if artifacts:
        direct: Dict[str, List[ArtifactSpec]] = {}
        for name, spec in artifacts.items():
            direct.setdefault(name, []).append(spec)
        artifact_maps.append(direct)

    merged = merge_artifact_maps(*artifact_maps)
    if board_record is not None:
        board_record["board_id"] = resolved_board_id
        if manifest is not None:
            board_record["architecture"] = manifest.architecture

    if manifest is None:
        return build_blocked_plan(
            layout_type,
            f"board '{resolved_board_id}' has no board manifest; it declares no image layout and boot offsets are not invented",
            board_record=board_record,
            product=product_info,
        )
    return plan_image_layout(
        manifest,
        layout_type,
        artifacts=merged,
        board_record=board_record,
        product=product_info,
        repo_root=root,
    )


def parse_artifact_arg(value: str, repo_root: Path) -> ArtifactSpec:
    if "=" not in value:
        raise ImageLayoutError(f"--artifact expects NAME=PATH, got {value!r}")
    name, raw_path = value.split("=", 1)
    name = name.strip()
    if not name or not raw_path.strip():
        raise ImageLayoutError(f"--artifact expects NAME=PATH, got {value!r}")
    return make_artifact(name, raw_path.strip(), repo_root=repo_root)


def parse_hash_arg(value: str) -> Tuple[str, str]:
    if "=" not in value:
        raise ImageLayoutError(f"--artifact-sha256 expects NAME=HASH, got {value!r}")
    name, digest = value.split("=", 1)
    name = name.strip()
    if not name:
        raise ImageLayoutError(f"--artifact-sha256 expects NAME=HASH, got {value!r}")
    return name, _normalize_sha256(digest.strip(), f"--artifact-sha256 {name}") or ""


def format_text(plan: Dict[str, Any]) -> str:
    """Render a compact, human-readable dry-run report."""
    lines: List[str] = []
    lines.append("[Image Layout] DRY-RUN ONLY: no image is written, no disk is touched and no hardware is qualified.")
    board = plan.get("board") or {}
    lines.append(f"Status:             {plan['status']}")
    lines.append(f"Board:              {board.get('board_id')}")
    if board.get("manifest"):
        lines.append(f"Board manifest:     {board['manifest']} ({board.get('manifest_sha256')})")
    if plan.get("product"):
        product = plan["product"]
        lines.append(f"Product:            {product.get('pack')} / {product.get('name')}")
        if product.get("source_revision"):
            lines.append(f"Source revision:    {product['source_revision']}")
    lines.append(f"Layout:             {plan['layout']}")
    storage = plan.get("storage") or {}
    if storage:
        bound = storage.get("size_bytes")
        if storage.get("kind") == "memory_region":
            lines.append(
                f"Storage:            memory region '{storage.get('memory_region')}' at "
                f"{storage.get('base_address_hex')} ({bound} bytes)"
            )
        elif bound is not None:
            lines.append(f"Storage:            explicit bound ({bound} bytes)")
        else:
            lines.append("Storage:            missing bound")
    lines.append(f"Layout alignment:   {plan.get('alignment')}")
    lines.append(
        f"Required image size: {plan['required_image_size_bytes']} bytes "
        f"({plan['required_image_size_hex']})"
    )

    placements = plan.get("placements") or []
    if placements:
        lines.append("")
        lines.append(
            f"{'REGION':<16} {'ARTIFACT':<16} {'OFFSET':<12} {'LENGTH':<12} "
            f"{'ALIGN':<6} SHA256"
        )
        for item in placements:
            lines.append(
                f"{item['name']:<16} {item['artifact']:<16} {item['offset_hex']:<12} "
                f"{item['length']:<12} {item['alignment']:<6} {item['sha256'] or '-'}"
            )

    if plan.get("artifacts_not_used"):
        lines.append("")
        lines.append("Supplied artifacts not used: " + ", ".join(plan["artifacts_not_used"]))

    lines.append("")
    lines.append(f"Qualification:      {plan['qualification']}")
    lines.append(f"Image generated:    {'yes' if plan['image_generated'] else 'no (dry-run only)'}")
    lines.append(f"Flashing:           {plan['flashing']}")
    lines.append(f"Hardware boot:      {plan['hardware_boot']}")

    if plan.get("violations"):
        lines.append("")
        lines.append("Violations:")
        for violation in plan["violations"]:
            lines.append(f"  - {violation}")
    if plan.get("warnings"):
        lines.append("")
        lines.append("Warnings:")
        for warning in plan["warnings"]:
            lines.append(f"  - {warning}")
    lines.append("")
    lines.append(f"Plan SHA-256:       {plan['plan_sha256']}")
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="python3 -m tools.image.layout",
        description="Deterministic dry-run RAW / SD-card image layout planner (BH-DEL-003A).",
    )
    sub = parser.add_subparsers(dest="command", required=True)
    plan = sub.add_parser("plan", help="Plan an image layout without creating an image")
    plan.add_argument("--board", help="Board id from the unified board catalogue")
    plan.add_argument("--board-manifest", help="Explicit board manifest YAML path")
    plan.add_argument("--layout", required=True, choices=list(SUPPORTED_LAYOUTS), help="Image layout type")
    plan.add_argument("--product-manifest", help="Existing product-manifest.json to reuse artifact records")
    plan.add_argument("--artifacts-file", help="Dry-run artifact descriptor JSON")
    plan.add_argument("--artifact", action="append", default=[], help="NAME=PATH for an artifact (repeatable)")
    plan.add_argument("--artifact-sha256", action="append", default=[], help="NAME=HASH expected artifact hash (repeatable)")
    plan.add_argument("--format", choices=["text", "json"], default="text")
    plan.add_argument("--output", help="Write the JSON plan to this path")
    return parser


def _exit_code(plan: Dict[str, Any]) -> int:
    return 0 if plan["status"] == STATUS_PASS else 1


def main(argv: Optional[Iterable[str]] = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(list(argv) if argv is not None else None)
    repo_root = REPO_ROOT
    try:
        if args.board is None and args.board_manifest is None:
            raise ImageLayoutError("either --board or --board-manifest is required")
        expected_hashes: Dict[str, str] = {}
        for item in args.artifact_sha256:
            name, digest = parse_hash_arg(item)
            expected_hashes[name] = digest

        direct_artifacts: Dict[str, ArtifactSpec] = {}
        for item in args.artifact:
            spec = parse_artifact_arg(item, repo_root)
            if spec.name in direct_artifacts:
                raise ImageLayoutError(f"duplicate --artifact name '{spec.name}'")
            if spec.name in expected_hashes:
                spec = ArtifactSpec(
                    name=spec.name,
                    path=spec.path,
                    expected_sha256=expected_hashes.pop(spec.name),
                    expected_size=spec.expected_size,
                    source=spec.source,
                )
            direct_artifacts[spec.name] = spec
        if expected_hashes:
            missing = ", ".join(sorted(expected_hashes))
            raise ImageLayoutError(f"--artifact-sha256 names no supplied artifact: {missing}")

        plan = plan_from_inputs(
            layout_type=args.layout,
            board_id=args.board,
            board_manifest=args.board_manifest,
            product_manifest=args.product_manifest,
            artifacts_file=args.artifacts_file,
            artifacts=direct_artifacts,
            repo_root=repo_root,
        )
        if args.output:
            output_path = _resolve_path(args.output, repo_root)
            output_path.parent.mkdir(parents=True, exist_ok=True)
            output_path.write_text(json.dumps(plan, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        if args.format == "json":
            print(json.dumps(plan, indent=2, sort_keys=True))
        else:
            print(format_text(plan))
        return _exit_code(plan)
    except (ImageLayoutError, FileNotFoundError, OSError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
