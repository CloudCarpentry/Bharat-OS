import unittest

from tools.docs.render_maturity import END, START, render, replace_table


class RenderMaturityTests(unittest.TestCase):
    def setUp(self):
        self.entries = [
            {"id": "b", "maturity": "PARTIAL", "sources": ["b.c"], "evidence": "a|b"},
            {"id": "a", "maturity": "PARTIAL", "sources": ["a.c"], "evidence": "ok"},
        ]

    def test_summary_and_order(self):
        self.assertIn("| PARTIAL | 2 |", render(self.entries))
        full = render(self.entries, full=True)
        self.assertLess(full.index("| a |"), full.index("| b |"))
        self.assertIn(r"a\|b", full)

    def test_idempotent(self):
        old = START + "\n" + END
        new = replace_table(old, render(self.entries))
        self.assertEqual(new, replace_table(new, render(self.entries)))

    def test_markers(self):
        for old in ("", END + START, START + START + END):
            with self.assertRaises(ValueError):
                replace_table(old, "table")


if __name__ == "__main__":
    unittest.main()
