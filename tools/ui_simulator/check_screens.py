#!/usr/bin/env python3
"""Compares the screens of the simulator with the approved ones.

    check_screens.py --simulator PATH --output DIR            compare, exit code 1 on a difference
    check_screens.py --simulator PATH --output DIR --update   approve the screens as they are now

The approved screens are kept as checksums in quality/tests/ui/screens.json. All pictures are
written to the output directory: look at them before you use --update.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Dict, List

APPROVED = Path(__file__).resolve().parents[2] / "quality" / "tests" / "ui" / "screens.json"
SCREENS = ("splash", "home", "system", "devices", "diagnostics", "settings", "recovery")


def wanted() -> Dict[str, List[str]]:
    """File names without .png, with the options that draw them."""
    result = {}
    for profile in ("desktop", "qemu", "mobile", "wearable", "industrial", "automotive"):
        for screen in SCREENS:
            result[f"{profile}-{screen}"] = ["--profile", profile, "--screen", screen]
    for theme in ("light", "high-contrast", "monochrome"):
        for screen in ("splash", "home", "settings", "recovery"):
            result[f"qemu-{screen}-{theme}"] = ["--profile", "qemu", "--theme", theme, "--screen", screen]
    for profile in ("industrial", "wearable", "automotive"):
        result[f"{profile}-home-unavailable"] = ["--profile", profile, "--scenario", "unavailable"]
        result[f"{profile}-recovery-failed"] = ["--profile", profile, "--scenario", "failed"]
        result[f"{profile}-devices-degraded"] = [
            "--profile", profile, "--scenario", "degraded", "--screen", "devices"]
    for theme in ("dark", "light", "high-contrast", "monochrome"):
        result[f"qemu-menu-{theme}"] = ["--profile", "qemu", "--theme", theme, "--menu"]
    result["desktop-menu"] = ["--profile", "desktop", "--menu"]
    result["industrial-home-rotated"] = ["--profile", "industrial", "--rotate", "--screen", "home"]
    for screen in ("splash", "home", "diagnostics"):
        result[f"tiny-{screen}"] = ["--profile", "tiny", "--screen", screen]
    result["tiny-recovery-failed"] = ["--profile", "tiny", "--scenario", "failed"]
    return result


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--simulator", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--update", action="store_true")
    args = parser.parse_args(argv)
    args.output.mkdir(parents=True, exist_ok=True)

    def draw(item) -> str:
        name, options = item
        path = args.output / f"{name}.png"
        path.unlink(missing_ok=True)
        subprocess.run([str(args.simulator), *options, "--capture", str(path)], check=True, timeout=60)
        # The simulator does not compress, so the same pixels always give the same file.
        return hashlib.sha256(path.read_bytes()).hexdigest()

    screens = wanted()
    try:
        with ThreadPoolExecutor(4) as pool:
            found = dict(zip(screens, pool.map(draw, screens.items())))
    except (OSError, subprocess.SubprocessError) as error:
        print(f"[FAIL] {error}", file=sys.stderr)
        return 1

    if args.update:
        APPROVED.write_text(json.dumps(found, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
        print(f"Approved {len(found)} screens from {args.output}")
        return 0
    approved = json.loads(APPROVED.read_text(encoding="utf-8"))
    different = sorted(name for name in found.keys() | approved.keys() if found.get(name) != approved.get(name))
    for name in different:
        print(f"[FAIL] {name} changed, see {args.output / (name + '.png')}")
    if not different:
        print(f"[PASS] {len(found)} screens are as approved.")
    return 1 if different else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
