import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]


def check_log(log_content):
    with tempfile.TemporaryDirectory() as directory:
        log_path = Path(directory) / "boot.log"
        log_path.write_text(log_content, encoding="utf-8")
        return subprocess.run(
            [
                sys.executable, str(REPO_ROOT / "tools/testing/check_boot_log.py"),
                "--target", "x86_64_desktop_headless",
                "--log", str(log_path),
                "--strict",
                "--contract", str(REPO_ROOT / "quality/contracts/boot/headless_boot_contract.yaml"),
            ],
            capture_output=True,
            text=True,
        )


base_log = """
BOOT_HANDOFF: NORMALIZED
BOOT_HANDOFF: VALIDATED
BOOT_MEMORY: MODULES_RESERVED
INIT_MODULE: services/init FOUND
INIT_ELF: VALIDATED
INIT_ASPACE: READY
INIT_THREAD: SCHEDULED
USER_INIT: ENTERED
USER_INIT: STARTUP_ABI_OK
NAMESVC_USER_ENTRY
NAMESVC_MAIN_ENTER
NAMESVC_READY
PROCESS_MANAGER_LAUNCH
PROCESS_MANAGER_READY
VM_MANAGER_READY
USER_INIT: VM_CLIENT_OK
USER_INIT: OWN_SPACE_OK
USER_INIT: LENT_SPACE_ENDED_OK
USER_INIT: SHARED_MEMORY_OK
USER_INIT: MEMORY_LIMIT_OK
USER_INIT: PRIVATE_MEMORY_OK
USER_INIT: THREADS_OK
USER_INIT: LIBC_OK
BOOT_CLASS_CORE_READY
USER_INIT: SERVICE_GRAPH_COMPLETE
"""

tests = []

valid_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=13 service=namesvc incarnation=1 event=HEALTHY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Valid structured log", valid_log, 0))

dup_spawn_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=42 seq=13 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Duplicate spawn", dup_spawn_log, 1))

ready_no_bound_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Ready without bound", ready_no_bound_log, 1))

ready_no_spawn_log = base_log + """
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Ready without spawn", ready_no_spawn_log, 1))

stale_ready_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=2 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Stale ready", stale_ready_log, 1))

missing_ready_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Missing ready", missing_ready_log, 1))

mixed_sessions_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=43 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Mixed sessions", mixed_sessions_log, 1))

missing_events_stable_strict_log = base_log + """
BOOT_RUNTIME: STABLE
"""
tests.append(("Missing events strict stable", missing_events_stable_strict_log, 1))

crashed_unrecovered_log = base_log + """
BOOT_EVT v=1 session=42 seq=10 service=namesvc incarnation=1 event=SPAWNED
BOOT_EVT v=1 session=42 seq=11 service=namesvc incarnation=1 event=BOUND
BOOT_EVT v=1 session=42 seq=12 service=namesvc incarnation=1 event=READY
BOOT_EVT v=1 session=42 seq=13 service=namesvc incarnation=1 event=CRASHED
BOOT_EVT v=1 session=42 seq=30 event=STABLE
BOOT_RUNTIME: STABLE
"""
tests.append(("Crashed unrecovered", crashed_unrecovered_log, 1))


class StructuredEventTests(unittest.TestCase):
    def test_boot_event_sequences(self):
        for name, log, expected in tests:
            with self.subTest(name):
                result = check_log(log)
                self.assertEqual(result.returncode, expected, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
