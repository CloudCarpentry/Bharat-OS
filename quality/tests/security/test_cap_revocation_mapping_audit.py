"""Compile production paths with fake hardware; keep security assertions active.

Run: python3 -m pytest quality/tests/security/test_cap_revocation_mapping_audit.py -ra
Exit code 1 of a scenario means that access outlived its capability.
"""
from pathlib import Path
import os
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]

# The production sources call kernel functions that no scenario reaches. The ELF
# linker drops those callers. The Windows linker resolves symbols before it drops
# code, so it must be told to continue; a call to a missing function then crashes,
# which run_case reports as a failure.
UNUSED_CODE_LINK_FLAGS = (["-Wl,/opt:ref", "-Wl,/force:unresolved"] if os.name == "nt"
                          else ["-Wl,--gc-sections"])


@pytest.fixture(scope="session")
def audit_binary(tmp_path_factory):
    subprocess.run(["cmake", "--preset", "x86_64-dev"], cwd=ROOT, check=True,
                   capture_output=True, text=True)
    output = tmp_path_factory.mktemp("cap-p0-004") / (
        "audit.exe" if os.name == "nt" else "audit")
    includes = ["build/x86_64-dev/generated/include", "core/kernel/include",
                "core/hal/include", "core/lib/include", "core/lib/cap/include",
                "core/personalities/runtime/include", "core/boot/include",
                "interface/uapi",
                "interface/include", "interface"]
    sources = ["quality/tests/security/cap_revocation_mapping_audit.c",
               "core/kernel/src/cap/cap_cspace.c", "core/kernel/src/cap/cap_dispatch.c",
               "core/kernel/src/cap/cap_revoke.c", "core/kernel/src/cap/cap_policy.c",
               "core/kernel/src/cap/cap_remote.c", "core/kernel/src/cap/cap_access.c",
               "core/kernel/src/ipc/fabric/mk_mpsc_ring.c",
               "core/kernel/src/ipc/fabric/mk_endpoint.c",
               "core/kernel/src/ipc/fabric/mk_transaction.c",
               "core/kernel/src/ipc/fabric/mk_replay.c",
               "core/kernel/src/ipc/fabric/mk_fabric.c",
               "core/kernel/src/ds/bh_id_allocator.c", "core/kernel/src/mm/vmm.c",
               "core/kernel/src/mm/vm/vm_memory_cap.c",
               "core/kernel/src/personality/native/native_syscall_handlers.c",
               "core/kernel/src/mm/dma/dma.c", "core/kernel/src/mm/dma/dma_grant.c",
               "core/kernel/src/mm/dma/iova.c", "core/kernel/src/ds/bh_bitmap.c"]
    command = [os.environ.get("CC", "clang"), "-std=c11", "-g", "-O0",
               "-DBHARAT_HOST_TEST=1", "-ffunction-sections", "-fdata-sections",
               *UNUSED_CODE_LINK_FLAGS, "-o", str(output)]
    command += [f"-I{ROOT / path}" for path in includes]
    command += [str(ROOT / path) for path in sources]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    return output


def run_case(binary, case):
    result = subprocess.run([str(binary), case], capture_output=True, text=True, timeout=10)
    assert result.returncode in (0, 1), result.stdout + result.stderr
    return result


@pytest.mark.parametrize("case", ["stale", "remote-stale"])
def test_stale_and_reused_capabilities(audit_binary, case):
    result = run_case(audit_binary, case)
    assert result.returncode == 0, result.stdout + result.stderr


@pytest.mark.parametrize("case", [
    "cpu", "derived", "derived-remote", "inflight", "cpu-retry", "unmapped-before",
    "teardown", "hmem", "dma", "dma-retry", "dma-map-failure", "grant-failure"])
def test_revoke_disables_established_access(audit_binary, case):
    result = run_case(audit_binary, case)
    assert result.returncode == 0, result.stdout + result.stderr
