import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import testing.test_result_compare as trc  # noqa: E402


class TestResultCompareTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write(self, name: str, content: str) -> Path:
        p = self.tmp / name
        p.write_text(content, encoding="utf-8")
        return p

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = trc.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_valid_junit_comparison_and_thresholds(self) -> None:
        base = self._write("base.xml", """<?xml version="1.0" encoding="utf-8"?>
<testsuites>
  <testsuite name="pytest" tests="5">
    <testcase classname="suite_a" name="test_pass" time="1.0"/>
    <testcase classname="suite_a" name="test_regress_fail" time="0.5"/>
    <testcase classname="suite_a" name="test_regress_skip" time="0.2"/>
    <testcase classname="suite_a" name="test_resolved" time="0.3"><failure message="boom"/></testcase>
    <testcase classname="suite_a" name="test_missing_later" time="0.4"/>
  </testsuite>
</testsuites>
""")
        cand = self._write("cand.xml", """<?xml version="1.0" encoding="utf-8"?>
<testsuites>
  <testsuite name="pytest" tests="5">
    <testcase classname="suite_a" name="test_pass" time="2.0"/>
    <testcase classname="suite_a" name="test_regress_fail" time="0.5"><failure message="new err"/></testcase>
    <testcase classname="suite_a" name="test_regress_skip" time="0.2"><skipped message="env"/></testcase>
    <testcase classname="suite_a" name="test_resolved" time="0.2"/>
    <testcase classname="suite_a" name="test_brand_new" time="0.1"/>
  </testsuite>
</testsuites>
""")
        rc, out, _ = self._run([str(base), str(cand), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        s = diff["summary"]
        self.assertEqual(s["newly_failing"], 1)
        self.assertEqual(s["newly_skipped"], 1)
        self.assertEqual(s["missing_tests"], 1)
        self.assertEqual(s["newly_added"], 1)
        self.assertEqual(s["resolved_failures"], 1)
        self.assertEqual(s["newly_passing"], 1)
        self.assertEqual(diff["missing_tests"][0]["identity"], "suite_a::test_missing_later")
        self.assertEqual(diff["newly_added"][0]["identity"], "suite_a::test_brand_new")
        self.assertEqual(diff["duration_increases"][0]["delta_percent"], 100.0)
        self.assertEqual(diff["duration_reductions"][0]["identity"], "suite_a::test_resolved")

        # Threshold enforcement
        rc_fail, _, _ = self._run([str(base), str(cand), "--fail-on-new-failures"])
        self.assertEqual(rc_fail, 1)
        rc_skip, _, _ = self._run([str(base), str(cand), "--fail-on-new-skips"])
        self.assertEqual(rc_skip, 1)
        rc_miss, _, _ = self._run([str(base), str(cand), "--fail-on-missing-tests"])
        self.assertEqual(rc_miss, 1)
        rc_dur, _, _ = self._run([str(base), str(cand), "--max-duration-growth-percent", "50"])
        self.assertEqual(rc_dur, 1)

    def test_valid_ctest_xml_and_config_mismatch_warning(self) -> None:
        base = self._write("ctest_base.xml", """<?xml version="1.0" encoding="UTF-8"?>
<Site BuildName="x86_64-dev" Name="host1" Generator="ctest-3.28.3">
  <Testing>
    <Test Status="passed">
      <Name>host_test_cap</Name>
      <Path>./quality/tests</Path>
      <Results>
        <NamedMeasurement name="Execution Time"><Value>0.05</Value></NamedMeasurement>
      </Results>
    </Test>
  </Testing>
</Site>
""")
        cand = self._write("ctest_cand.xml", """<?xml version="1.0" encoding="UTF-8"?>
<Site BuildName="arm64-release" Name="host1" Generator="ctest-3.28.3">
  <Testing>
    <Test Status="failed">
      <Name>host_test_cap</Name>
      <Path>./quality/tests</Path>
      <Results>
        <NamedMeasurement name="Execution Time"><Value>0.10</Value></NamedMeasurement>
        <NamedMeasurement name="Completion Status"><Value>Failed</Value></NamedMeasurement>
      </Results>
    </Test>
  </Testing>
</Site>
""")
        rc, out, _ = self._run([str(base), str(cand), "--fail-on-new-failures", "--format", "json"])
        self.assertEqual(rc, 1)
        diff = json.loads(out)
        self.assertEqual(diff["summary"]["newly_failing"], 1)
        self.assertTrue(any("BuildName" in w for w in diff["warnings"]))

    def test_duplicate_identities_same_and_different_suites(self) -> None:
        base = self._write("dup.xml", """<?xml version="1.0"?>
<testsuites>
  <testsuite name="s1">
    <testcase classname="s1" name="same_name" time="0.1"/>
    <testcase classname="s1" name="same_name" time="0.2"><failure message="second failed"/></testcase>
  </testsuite>
  <testsuite name="s2">
    <testcase classname="s2" name="same_name" time="0.1"/>
  </testsuite>
</testsuites>
""")
        rc, out, _ = self._run([str(base), str(base), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        self.assertEqual(diff["baseline"]["unique_identities"], 2)
        self.assertEqual(diff["baseline"]["duplicate_identities"], ["s1::same_name"])
        self.assertEqual(diff["summary"]["persistent_failures"], 1)

    def test_invalid_duration_values_handled_explicitly(self) -> None:
        base = self._write("bad_dur.xml", """<?xml version="1.0"?>
<testsuite name="s">
  <testcase classname="s" name="t1" time="not_a_number"/>
  <testcase classname="s" name="t2" time="-1.5"/>
</testsuite>
""")
        rc, out, _ = self._run([str(base), str(base), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        self.assertTrue(any("invalid duration" in w for w in diff["warnings"]))
        self.assertTrue(any("out-of-range duration" in w for w in diff["warnings"]))

    def test_malformed_empty_missing_and_discovery_only_return_2(self) -> None:
        missing = self.tmp / "missing.xml"
        valid = self._write("ok.xml", '<testsuite name="s"><testcase classname="s" name="t" time="0.1"/></testsuite>')
        rc, _, _ = self._run([str(missing), str(valid)])
        self.assertEqual(rc, 2)

        empty = self._write("empty.xml", "")
        rc, _, _ = self._run([str(empty), str(valid)])
        self.assertEqual(rc, 2)

        malformed = self._write("bad.xml", "<testsuite><unclosed></testsuite>")
        rc, _, _ = self._run([str(malformed), str(valid)])
        self.assertEqual(rc, 2)

        discovery = self._write("disc.xml", "<Site><Testing><TestList><Test>foo</Test></TestList></Testing></Site>")
        rc, _, _ = self._run([str(discovery), str(valid)])
        self.assertEqual(rc, 2)

    def test_deterministic_json_output(self) -> None:
        a = self._write("a.xml", """<?xml version="1.0"?>
<testsuite name="s">
  <testcase classname="s" name="z" time="0.1"/>
  <testcase classname="s" name="a" time="0.2"/>
</testsuite>
""")
        b = self._write("b.xml", """<?xml version="1.0"?>
<testsuite name="s">
  <testcase classname="s" name="a" time="0.3"/>
  <testcase classname="s" name="z" time="0.1"/>
</testsuite>
""")
        rc1, out1, _ = self._run([str(a), str(b), "--format", "json"])
        rc2, out2, _ = self._run([str(a), str(b), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(rc2, 0)
        self.assertEqual(out1, out2)


if __name__ == "__main__":
    unittest.main()
