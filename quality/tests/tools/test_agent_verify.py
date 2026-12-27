import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

repo_root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(repo_root / "tools" / "agents"))

import verify
from tools.run import emulator

MACHINES = "Supported machines are:\nnone                 empty machine\nvirt                 QEMU ARM Virtual Machine\n"


class TestEmulatorHasMachine(unittest.TestCase):
    def has_machine(self, line):
        # Neither the list nor the emulator itself may come from the host: CI has no QEMU here
        listing = subprocess.CompletedProcess([], 0, stdout=MACHINES)
        emulator.machines.cache_clear()
        self.addCleanup(emulator.machines.cache_clear)
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(emulator.shutil, "which", side_effect=lambda name, path=None: f"/fake/{name}"), \
                mock.patch.object(emulator.subprocess, "run", return_value=listing):
            target = Path(folder) / "target.yaml"
            target.write_text(f"run:\n  {line}\n", encoding="utf-8")
            return verify.emulator_has_machine("qemu-system-aarch64", target)

    def test_known_board(self):
        for line in ("machine: virt", "machine: virt,gic-version=2", 'machine: "virt,gic-version=2"', "machine: 'virt'"):
            with self.subTest(line=line):
                self.assertTrue(self.has_machine(line))

    def test_unknown_board(self):
        self.assertFalse(self.has_machine("machine: mps3-an536"))
        self.assertFalse(self.has_machine('machine: "mps3-an536"'))


if __name__ == "__main__":
    unittest.main()
