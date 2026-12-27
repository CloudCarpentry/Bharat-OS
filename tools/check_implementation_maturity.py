#!/usr/bin/env python3
"""Fail-closed implementation-maturity gate for build targets."""

import argparse
import json
from pathlib import Path, PureWindowsPath
import sys

MATURITIES = {"REAL", "PARTIAL", "TEST_ONLY", "STUB", "UNSUPPORTED"}
PRODUCTION_PROFILES = {"RELEASE", "HARDENED"}
PRODUCTION_FORBIDDEN = {"TEST_ONLY", "STUB"}
ENTRY_FIELDS = {"id", "maturity", "sources", "evidence"}
ROOT_FIELDS = {"schema_version", "implementations"}


def _validate_manifest(data: object) -> dict:
    if not isinstance(data, dict):
        raise ValueError("manifest root must be a JSON object")
    missing_root = ROOT_FIELDS - set(data)
    if missing_root:
        raise ValueError(f"manifest missing required fields: {', '.join(sorted(missing_root))}")
    unknown_root = set(data) - ROOT_FIELDS
    if unknown_root:
        raise ValueError(f"manifest contains unknown fields: {', '.join(sorted(unknown_root))}")
    version = data["schema_version"]
    if isinstance(version, bool) or not isinstance(version, int) or version != 1:
        raise ValueError("schema_version must be integer 1")
    implementations = data["implementations"]
    if not isinstance(implementations, list):
        raise ValueError("implementations must be an array")
    # The authoritative schema (interface/contracts/implementation_maturity.schema.json)
    # requires minItems: 1, so an empty inventory is not valid evidence.
    if not implementations:
        raise ValueError("implementations must be a non-empty array")
    seen = set()
    for index, entry in enumerate(implementations):
        if not isinstance(entry, dict):
            raise ValueError(f"implementations[{index}] must be an object")
        missing = ENTRY_FIELDS - set(entry)
        if missing:
            raise ValueError(f"implementations[{index}] missing: {', '.join(sorted(missing))}")
        unknown = set(entry) - ENTRY_FIELDS
        if unknown:
            raise ValueError(
                f"implementations[{index}] contains unknown fields: {', '.join(sorted(unknown))}")
        identifier = entry["id"]
        if not isinstance(identifier, str) or not identifier.strip():
            raise ValueError(f"implementations[{index}]: id must be a non-empty string")
        if identifier in seen:
            raise ValueError(f"duplicate implementation id: {identifier}")
        seen.add(identifier)
        maturity = entry["maturity"]
        if not isinstance(maturity, str) or maturity not in MATURITIES:
            raise ValueError(f"{identifier}: invalid maturity {maturity!r}")
        sources = entry["sources"]
        if not isinstance(sources, list) or not sources:
            raise ValueError(f"{identifier}: sources must be a non-empty array")
        for source_index, source in enumerate(sources):
            if not isinstance(source, str) or not source.strip():
                raise ValueError(
                    f"{identifier}: sources[{source_index}] must be a non-empty string")
        evidence = entry["evidence"]
        if not isinstance(evidence, str) or not evidence.strip():
            raise ValueError(f"{identifier}: evidence must be non-empty")
    return data


def load_manifest(path: Path) -> dict:
    try:
        raw = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        raise ValueError(f"cannot load manifest: {exc}") from exc
    try:
        data = json.loads(raw)
    except (json.JSONDecodeError, RecursionError) as exc:
        raise ValueError(f"cannot load manifest: {exc}") from exc
    return _validate_manifest(data)


def _source_error(entry_id: str, source: str, repo_root: Path) -> str | None:
    relative = Path(source)
    if relative.is_absolute() or PureWindowsPath(source).is_absolute():
        return f"{entry_id}: declared source must not be an absolute path: {source}"
    try:
        resolved = (repo_root / relative).resolve()
    except (OSError, RuntimeError) as exc:
        return f"{entry_id}: cannot resolve declared source {source}: {exc}"
    try:
        resolved.relative_to(repo_root)
    except ValueError:
        return f"{entry_id}: declared source escapes repository root: {source}"
    if not resolved.exists():
        return f"{entry_id}: declared source does not exist: {source}"
    return None


def check_manifest(data: dict, profile: str, allowed: set[str], repo_root: Path) -> list[str]:
    errors = []
    profile = profile.upper()
    if profile not in PRODUCTION_PROFILES | {"DEVELOPMENT", "DEBUG"}:
        return [f"unknown build profile {profile!r}"]
    try:
        _validate_manifest(data)
    except ValueError as exc:
        return [str(exc)]
    try:
        root = Path(repo_root).resolve()
    except (OSError, RuntimeError) as exc:
        return [f"cannot resolve repository root: {exc}"]
    for entry in data["implementations"]:
        maturity = entry["maturity"]
        for source in entry["sources"]:
            error = _source_error(entry["id"], source, root)
            if error:
                errors.append(error)
        if profile in PRODUCTION_PROFILES and maturity in PRODUCTION_FORBIDDEN:
            errors.append(f"{entry['id']}: {maturity} is forbidden for {profile}")
        elif profile not in PRODUCTION_PROFILES and maturity in PRODUCTION_FORBIDDEN and maturity not in allowed:
            errors.append(f"{entry['id']}: {maturity} requires explicit target allowance for {profile}")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, default=Path("interface/contracts/implementation_maturity.json"))
    parser.add_argument("--profile", required=True, choices=["RELEASE", "HARDENED", "DEVELOPMENT", "DEBUG"])
    parser.add_argument("--allow", action="append", default=[], choices=sorted(PRODUCTION_FORBIDDEN),
                        help="Explicit non-production allowance; repeat as needed")
    parser.add_argument("--repo-root", type=Path, default=Path.cwd())
    args = parser.parse_args()
    try:
        data = load_manifest(args.manifest)
        errors = check_manifest(data, args.profile, set(args.allow), args.repo_root)
    except ValueError as exc:
        print(f"ERROR: {exc}")
        return 2
    for error in errors:
        print(f"ERROR: {error}")
    if errors:
        print(f"FAILED: implementation maturity gate found {len(errors)} error(s)")
        return 1
    print(f"PASSED: {len(data['implementations'])} implementation declarations checked for {args.profile}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
