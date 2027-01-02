"""CI boots every target where a real-time priority needs a time budget."""
import unittest
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[3]
LISTS = ("pr-fast-targets.yaml", "nightly-qualification-targets.yaml")


def budget_targets():
    found = set()
    for path in (ROOT / "delivery/targets/qemu").glob("*.yaml"):
        target = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
        defs = (target.get("build") or {}).get("cmake_defs") or {}
        # YAML reads ON as true
        if str(defs.get("BHARAT_SCHED_BUDGET_REQUIRED", "")).upper() in ("TRUE", "ON", "1"):
            found.add(path.relative_to(ROOT).as_posix())
    return found


class BudgetTargetsTest(unittest.TestCase):
    def test_ci_runs_every_budget_target(self):
        targets = budget_targets()
        self.assertGreaterEqual(len(targets), 10)
        for name in LISTS:
            with self.subTest(name):
                listed = yaml.safe_load((ROOT / "quality/ci" / name).read_text(encoding="utf-8"))["targets"]
                self.assertEqual(targets - set(listed), set(), f"add these to quality/ci/{name}")
                self.assertEqual(len(listed), len(set(listed)))


if __name__ == "__main__":
    unittest.main()
