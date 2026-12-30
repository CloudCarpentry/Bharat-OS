"""Nirmaan CLI command: `nirmaan image plan` (BH-DEL-003A)."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from tools.image.layout import ImageLayoutError, main as planner_main

REPO_ROOT = Path(__file__).resolve().parents[3]


def run(args) -> int:
    parser = argparse.ArgumentParser(
        prog="nirmaan image",
        description="Dry-run RAW and SD-card image layout planning.",
    )
    sub = parser.add_subparsers(dest="subcommand", required=True)
    p_plan = sub.add_parser("plan", help="Plan an image layout without creating or flashing an image")
    p_plan.add_argument("--board", help="Board id from the unified board catalogue")
    p_plan.add_argument("--board-manifest", help="Explicit board manifest YAML path")
    p_plan.add_argument("--layout", required=True, choices=["raw", "sd_card"])
    p_plan.add_argument("--product-manifest", help="Existing product-manifest.json to reuse artifact records")
    p_plan.add_argument("--artifacts-file", help="Dry-run artifact descriptor JSON")
    p_plan.add_argument("--artifact", action="append", default=[], help="NAME=PATH for an artifact (repeatable)")
    p_plan.add_argument("--artifact-sha256", action="append", default=[], help="NAME=HASH expected artifact hash (repeatable)")
    p_plan.add_argument("--format", choices=["text", "json"], default="text")
    p_plan.add_argument("--output", help="Write the JSON plan to this path")

    parsed = parser.parse_args(args)
    if parsed.subcommand != "plan":
        print(f"ERROR: unknown image subcommand '{parsed.subcommand}'", file=sys.stderr)
        return 2

    forwarded: list[str] = ["plan"]
    for flag, value in (
        ("--board", parsed.board),
        ("--board-manifest", parsed.board_manifest),
        ("--layout", parsed.layout),
        ("--product-manifest", parsed.product_manifest),
        ("--artifacts-file", parsed.artifacts_file),
        ("--format", parsed.format),
        ("--output", parsed.output),
    ):
        if value is not None:
            forwarded.extend([flag, value])
    for item in parsed.artifact:
        forwarded.extend(["--artifact", item])
    for item in parsed.artifact_sha256:
        forwarded.extend(["--artifact-sha256", item])

    try:
        return planner_main(forwarded)
    except ImageLayoutError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
