"""Validation for complete boot-program images loaded into fixed RAM slots."""

from __future__ import annotations

import hashlib
import json
import re
import sys
from pathlib import Path
from typing import Any, Optional

from tools.build.elf_measurement import STATUS_BLOCKED, STATUS_FAIL, STATUS_PASS


_UINT64_MAX = (1 << 64) - 1


def _region_value(region: Any, name: str, default: Any = None) -> Any:
    if isinstance(region, dict):
        return region.get(name, default)
    return getattr(region, name, default)


def validate_boot_program_image(
    *,
    target_name: str,
    artifact_path: str | Path,
    region: Any,
    expected_size_bytes: Optional[int] = None,
    expected_sha256: Optional[str] = None,
) -> dict[str, Any]:
    """Measure and validate a complete image against its target-declared RAM slot."""
    path = Path(artifact_path)
    region_name = _region_value(region, "name", "boot-program")
    origin = _region_value(region, "origin")
    length = _region_value(region, "length")
    alignment = _region_value(region, "alignment")
    next_region = _region_value(region, "next_region")
    result: dict[str, Any] = {
        "status": STATUS_BLOCKED,
        "target": target_name,
        "artifact": path.name,
        "artifact_size_bytes": None,
        "artifact_sha256": None,
        "region_name": region_name,
        "region_origin": origin,
        "region_end": None,
        "available_region_bytes": length,
        "alignment_bytes": alignment,
        "aligned_artifact_bytes": None,
        "remaining_headroom_bytes": None,
        "overflow_bytes": None,
        "next_region": next_region,
        "violations": [],
    }

    if (
        isinstance(origin, bool)
        or not isinstance(origin, int)
        or isinstance(length, bool)
        or not isinstance(length, int)
        or isinstance(alignment, bool)
        or not isinstance(alignment, int)
        or origin < 0
        or length <= 0
        or alignment <= 0
        or alignment & (alignment - 1)
    ):
        result["violations"].append(
            f"{target_name}: boot image layout evidence is missing or invalid"
        )
        return result
    if origin > _UINT64_MAX - length:
        result["violations"].append(
            f"{target_name}: boot image region address arithmetic overflows"
        )
        return result
    result["region_end"] = origin + length

    if not path.is_file():
        result["violations"].append(
            f"{target_name}: required boot artifact is missing or not a regular file: {path}"
        )
        return result

    try:
        before = path.stat()
        digest = hashlib.sha256()
        measured_size = 0
        with path.open("rb") as stream:
            while chunk := stream.read(1024 * 1024):
                digest.update(chunk)
                measured_size += len(chunk)
        after = path.stat()
    except OSError as exc:
        result["violations"].append(
            f"{target_name}: cannot read boot artifact {path}: {exc}"
        )
        return result

    sha256 = digest.hexdigest()
    result["artifact_size_bytes"] = measured_size
    result["artifact_sha256"] = sha256

    if before.st_size != measured_size or after.st_size != measured_size or (
        before.st_mtime_ns != after.st_mtime_ns
    ):
        result["violations"].append(
            f"{target_name}: boot artifact changed while being validated: {path.name}"
        )
        return result
    if measured_size == 0:
        result["violations"].append(
            f"{target_name}: boot artifact is empty: {path.name}"
        )
        result["status"] = STATUS_FAIL
        return result
    if expected_size_bytes is not None and measured_size != expected_size_bytes:
        result["violations"].append(
            f"{target_name}: stale boot artifact size for {path.name}: "
            f"expected {expected_size_bytes}, found {measured_size}"
        )
        result["status"] = STATUS_FAIL
        return result
    if expected_sha256 is not None and sha256 != expected_sha256:
        result["violations"].append(
            f"{target_name}: stale boot artifact hash for {path.name}: "
            f"expected {expected_sha256}, found {sha256}"
        )
        result["status"] = STATUS_FAIL
        return result

    aligned_size = (measured_size + alignment - 1) & ~(alignment - 1)
    result["aligned_artifact_bytes"] = aligned_size
    result["remaining_headroom_bytes"] = max(0, length - aligned_size)
    result["overflow_bytes"] = max(0, aligned_size - length)
    if aligned_size > length:
        boundary = (
            f" and would overlap {next_region} at 0x{origin + length:x}"
            if next_region
            else ""
        )
        result["violations"].append(
            f"{target_name}: boot artifact {path.name} is {measured_size} bytes "
            f"({aligned_size} bytes after {alignment}-byte alignment), exceeding "
            f"the {length}-byte {region_name} slot by {aligned_size - length} bytes"
            f"{boundary}"
        )
        result["status"] = STATUS_FAIL
        return result

    result["status"] = STATUS_PASS
    return result


def validate_run_manifest_boot_image(manifest: dict[str, Any]) -> Optional[dict[str, Any]]:
    """Revalidate a packaged boot artifact against its recorded size and digest."""
    expected = manifest.get("boot_image_validation")
    if expected is None:
        return None
    if not isinstance(expected, dict):
        return {
            "status": STATUS_BLOCKED,
            "target": manifest.get("target_name", "unknown"),
            "artifact": "init_module",
            "violations": ["boot_image_validation must be an object"],
        }
    artifacts = manifest.get("artifacts", {})
    artifact_path = artifacts.get("init_module") if isinstance(artifacts, dict) else None
    if not isinstance(artifact_path, str) or not artifact_path:
        return {
            "status": STATUS_BLOCKED,
            "target": manifest.get("target_name", "unknown"),
            "artifact": "init_module",
            "violations": ["run manifest does not identify its validated init_module artifact"],
        }
    region = expected.get("region")
    if not isinstance(region, dict):
        return {
            "status": STATUS_BLOCKED,
            "target": manifest.get("target_name", "unknown"),
            "artifact": Path(artifact_path).name,
            "violations": ["run manifest boot image region evidence is missing"],
        }
    expected_size = expected.get("artifact_size_bytes")
    expected_sha256 = expected.get("artifact_sha256")
    if (
        expected.get("status") != STATUS_PASS
        or isinstance(expected_size, bool)
        or not isinstance(expected_size, int)
        or expected_size <= 0
        or not isinstance(expected_sha256, str)
        or not re.fullmatch(r"[0-9a-f]{64}", expected_sha256)
    ):
        return {
            "status": STATUS_BLOCKED,
            "target": manifest.get("target_name", "unknown"),
            "artifact": Path(artifact_path).name,
            "violations": ["run manifest boot image validation evidence is incomplete or invalid"],
        }
    result = validate_boot_program_image(
        target_name=str(manifest.get("target_name", "unknown")),
        artifact_path=artifact_path,
        region=region,
        expected_size_bytes=expected_size,
        expected_sha256=expected_sha256,
    )
    return result


def boot_image_summary(manifest: dict[str, Any]) -> Optional[str]:
    """One line for a CI summary, or None if the target has no fixed slot."""
    evidence = manifest.get("boot_image_validation")
    if not isinstance(evidence, dict):
        return None
    size = evidence.get("artifact_size_bytes")
    length = evidence.get("available_region_bytes")
    if not isinstance(size, int) or not isinstance(length, int):
        return f"- {evidence.get('target')}: boot image size is unknown"
    line = f"- {evidence.get('target')}: boot image {size:,} of {length:,} bytes, {length - size:,} left"
    if evidence.get("remaining_headroom_bytes") == 0:
        line += " (less than one aligned block)"
    return line


def main(paths: list[str]) -> int:
    for path in paths:
        if not Path(path).is_file():
            continue  # the build failed before it wrote one
        line = boot_image_summary(json.loads(Path(path).read_text(encoding="utf-8")))
        if line:
            print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
