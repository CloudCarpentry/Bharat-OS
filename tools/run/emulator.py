"""Chooses the QEMU that has the board of a target.

The one on PATH goes first. tools/environment/build_qemu_arm.sh installs a newer one beside
it on hosts whose QEMU is too old for the board.
"""

import functools
import os
import shutil
import subprocess
from pathlib import Path
from typing import List, Optional


def own_directory() -> Path:
    base = os.environ.get("BHARAT_QEMU_DIR")
    return (Path(base) if base else Path.home() / ".local/opt/bharat-qemu") / "bin"


def candidates(name: str) -> List[str]:
    own = shutil.which(name, path=str(own_directory()))
    return [path for path in (shutil.which(name), own) if path]


@functools.lru_cache(maxsize=None)
def machines(emulator: str) -> frozenset:
    listing = subprocess.run([emulator, "-machine", "help"], capture_output=True, text=True).stdout
    return frozenset(line.split(" ")[0] for line in listing.splitlines()[1:])


def find_emulator(name: str, machine: Optional[str]) -> Optional[str]:
    """The path of an emulator with the board, or None. machine is as after -machine."""
    board = (machine or "").split(",")[0]
    return next((path for path in candidates(name) if not board or board in machines(path)), None)
