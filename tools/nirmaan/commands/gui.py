"""./nirmaan gui [test] [simulator options]: the shell in a window on this computer."""
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SOURCE = REPO_ROOT / "tools" / "ui_simulator"
BUILD = REPO_ROOT / "build" / "ui_simulator"


def simulator_path() -> Path:
    path = BUILD / "bharat_ui_simulator"
    return path.with_suffix(".exe") if sys.platform == "win32" else path


def run(args):
    generator = [] if (BUILD / "CMakeCache.txt").is_file() else ["-G", "Ninja"]
    steps = [["cmake", *generator, "-S", str(SOURCE), "-B", str(BUILD)], ["cmake", "--build", str(BUILD)]]
    if args[:1] == ["test"]:
        steps.append(["ctest", "--test-dir", str(BUILD), "--output-on-failure"])
    else:
        steps.append([str(simulator_path()), *args])
    for step in steps:
        # The build is only interesting when it fails.
        quiet = step is not steps[-1]
        try:
            result = subprocess.run(step, stdout=subprocess.PIPE if quiet else None, text=True)
        except FileNotFoundError:
            print(f"[Nirmaan] {step[0]} is not installed. Run ./nirmaan doctor.")
            return 1
        if result.returncode != 0:
            print(result.stdout or "", end="")
            return result.returncode
    return 0
