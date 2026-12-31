"""CLI for a human-readable and JSON product resource report."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Optional

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build.resource_reporting import (
    ResourceReportError,
    build_product_resource_report,
    format_resource_markdown,
)


def _nonnegative(value: str) -> int:
    parsed = int(value)
    if parsed < 0:
        raise argparse.ArgumentTypeError("threshold must be non-negative")
    return parsed


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Summarize measured footprint and configured product resource evidence."
    )
    parser.add_argument("--footprint-report", type=Path, required=True)
    parser.add_argument("--run-manifest", type=Path, required=True)
    parser.add_argument("--target-yaml", type=Path, required=True)
    parser.add_argument(
        "--low-ram-headroom-bytes",
        type=_nonnegative,
        help="Emit a warning at or below this explicitly supplied RAM headroom",
    )
    parser.add_argument(
        "--low-flash-headroom-bytes",
        type=_nonnegative,
        help="Emit a warning at or below this explicitly supplied Flash headroom",
    )
    parser.add_argument(
        "--low-boot-headroom-bytes",
        type=_nonnegative,
        help="Emit a warning at or below this explicitly supplied boot-slot headroom",
    )
    parser.add_argument("--format", choices=("markdown", "json"), default="markdown")
    return parser


def main(argv: Optional[list[str]] = None) -> int:
    args = _parser().parse_args(argv)
    try:
        report = build_product_resource_report(
            args.footprint_report,
            args.run_manifest,
            args.target_yaml,
            low_ram_headroom_bytes=args.low_ram_headroom_bytes,
            low_flash_headroom_bytes=args.low_flash_headroom_bytes,
            low_boot_headroom_bytes=args.low_boot_headroom_bytes,
        )
    except ResourceReportError as exc:
        report = {
            "schema_version": 1,
            "status": "BLOCKED",
            "blocked": [str(exc)],
        }
    if args.format == "json":
        sys.stdout.write(json.dumps(report, indent=2, sort_keys=True) + "\n")
    else:
        if report["status"] == "BLOCKED":
            sys.stdout.write("Status: BLOCKED\n")
            for reason in report.get("blocked", []):
                sys.stdout.write(f"BLOCKED: {reason}\n")
        else:
            sys.stdout.write(format_resource_markdown(report))
    if report["status"] == "BLOCKED":
        return 2
    return 1 if report["status"] == "FAIL" else 0


if __name__ == "__main__":
    raise SystemExit(main())
