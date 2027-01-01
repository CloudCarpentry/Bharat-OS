import argparse
import subprocess
import sys

from tools.nirmaan.commands.build import map_target


def run(args):
    parser = argparse.ArgumentParser(prog="nirmaan package")
    parser.add_argument("--target", required=True, help="Target shortcut or path to target YAML")
    parsed_args = parser.parse_args(args)

    command = [
        sys.executable,
        "tools/build.py",
        "package",
        "--target-yaml",
        map_target(parsed_args.target),
    ]
    return subprocess.run(command).returncode
