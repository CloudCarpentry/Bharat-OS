"""Command line of the pack resolver.

Exit codes: 0 resolved, 1 refused (the pack is wrong), 2 the tool cannot run or the component
list is wrong, 3 blocked (the pack is right, but something it needs is unfinished).
"""

import argparse
import json
import sys
from pathlib import Path

import yaml

from tools.pack_resolver.registry import SECTIONS, BrokenList, load_registry
from tools.pack_resolver.resolver import (
    BLOCKED, PACKS, REFUSED, RESOLVED, load_pack, pack_files, resolve_pack,
)

EXIT_CODES = {RESOLVED: 0, REFUSED: 1, BLOCKED: 3}
CANNOT_RUN = 2
REPO_ROOT = Path(__file__).resolve().parents[2]


def _pack_id(path: Path, repo_root: Path) -> str | None:
    """The identifier that the file's place demands, or None outside delivery/packs."""
    try:
        return path.resolve().relative_to((repo_root / PACKS).resolve()).with_suffix("").as_posix()
    except ValueError:
        return None


def _resolve(path: Path, registry, repo_root: Path) -> dict:
    return resolve_pack(load_pack(path), registry, repo_root, _pack_id(path, repo_root))


def _print_answer(answer: dict) -> None:
    print(f"{answer['result']}: {answer['requested_pack']} ({answer['product']})")
    for reason in answer["refused_because"] + answer["blocked_because"]:
        print(f"  - {reason}")
    if answer["result"] == REFUSED:
        return
    for section in SECTIONS:
        names = [name + ("" if part["shown_by"] else " (not shown)")
                 for name, part in answer["included_components"].items()
                 if part["section"] == section]
        if names:
            print(f"  {section}: {', '.join(names)}")
    for name, reason in answer["optional_left_out"].items():
        print(f"  left out: {name} {reason}")
    print(f"  qualification: {answer['qualification']} (only a test run can change this)")


def resolve(args, registry) -> int:
    answer = _resolve(args.pack, registry, args.repo_root)
    text = json.dumps(answer, indent=2, sort_keys=True) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf-8")
    if args.format == "json":
        print(text, end="")
    else:
        _print_answer(answer)
    return EXIT_CODES[answer["result"]]


def check(args, registry) -> int:
    print(f"Component list: {len(registry.parts)} parts agree with the repository")
    refused = 0
    for path in pack_files(args.repo_root):
        answer = _resolve(path, registry, args.repo_root)
        refused += answer["result"] == REFUSED
        print(f"{answer['result']}: {_pack_id(path, args.repo_root)}")
        if answer["result"] == REFUSED:
            for reason in answer["refused_because"]:
                print(f"  - {reason}")
    return 1 if refused else 0


def list_parts(args, registry) -> int:
    for section in SECTIONS:
        print(f"{section}:")
        for part in sorted(registry.parts.values(), key=lambda part: part.id):
            if part.section == section:
                state = "" if part.exists else " (not written yet)"
                print(f"  {part.id}: {part.summary}{state}")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="python3 -m tools.pack_resolver", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT, help=argparse.SUPPRESS)
    commands = parser.add_subparsers(dest="command", required=True)
    one = commands.add_parser("resolve", help="say what one pack is made of, or why it is not possible")
    one.add_argument("pack", type=Path, help="for example delivery/packs/industrial/monitor.yaml")
    one.add_argument("--output", type=Path, help="also write the answer to this JSON file")
    one.add_argument("--format", choices=["text", "json"], default="text")
    one.set_defaults(run=resolve)
    commands.add_parser("check", help="check the component list and every pack; fails if one is refused"
                        ).set_defaults(run=check)
    commands.add_parser("list", help="list the parts that a pack can choose").set_defaults(run=list_parts)
    args = parser.parse_args(argv)
    try:
        return args.run(args, load_registry(args.repo_root))
    except BrokenList as problem:
        for error in problem.errors:
            print(f"ERROR: {error}", file=sys.stderr)
    except (OSError, ValueError, yaml.YAMLError) as problem:
        print(f"ERROR: {problem}", file=sys.stderr)
    return CANNOT_RUN


if __name__ == "__main__":
    sys.exit(main())
