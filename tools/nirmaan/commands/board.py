"""Nirmaan CLI command: `nirmaan board {list,info,validate}` (BH-HWP-001D)."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from tools.board.catalogue import QUALIFICATION_STATUSES, DuplicateBoardError, load_board_catalogue
from tools.board.validate import STATUS_TAGS

REPO_ROOT = Path(__file__).resolve().parents[3]


def _format_size_kib(kib: int | None) -> str:
    if kib is None:
        return "unknown"
    if kib >= 1024 and kib % 1024 == 0:
        return f"{kib // 1024} MiB"
    return f"{kib} KiB"


def _cmd_list(args, catalogue) -> int:
    boards = catalogue.list_boards(
        arch=args.arch,
        memory_model=args.memory_model,
        status=args.status,
        simulator=args.simulator,
    )
    if args.format == "json":
        payload = {"boards": [b.to_dict() for b in boards], "count": len(boards)}
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0

    if not boards:
        print("No boards matched the requested filter.")
        return 0

    header = f"{'BOARD ID':<22} {'ARCH':<14} {'MEMORY':<20} {'RAM':<10} {'SIMULATORS':<13} {'QUALIFICATION'}"
    print(header)
    print("-" * len(header))
    for b in boards:
        archs = ",".join(b.architectures)
        mems = ",".join(b.supported_memory_models)
        sims = ",".join(b.supported_simulators) or "none"
        print(f"{b.board_id:<22} {archs:<14} {mems:<20} {_format_size_kib(b.ram_kib):<10} {sims:<13} {b.qualification_status}")
    return 0


def _cmd_info(args, catalogue) -> int:
    entry = catalogue.get(args.board_id)
    if entry is None:
        print(f"ERROR: Unknown board '{args.board_id}'. Run 'nirmaan board list' to see available boards.", file=sys.stderr)
        return 1

    if args.format == "json":
        print(json.dumps(entry.to_dict(), indent=2, sort_keys=True))
        return 0

    print(f"Board:                 {entry.board_id} ({entry.display_name})")
    if entry.aliases:
        print(f"Aliases:               {', '.join(entry.aliases)}")
    print(f"Architecture:          {', '.join(entry.architectures)}" + (f" (manifest: {entry.manifest_architecture})" if entry.manifest_architecture else ""))
    print(f"CPU / SoC:             {entry.cpu} ({entry.cpu_family}) / {entry.soc}")
    print(f"Available CPUs:        {entry.available_cpus}")
    print(f"Memory Protection:     {', '.join(entry.supported_memory_models)}")
    print(f"RAM / Flash:           {_format_size_kib(entry.ram_kib)} / {_format_size_kib(entry.flash_kib)}")
    print(f"Boot Protocol:         {', '.join(entry.boot_protocols) or 'unspecified'}")
    print(f"Firmware Requirements: {', '.join(entry.firmware_requirements) or 'none'}")
    print(f"Hardware Capabilities: {', '.join(entry.hardware_capabilities) or 'none'}")
    print(f"Simulators:            {', '.join(entry.supported_simulators) or 'none'} (simulated={entry.simulated})")
    print(f"Image Formats:         {', '.join(entry.supported_image_formats)}")
    print(f"Qualification Status:  {entry.qualification_status}")
    for ev in entry.qualification_evidence:
        print(f"  Evidence:            {ev}")
    if entry.manifest_path:
        print(f"Board Manifest:        {entry.manifest_path}")
    print(f"Target Configs ({len(entry.target_configs)}):")
    for cfg in entry.target_configs[:10]:
        print(f"  - {cfg}")
    if len(entry.target_configs) > 10:
        print(f"  ... (+{len(entry.target_configs) - 10} more)")
    return 0


def _cmd_validate(args, catalogue) -> int:
    elf_path = Path(args.elf) if args.elf else None
    ok, results = catalogue.validate_board(args.board_id, elf_path=elf_path, profile=args.profile)
    if args.format == "json":
        payload = {
            "board": args.board_id,
            "passed": ok,
            "checks": [
                {
                    "name": name,
                    "status": "PASS" if passed is True else ("FAIL" if passed is False else "NOT_RUN"),
                    "detail": detail,
                }
                for name, passed, detail in results
            ],
        }
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 0 if ok else 1

    for name, passed, detail in results:
        print(f"{STATUS_TAGS[passed]} {name:<42} : {detail}")
    return 0 if ok else 1


def run(args) -> int:
    parser = argparse.ArgumentParser(
        prog="nirmaan board",
        description="Inspect and validate the Bharat-OS Unified Board Catalogue.",
    )
    sub = parser.add_subparsers(dest="subcommand", required=True)

    p_list = sub.add_parser("list", help="List discovered boards")
    p_list.add_argument("--arch", help="Filter by architecture (e.g. arm64, x86_64, arm32, riscv64, riscv32)")
    p_list.add_argument("--memory-model", help="Filter by memory model (MMU_FULL, MMU_LITE, MPU_ONLY, PMP_ONLY)")
    p_list.add_argument("--status", choices=QUALIFICATION_STATUSES, help="Filter by qualification status")
    p_list.add_argument("--simulator", help="Filter by simulator backend (qemu, renode)")
    p_list.add_argument("--format", choices=["text", "json"], default="text")

    p_info = sub.add_parser("info", help="Show detailed metadata for a board")
    p_info.add_argument("board_id", help="Board identifier or alias")
    p_info.add_argument("--format", choices=["text", "json"], default="text")

    p_val = sub.add_parser("validate", help="Validate a board manifest or catalogue entry")
    p_val.add_argument("board_id", help="Board identifier or alias")
    p_val.add_argument("--elf", help="Optional ELF binary path for image qualification")
    p_val.add_argument("--profile", help="Optional target profile")
    p_val.add_argument("--format", choices=["text", "json"], default="text")

    p_qual = sub.add_parser("qualify", help="Run bounded board qualification with emulator evidence")
    from tools.board.qualify import add_cli_arguments

    add_cli_arguments(p_qual)

    parsed = parser.parse_args(args)
    try:
        catalogue = load_board_catalogue(REPO_ROOT)
    except (DuplicateBoardError, OSError, ValueError) as exc:
        print(f"ERROR: Failed to load board catalogue: {exc}", file=sys.stderr)
        return 2

    if parsed.subcommand == "list":
        return _cmd_list(parsed, catalogue)
    if parsed.subcommand == "info":
        return _cmd_info(parsed, catalogue)
    if parsed.subcommand == "qualify":
        from tools.board.qualify import run_qualification

        return run_qualification(parsed, catalogue)
    return _cmd_validate(parsed, catalogue)
