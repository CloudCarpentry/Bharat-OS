import json
import os
import subprocess
import sys
import pytest
from pathlib import Path

REPO_ROOT = Path(__file__).parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.runners.runner_renode import (
    find_renode_executable,
    run_renode,
    find_free_port,
)


FAKE_RENODE = '''#!{python}
"""Behaves like the Renode monitor: serves the UART socket, quits on stdin EOF."""
import os, re, socket, sys, threading, time

def quit_on_eof():
    sys.stdin.read()
    os._exit(0)

threading.Thread(target=quit_on_eof, daemon=True).start()
script = open(sys.argv[-1]).read()
port = int(re.search(r"CreateServerSocketTerminal (\\d+)", script).group(1))
time.sleep(0.5)
server = socket.create_server(("127.0.0.1", port))
conn, _ = server.accept()
conn.sendall({uart!r}.encode())
time.sleep(30)
'''


@pytest.mark.skipif(sys.platform == "win32", reason="uses a POSIX executable script")
@pytest.mark.parametrize("uart, expected", [
    ("BOOT: kernel_main reached\n", "PASS"),
    ("BOOT: kernel_main reac\nKERNEL PANIC\n", "FAIL"),
])
def test_unattended_run_records_what_the_guest_printed(tmp_path, uart, expected):
    """With stdin at EOF, as in CI, the runner must keep Renode alive and judge its UART."""
    fake = tmp_path / "renode"
    fake.write_text(FAKE_RENODE.format(python=sys.executable, uart=uart))
    fake.chmod(0o755)
    elf = tmp_path / "kernel.elf"
    elf.write_bytes(b"ELF")
    name = f"runner_selftest_{expected.lower()}"
    manifest = tmp_path / "run-manifest.json"
    manifest.write_text(json.dumps({
        "target_name": name,
        "runner_type": "renode",
        "run_config": {"machine": "cortex-a53-gicv2", "serial": ["uart0"]},
        "artifacts": {"boot_artifact": str(elf)},
    }))

    result = subprocess.run(
        [sys.executable, str(REPO_ROOT / "tools/runners/runner_renode.py"), str(manifest)],
        stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=60,
        env={**os.environ, "RENODE_PATH": str(fake)},
    )

    evidence_file = REPO_ROOT / "build" / "evidence" / f"{name}_evidence.json"
    evidence = json.loads(evidence_file.read_text())
    evidence_file.unlink()
    assert evidence["runtime_result"] == expected, result.stdout
    assert result.returncode == (0 if expected == "PASS" else 1)


def test_renode_port_allocation():
    port1 = find_free_port()
    port2 = find_free_port()
    assert port1 > 1024
    assert port2 > 1024


def test_renode_stm32f4_fails_on_unsupported_peripherals(tmp_path):
    """
    Gate R5: Verify that running the current ARM32 kernel on STM32F4
    correctly triggers a failure rather than falsely reporting success.
    """
    kernel_elf = REPO_ROOT / "build" / "arm32-qemu-mmu-lite-headless" / "kernel" / "kernel.elf"
    if not kernel_elf.is_file():
        pytest.skip("ARM32 kernel ELF not built in workspace.")

    renode_bin = find_renode_executable()
    if not renode_bin:
        pytest.skip("Renode binary not available on host.")

    manifest = {
        "target_name": "stm32f4_discovery",
        "runner_type": "renode",
        "run_config": {
            "machine": "stm32f4_discovery",
            "serial": ["usart2"],
        },
        "artifacts": {
            "boot_artifact": str(kernel_elf),
        },
    }

    # Running current ARM32 kernel on STM32F4 must fail closed (returns 1)
    ret = run_renode(manifest, timeout_sec=6)
    assert ret == 1
