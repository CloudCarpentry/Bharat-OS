import argparse
import subprocess
import sys
from pathlib import Path

def run(args):
    parser = argparse.ArgumentParser(prog="nirmaan verify", description="Verify composition or board qualifications")
    parser.add_argument("--target", help="Path to target YAML")
    parser.add_argument("--board", help="Board name or manifest path under platform/boards/")
    parser.add_argument("--all-boards", action="store_true", help="Validate all embedded board manifests")
    parser.add_argument("--profile", help="Workload or application profile")
    parsed_args = parser.parse_args(args)

    repo_root = Path(__file__).resolve().parent.parent.parent.parent

    # If --board or --all-boards requested (or no args provided)
    if parsed_args.all_boards or parsed_args.board or (not parsed_args.target and not parsed_args.board):
        validate_cmd = [sys.executable, str(repo_root / "tools" / "board" / "validate.py")]
        if parsed_args.board:
            validate_cmd.extend(["--board", parsed_args.board])
        else:
            validate_cmd.append("--all")
        if parsed_args.profile:
            validate_cmd.extend(["--profile", parsed_args.profile])
        return subprocess.run(validate_cmd).returncode

    return verify_target(parsed_args.target, repo_root)


def verify_target(target_path, repo_root):
    """Resolve and validate a target the way tools/build.py does before a build."""
    from tools.build.target_resolver import resolve_yaml_target
    from tools.build.validators import validate_resolved_target

    print(f"Verifying target {target_path}...")
    try:
        target = resolve_yaml_target(Path(target_path))
        validate_resolved_target(target, repo_root)
    except SystemExit as exc:  # the validators print the reason and exit
        return exc.code or 1
    except Exception as exc:
        print(f"[FAIL] {exc}")
        return 1
    print(f"[PASS] {target.name}: composition is valid. Nothing was built or run.")
    return 0
