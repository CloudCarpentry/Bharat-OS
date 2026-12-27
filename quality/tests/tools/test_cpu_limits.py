"""Every kernel table with one entry per CPU has the size that the build chose."""
import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
LIMIT = re.compile(r"^\s*#\s*define\s+(?:BHARAT_)?MAX_(?:CPUS|SUPPORTED_CORES)\b", re.MULTILINE)
OWNERS = {"core/kernel/include/bharat/cpu_limits.h", "core/kernel/include/bharat_config.h.in"}
KERNEL = ("core/kernel", "core/arch", "core/hal", "core/boot")


def test_the_kernel_has_one_limit_for_cpus():
    found = {path.relative_to(REPO_ROOT).as_posix()
             for top in KERNEL for path in (REPO_ROOT / top).rglob("*")
             if path.suffix in (".c", ".h", ".in", ".S")
             and LIMIT.search(path.read_text(encoding="utf-8", errors="replace"))}
    assert found == OWNERS
