"""The public and kernel capability-right headers must stay in step."""

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
UAPI = ROOT / "interface/include/bharat/uapi/capability/rights.h"
KERNEL = ROOT / "core/kernel/include/capability.h"
POLICY = ROOT / "core/kernel/src/cap/cap_policy.c"

# Generic public rights that name no kernel right. Do not add to this list:
# a new public right needs a kernel right with the same name.
GENERIC_ONLY = {"CREATE", "DESTROY", "MAP", "UNMAP", "SEND", "RECEIVE", "CONTROL"}


def _bits(path: Path, pattern: str) -> dict[str, int]:
    return {name: int(bit) for name, bit in re.findall(pattern, path.read_text(encoding="utf-8"))}


def _uapi() -> dict[str, int]:
    return _bits(UAPI, r"#define\s+BH_CAP_RIGHT_(\w+)\s+\(1ULL << (\d+)\)")


def _kernel() -> dict[str, int]:
    return _bits(KERNEL, r"CAP_RIGHT_BIT_(\w+)\s*=\s*(\d+)")


def test_every_public_right_is_parsed() -> None:
    defined = re.findall(r"#define\s+BH_CAP_RIGHT_(\w+)", UAPI.read_text(encoding="utf-8"))
    assert sorted(defined) == sorted(_uapi())


def test_public_rights_match_the_kernel_bits() -> None:
    kernel = _kernel()
    shared = {name: bit for name, bit in _uapi().items() if name not in GENERIC_ONLY}
    assert shared == {name: kernel.get(name) for name in shared}


def test_every_shared_right_is_asserted_at_build_time() -> None:
    asserted = set(re.findall(r"^ASSERT_UAPI_RIGHT\((\w+)\);", POLICY.read_text(encoding="utf-8"), re.M))
    assert asserted == set(_uapi()) - GENERIC_ONLY
