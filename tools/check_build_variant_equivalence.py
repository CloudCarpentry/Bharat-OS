#!/usr/bin/env python3
"""Fail unless two resolved build configurations differ only in instrumentation."""

import argparse
import json
from pathlib import Path
from typing import Any

ALLOWED_INSTRUMENTATION = {
    "variant", "assertions", "symbols", "optimization", "tracing",
    "test_hooks", "poisoning", "invariant_checking",
}

_MISSING = object()


def values_equal(left: Any, right: Any) -> bool:
    if isinstance(left, bool) or isinstance(right, bool):
        return isinstance(left, bool) and isinstance(right, bool) and left == right
    if isinstance(left, dict) and isinstance(right, dict):
        return left.keys() == right.keys() and all(values_equal(left[key], right[key]) for key in left)
    if isinstance(left, list) and isinstance(right, list):
        return len(left) == len(right) and all(values_equal(a, b) for a, b in zip(left, right))
    if isinstance(left, (int, float)) and isinstance(right, (int, float)):
        return left == right
    return type(left) is type(right) and left == right


def load(path: Path) -> dict[str, Any]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"cannot read {path}: {error}") from error
    if not isinstance(data, dict):
        raise ValueError(f"{path}: root JSON value must be an object")
    schema_version = data.get("schema_version")
    if type(schema_version) is not int or schema_version != 1:
        raise ValueError(f"{path}: unsupported schema_version")
    if not isinstance(data.get("functional"), dict) or not isinstance(data.get("instrumentation"), dict):
        raise ValueError(f"{path}: functional and instrumentation objects are required")
    unknown = set(data["instrumentation"]) - ALLOWED_INSTRUMENTATION
    if unknown:
        raise ValueError(f"{path}: non-whitelisted instrumentation keys: {', '.join(sorted(unknown))}")
    return data


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("debug_config", type=Path)
    parser.add_argument("release_config", type=Path)
    args = parser.parse_args()
    try:
        left, right = load(args.debug_config), load(args.release_config)
    except ValueError as error:
        parser.error(str(error))
    keys = sorted(set(left["functional"]) | set(right["functional"]))
    changed = [
        key
        for key in keys
        if not values_equal(
            left["functional"].get(key, _MISSING),
            right["functional"].get(key, _MISSING),
        )
    ]
    if changed:
        print(json.dumps({"equivalent": False, "unexpected_functional_differences": changed}, sort_keys=True))
        return 1
    print(json.dumps({"equivalent": True, "allowed_difference_class": "instrumentation"}, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
