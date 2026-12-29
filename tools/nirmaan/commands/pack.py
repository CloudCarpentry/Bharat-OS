"""Nirmaan CLI command: `nirmaan pack {list,info,validate}` (BH-DEL-001)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from tools.pack_resolver.compat import list_packs, validate_pack_for_board
from tools.pack_resolver.registry import BrokenList
from tools.pack_resolver.resolver import BLOCKED, REFUSED, RESOLVED

REPO_ROOT = Path(__file__).resolve().parents[3]
EXIT_CODES = {RESOLVED: 0, REFUSED: 1, BLOCKED: 3}


def _cmd_list(args) -> int:
    packs = list_packs(repo_root=REPO_ROOT, industry=args.industry, status=args.status)
    if args.format == "json":
        print(json.dumps({"packs": packs, "count": len(packs)}, indent=2, sort_keys=True))
        return 0

    if not packs:
        print("No product packs matched the requested filter.")
        return 0

    header = f"{'PACK':<28} {'STATUS':<10} {'BOARD':<20} {'ARCH':<9} {'MEMORY':<10} {'RUNTIME'}"
    print(header)
    print("-" * len(header))
    for p in packs:
        print(f"{p['pack']:<28} {p['result']:<10} {p['board']:<20} {p['architecture']:<9} {p['memory_model']:<10} {p['runtime_model']}")
    return 0


def _cmd_info(args) -> int:
    report = validate_pack_for_board(args.pack, repo_root=REPO_ROOT)
    if args.format == "json":
        print(json.dumps(report, indent=2, sort_keys=True))
        return 0

    print(f"Product:     {report['pack']} ({report['product']})")
    print(f"Board:       {report['board']} ({report['architecture']}, {report['board_qualification_status']})")
    print(f"Profiles:    memory={report['memory_model']}, runtime={report['runtime_model']}, execution={report['execution_profile']}, personality={report['personality']}")
    print(f"Status:      {report['result']}")
    resolution = report.get("resolution", {})
    included = resolution.get("included_components", {})
    if included:
        print(f"Included ({len(included)}): {', '.join(sorted(included))}")
    excluded = resolution.get("excluded_components", [])
    if excluded:
        print(f"Excluded ({len(excluded)}): {', '.join(excluded)}")
    if report["refused_because"]:
        print("Refused because:")
        for r in report["refused_because"]:
            print(f"  - {r}")
    if report["blocked_because"]:
        print("Blocked because:")
        for b in report["blocked_because"]:
            print(f"  - {b}")
    return 0


def _cmd_validate(args) -> int:
    report = validate_pack_for_board(
        args.pack,
        board_id=args.board,
        repo_root=REPO_ROOT,
        memory_override=args.memory,
    )
    if args.format == "json":
        print(json.dumps(report, indent=2, sort_keys=True))
        return EXIT_CODES.get(report["result"], 2)

    print(f"Product: {report['pack']}")
    print(f"Board:   {report['board']} ({report['board_qualification_status']})")
    print(f"Status:  {report['result']}")
    if report["refused_because"]:
        print("Refused:")
        for reason in report["refused_because"]:
            print(f"  - {reason}")
    if report["blocked_because"]:
        print("Missing / Blockers:")
        for reason in report["blocked_because"]:
            print(f"  - {reason}")
    if report["result"] != RESOLVED:
        print("No production-ready image generated.")
    else:
        print("Compatibility checks passed; pack is RESOLVED for this board.")
    return EXIT_CODES.get(report["result"], 2)


def run(args) -> int:
    parser = argparse.ArgumentParser(
        prog="nirmaan pack",
        description="Inspect product packs and validate board-pack compatibility.",
        epilog="Exit codes for validate: 0 RESOLVED, 1 REFUSED, 3 BLOCKED, 2 tool error.",
    )
    sub = parser.add_subparsers(dest="subcommand", required=True)

    p_list = sub.add_parser("list", help="List available product packs")
    p_list.add_argument("--industry", help="Filter by industry directory (e.g. industrial, automotive, mobile)")
    p_list.add_argument("--status", choices=[RESOLVED, BLOCKED, REFUSED], help="Filter by resolution status")
    p_list.add_argument("--format", choices=["text", "json"], default="text")

    p_info = sub.add_parser("info", help="Show detailed metadata and components of a pack")
    p_info.add_argument("pack", help="Pack ID (e.g. industrial/monitor) or YAML path")
    p_info.add_argument("--format", choices=["text", "json"], default="text")

    p_val = sub.add_parser("validate", help="Check compatibility between a pack and a board")
    p_val.add_argument("pack", help="Pack ID (e.g. industrial/monitor) or YAML path")
    p_val.add_argument("--board", help="Target board ID or alias from the unified board catalogue")
    p_val.add_argument("--memory", choices=["MMU_FULL", "MMU_LITE", "MPU_ONLY", "PMP_ONLY"], help="Override memory model")
    p_val.add_argument("--format", choices=["text", "json"], default="text")

    parsed = parser.parse_args(args)
    try:
        if parsed.subcommand == "list":
            return _cmd_list(parsed)
        if parsed.subcommand == "info":
            return _cmd_info(parsed)
        return _cmd_validate(parsed)
    except (FileNotFoundError, BrokenList, OSError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
