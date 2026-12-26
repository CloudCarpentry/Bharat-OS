import argparse
from pathlib import Path


def _show_target(path: Path) -> int:
    from tools.build.target_resolver import resolve_yaml_target

    try:
        target = resolve_yaml_target(path)
    except (OSError, ValueError) as problem:
        print(f"ERROR: {problem}")
        return 1
    graph = target.source_metadata["resolved_service_graph"]
    print(f"{target.name}: {target.arch}, board {target.board}, "
          f"{target.userspace.runtime_model} runtime, started by {target.userspace.root_component}")
    for name in sorted(set(graph) - {"_metadata"}):
        print(f"  {name}: {graph[name]['state']}")
    return 0


def run(args):
    parser = argparse.ArgumentParser(
        prog="nirmaan resolve",
        description="Show what a target or an industry pack is made of. Nothing is built.",
        epilog="For a pack the exit code is 0 resolved, 1 refused, 3 blocked by unfinished parts.")
    which = parser.add_mutually_exclusive_group(required=True)
    which.add_argument("--target", type=Path, help="a file in delivery/targets")
    which.add_argument("--pack", type=Path, help="a file in delivery/packs")
    parser.add_argument("--output", type=Path, help="with --pack: also write the answer to this JSON file")
    chosen = parser.parse_args(args)
    if chosen.target:
        if chosen.output:
            parser.error("--output needs --pack")
        return _show_target(chosen.target)

    from tools.pack_resolver.__main__ import main as resolve_pack

    command = ["resolve", str(chosen.pack)]
    if chosen.output:
        command += ["--output", str(chosen.output)]
    return resolve_pack(command)
