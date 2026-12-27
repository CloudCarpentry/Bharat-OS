#!/usr/bin/env python3
"""Read-only test result regression comparator (FB-014).

Compares machine-readable JUnit XML (including pytest JUnit XML) and CTest
Test.xml reports between baseline and candidate builds.

Exit codes:
  0  Analysis completed and configured regression thresholds satisfied.
  1  Configured regression threshold violated.
  2  Invalid, missing, malformed, or insufficient input evidence.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

EXIT_OK = 0
EXIT_REGRESSION = 1
EXIT_INVALID = 2

MAX_XML_BYTES = 50 * 1024 * 1024  # 50 MiB bounded input limit

STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_ERROR = "ERROR"
STATUS_SKIPPED = "SKIPPED"
STATUS_NOT_RUN = "NOT_RUN"
STATUS_UNKNOWN = "UNKNOWN"

FAILURE_STATUSES = frozenset({STATUS_FAIL, STATUS_ERROR})
STATUS_SEVERITY = {
    STATUS_ERROR: 5,
    STATUS_FAIL: 4,
    STATUS_UNKNOWN: 3,
    STATUS_NOT_RUN: 2,
    STATUS_SKIPPED: 1,
    STATUS_PASS: 0,
}


class ReportError(Exception):
    """Raised when a report is missing, malformed, or lacks test execution evidence."""


@dataclass(frozen=True)
class NormalizedTest:
    suite: str
    name: str
    status: str
    duration_s: Optional[float]
    failure_message: Optional[str]
    skip_reason: Optional[str]
    origin_report: str

    @property
    def identity(self) -> str:
        return f"{self.suite}::{self.name}" if self.suite else self.name

    def to_dict(self) -> Dict[str, Any]:
        return {
            "suite": self.suite,
            "name": self.name,
            "identity": self.identity,
            "status": self.status,
            "duration_s": self.duration_s,
            "failure_message": self.failure_message,
            "skip_reason": self.skip_reason,
            "origin_report": self.origin_report,
        }


@dataclass(frozen=True)
class ParsedReport:
    path: str
    report_format: str  # junit_xml | ctest_xml
    metadata: Dict[str, Any]
    tests: Tuple[NormalizedTest, ...]
    duplicate_identities: Tuple[str, ...]
    warnings: Tuple[str, ...]


def _parse_duration(raw: Optional[str], context: str, warnings: List[str]) -> Optional[float]:
    if raw is None or raw.strip() == "":
        return None
    try:
        val = float(raw.strip())
    except ValueError:
        warnings.append(f"{context}: invalid duration '{raw.strip()}'")
        return None
    if math.isnan(val) or math.isinf(val) or val < 0.0:
        warnings.append(f"{context}: out-of-range duration '{raw.strip()}'")
        return None
    return val


def _read_bounded_xml(path: Path) -> ET.Element:
    if not path.exists():
        raise ReportError(f"Report file not found: {path}")
    if not path.is_file():
        raise ReportError(f"Report path is not a regular file: {path}")
    size = path.stat().st_size
    if size == 0:
        raise ReportError(f"Report file is empty: {path}")
    if size > MAX_XML_BYTES:
        raise ReportError(f"Report file exceeds {MAX_XML_BYTES} byte limit: {path}")

    raw_text = path.read_text(encoding="utf-8", errors="replace")
    if not raw_text.strip():
        raise ReportError(f"Report file contains only whitespace: {path}")

    # Reject DTD/ENTITY declarations to guard against XML entity expansion.
    upper_head = raw_text[:4096].upper()
    if "<!DOCTYPE" in upper_head or "<!ENTITY" in upper_head:
        raise ReportError(f"XML DOCTYPE/ENTITY declarations are not permitted: {path}")

    try:
        return ET.fromstring(raw_text)
    except ET.ParseError as exc:
        raise ReportError(f"Malformed XML in {path}: {exc}") from exc


def _parse_junit_xml(root: ET.Element, path: Path) -> ParsedReport:
    if root.tag == "testsuite":
        suites = [root]
    elif root.tag == "testsuites":
        suites = list(root.findall("testsuite"))
    else:
        raise ReportError(f"Unsupported XML root element '<{root.tag}>' in {path}")

    warnings: List[str] = []
    tests: List[NormalizedTest] = []
    suite_names: List[str] = []

    for suite_el in suites:
        suite_name = (suite_el.attrib.get("name") or "").strip()
        if suite_name:
            suite_names.append(suite_name)
        for tc in suite_el.findall("testcase"):
            tc_name = (tc.attrib.get("name") or "").strip()
            if not tc_name:
                warnings.append("Encountered <testcase> without a name attribute")
                continue
            tc_suite = (tc.attrib.get("classname") or suite_name or "default").strip()
            duration_s = _parse_duration(tc.attrib.get("time"), f"{tc_suite}::{tc_name}", warnings)

            error_el = tc.find("error")
            failure_el = tc.find("failure")
            skipped_el = tc.find("skipped")

            failure_message: Optional[str] = None
            skip_reason: Optional[str] = None
            if error_el is not None:
                status = STATUS_ERROR
                failure_message = (error_el.attrib.get("message") or error_el.text or "").strip() or None
            elif failure_el is not None:
                status = STATUS_FAIL
                failure_message = (failure_el.attrib.get("message") or failure_el.text or "").strip() or None
            elif skipped_el is not None:
                status = STATUS_SKIPPED
                skip_reason = (skipped_el.attrib.get("message") or skipped_el.text or "").strip() or None
            else:
                status = STATUS_PASS

            tests.append(
                NormalizedTest(
                    suite=tc_suite,
                    name=tc_name,
                    status=status,
                    duration_s=duration_s,
                    failure_message=failure_message,
                    skip_reason=skip_reason,
                    origin_report=str(path),
                )
            )

    if not tests:
        raise ReportError(f"JUnit XML contains no executed <testcase> entries: {path}")

    dups = _find_duplicates(tests)
    if dups:
        warnings.append(f"Duplicate test identities found in {path}: {', '.join(dups)}")

    return ParsedReport(
        path=str(path),
        report_format="junit_xml",
        metadata={
            "suites": sorted(set(suite_names)),
            "root_tag": root.tag,
        },
        tests=tuple(tests),
        duplicate_identities=tuple(dups),
        warnings=tuple(sorted(set(warnings))),
    )


def _parse_ctest_xml(root: ET.Element, path: Path) -> ParsedReport:
    testing_el = root.find("Testing")
    if testing_el is None:
        raise ReportError(f"CTest XML missing <Testing> element: {path}")

    test_nodes = testing_el.findall("Test")
    if not test_nodes:
        raise ReportError(
            f"CTest XML contains no executed <Test> entries (discovery-only or empty): {path}"
        )

    warnings: List[str] = []
    tests: List[NormalizedTest] = []

    for test_el in test_nodes:
        raw_status = (test_el.attrib.get("Status") or "").strip().lower()
        name_el = test_el.find("Name")
        path_el = test_el.find("Path")
        tc_name = (name_el.text or "").strip() if name_el is not None and name_el.text else ""
        if not tc_name:
            warnings.append("Encountered CTest <Test> without <Name>")
            continue
        tc_suite = (path_el.text or "ctest").strip() if path_el is not None and path_el.text else "ctest"

        if raw_status == "passed":
            status = STATUS_PASS
        elif raw_status == "failed":
            status = STATUS_FAIL
        elif raw_status == "notrun":
            status = STATUS_NOT_RUN
        else:
            status = STATUS_UNKNOWN
            warnings.append(f"{tc_suite}::{tc_name}: unrecognized CTest Status '{raw_status}'")

        duration_s: Optional[float] = None
        failure_message: Optional[str] = None
        skip_reason: Optional[str] = None

        results_el = test_el.find("Results")
        if results_el is not None:
            for nm in results_el.findall("NamedMeasurement"):
                m_name = (nm.attrib.get("name") or "").strip()
                val_el = nm.find("Value")
                val_txt = (val_el.text or "").strip() if val_el is not None and val_el.text else ""
                if m_name == "Execution Time":
                    duration_s = _parse_duration(val_txt, f"{tc_suite}::{tc_name}", warnings)
                elif m_name == "Completion Status" and status in FAILURE_STATUSES and val_txt:
                    failure_message = val_txt
            meas_el = results_el.find("Measurement/Value")
            if status in FAILURE_STATUSES and not failure_message and meas_el is not None and meas_el.text:
                snippet = meas_el.text.strip().splitlines()[0] if meas_el.text.strip() else ""
                if snippet:
                    failure_message = snippet[:240]

        tests.append(
            NormalizedTest(
                suite=tc_suite,
                name=tc_name,
                status=status,
                duration_s=duration_s,
                failure_message=failure_message,
                skip_reason=skip_reason,
                origin_report=str(path),
            )
        )

    if not tests:
        raise ReportError(f"CTest XML yielded no valid test results: {path}")

    dups = _find_duplicates(tests)
    if dups:
        warnings.append(f"Duplicate test identities found in {path}: {', '.join(dups)}")

    return ParsedReport(
        path=str(path),
        report_format="ctest_xml",
        metadata={
            "build_name": (root.attrib.get("BuildName") or "").strip(),
            "site_name": (root.attrib.get("Name") or "").strip(),
            "generator": (root.attrib.get("Generator") or "").strip(),
        },
        tests=tuple(tests),
        duplicate_identities=tuple(dups),
        warnings=tuple(sorted(set(warnings))),
    )


def _find_duplicates(tests: Sequence[NormalizedTest]) -> List[str]:
    counts: Dict[str, int] = {}
    for t in tests:
        counts[t.identity] = counts.get(t.identity, 0) + 1
    return sorted(k for k, v in counts.items() if v > 1)


def parse_report(path: Path) -> ParsedReport:
    root = _read_bounded_xml(path)
    if root.tag in ("testsuite", "testsuites"):
        return _parse_junit_xml(root, path)
    if root.tag == "Site":
        return _parse_ctest_xml(root, path)
    raise ReportError(f"Unsupported XML report root '<{root.tag}>' in {path}")


def _index_tests(report: ParsedReport) -> Dict[str, NormalizedTest]:
    """Index by identity, keeping worst-case status on duplicates without silent loss."""
    indexed: Dict[str, NormalizedTest] = {}
    for test in report.tests:
        prev = indexed.get(test.identity)
        if prev is None or STATUS_SEVERITY[test.status] > STATUS_SEVERITY[prev.status]:
            indexed[test.identity] = test
    return indexed


def compare_reports(
    baseline: ParsedReport,
    candidate: ParsedReport,
    max_duration_growth_percent: Optional[float] = None,
) -> Dict[str, Any]:
    warnings: List[str] = list(baseline.warnings) + list(candidate.warnings)

    if baseline.report_format != candidate.report_format:
        warnings.append(
            f"Report format mismatch: baseline={baseline.report_format}, candidate={candidate.report_format}"
        )
    elif baseline.report_format == "ctest_xml":
        b_cfg = baseline.metadata.get("build_name")
        c_cfg = candidate.metadata.get("build_name")
        if b_cfg and c_cfg and b_cfg != c_cfg:
            warnings.append(
                f"Test configuration mismatch: baseline BuildName='{b_cfg}', candidate BuildName='{c_cfg}'"
            )

    b_map = _index_tests(baseline)
    c_map = _index_tests(candidate)
    b_ids = set(b_map.keys())
    c_ids = set(c_map.keys())

    newly_passing: List[Dict[str, Any]] = []
    newly_failing: List[Dict[str, Any]] = []
    newly_skipped: List[Dict[str, Any]] = []
    persistent_failures: List[Dict[str, Any]] = []
    resolved_failures: List[Dict[str, Any]] = []
    duration_increases: List[Dict[str, Any]] = []
    duration_reductions: List[Dict[str, Any]] = []
    threshold_violations: List[Dict[str, Any]] = []

    for ident in sorted(b_ids & c_ids):
        b_t = b_map[ident]
        c_t = c_map[ident]
        if b_t.status != STATUS_PASS and c_t.status == STATUS_PASS:
            newly_passing.append({"identity": ident, "from_status": b_t.status, "to_status": c_t.status})
        if b_t.status in FAILURE_STATUSES and c_t.status == STATUS_PASS:
            resolved_failures.append({"identity": ident, "from_status": b_t.status})
        if b_t.status not in FAILURE_STATUSES and c_t.status in FAILURE_STATUSES:
            newly_failing.append({
                "identity": ident,
                "from_status": b_t.status,
                "to_status": c_t.status,
                "failure_message": c_t.failure_message,
            })
        if b_t.status in FAILURE_STATUSES and c_t.status in FAILURE_STATUSES:
            persistent_failures.append({
                "identity": ident,
                "baseline_status": b_t.status,
                "candidate_status": c_t.status,
                "failure_message": c_t.failure_message,
            })
        if b_t.status != STATUS_SKIPPED and c_t.status == STATUS_SKIPPED:
            newly_skipped.append({
                "identity": ident,
                "from_status": b_t.status,
                "skip_reason": c_t.skip_reason,
            })

        if b_t.duration_s is not None and c_t.duration_s is not None:
            delta_s = c_t.duration_s - b_t.duration_s
            pct = (delta_s / b_t.duration_s * 100.0) if b_t.duration_s > 0.0 else None
            entry = {
                "identity": ident,
                "baseline_s": round(b_t.duration_s, 6),
                "candidate_s": round(c_t.duration_s, 6),
                "delta_s": round(delta_s, 6),
                "delta_percent": round(pct, 2) if pct is not None else None,
            }
            if delta_s > 0.0:
                duration_increases.append(entry)
                if (
                    max_duration_growth_percent is not None
                    and pct is not None
                    and pct > max_duration_growth_percent
                ):
                    threshold_violations.append(entry)
            elif delta_s < 0.0:
                duration_reductions.append(entry)

    missing_tests = [b_map[ident].to_dict() for ident in sorted(b_ids - c_ids)]
    newly_added = [c_map[ident].to_dict() for ident in sorted(c_ids - b_ids)]

    return {
        "schema_version": 1,
        "baseline": {
            "path": baseline.path,
            "format": baseline.report_format,
            "metadata": baseline.metadata,
            "total_tests": len(baseline.tests),
            "unique_identities": len(b_map),
            "duplicate_identities": list(baseline.duplicate_identities),
        },
        "candidate": {
            "path": candidate.path,
            "format": candidate.report_format,
            "metadata": candidate.metadata,
            "total_tests": len(candidate.tests),
            "unique_identities": len(c_map),
            "duplicate_identities": list(candidate.duplicate_identities),
        },
        "warnings": sorted(set(warnings)),
        "summary": {
            "newly_passing": len(newly_passing),
            "newly_failing": len(newly_failing),
            "newly_skipped": len(newly_skipped),
            "missing_tests": len(missing_tests),
            "newly_added": len(newly_added),
            "persistent_failures": len(persistent_failures),
            "resolved_failures": len(resolved_failures),
            "duration_increases": len(duration_increases),
            "duration_reductions": len(duration_reductions),
            "duration_threshold_violations": len(threshold_violations),
        },
        "newly_passing": newly_passing,
        "newly_failing": newly_failing,
        "newly_skipped": newly_skipped,
        "missing_tests": missing_tests,
        "newly_added": newly_added,
        "persistent_failures": persistent_failures,
        "resolved_failures": resolved_failures,
        "duration_increases": duration_increases,
        "duration_reductions": duration_reductions,
        "duration_threshold_violations": threshold_violations,
    }


def format_text(diff: Dict[str, Any]) -> str:
    s = diff["summary"]
    lines = [
        f"Baseline:  {diff['baseline']['path']} ({diff['baseline']['format']}, unique={diff['baseline']['unique_identities']})",
        f"Candidate: {diff['candidate']['path']} ({diff['candidate']['format']}, unique={diff['candidate']['unique_identities']})",
    ]
    for w in diff["warnings"]:
        lines.append(f"WARNING: {w}")
    lines.append(
        "Summary: "
        f"newly_passing={s['newly_passing']}, newly_failing={s['newly_failing']}, "
        f"newly_skipped={s['newly_skipped']}, missing={s['missing_tests']}, "
        f"added={s['newly_added']}, persistent_failures={s['persistent_failures']}, "
        f"resolved_failures={s['resolved_failures']}"
    )
    if diff["newly_failing"]:
        lines.append("Newly failing tests:")
        for item in diff["newly_failing"]:
            msg = f" ({item['failure_message']})" if item.get("failure_message") else ""
            lines.append(f"  ! {item['identity']}: {item['from_status']} -> {item['to_status']}{msg}")
    if diff["newly_skipped"]:
        lines.append("Newly skipped tests:")
        for item in diff["newly_skipped"]:
            lines.append(f"  ~ {item['identity']}: {item['from_status']} -> SKIPPED")
    if diff["missing_tests"]:
        lines.append("Missing tests (present in baseline, absent in candidate):")
        for item in diff["missing_tests"]:
            lines.append(f"  - {item['identity']} (was {item['status']})")
    if diff["resolved_failures"]:
        lines.append("Resolved failures:")
        for item in diff["resolved_failures"]:
            lines.append(f"  + {item['identity']} ({item['from_status']} -> PASS)")
    if diff["duration_threshold_violations"]:
        lines.append("Duration threshold violations:")
        for item in diff["duration_threshold_violations"]:
            lines.append(
                f"  ^ {item['identity']}: {item['baseline_s']}s -> {item['candidate_s']}s (+{item['delta_percent']}%)"
            )
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="test_result_compare.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("baseline", type=Path, help="Baseline test report (JUnit XML or CTest Test.xml)")
    parser.add_argument("candidate", type=Path, help="Candidate test report (JUnit XML or CTest Test.xml)")
    parser.add_argument("--format", choices=("text", "json"), default="text", help="Output format")
    parser.add_argument("--fail-on-new-failures", action="store_true", help="Exit 1 on newly failing tests")
    parser.add_argument("--fail-on-new-skips", action="store_true", help="Exit 1 on newly skipped tests")
    parser.add_argument("--fail-on-missing-tests", action="store_true", help="Exit 1 on missing baseline tests")
    parser.add_argument(
        "--max-duration-growth-percent",
        type=float,
        default=None,
        help="Exit 1 if any test duration grows by more than this percentage",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INVALID

    if args.max_duration_growth_percent is not None and args.max_duration_growth_percent < 0:
        print("ERROR: --max-duration-growth-percent must be non-negative", file=sys.stderr)
        return EXIT_INVALID

    try:
        baseline = parse_report(args.baseline)
        candidate = parse_report(args.candidate)
        diff = compare_reports(baseline, candidate, args.max_duration_growth_percent)
    except ReportError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INVALID

    if args.format == "json":
        print(json.dumps(diff, indent=2, sort_keys=True))
    else:
        print(format_text(diff))

    s = diff["summary"]
    if args.fail_on_new_failures and s["newly_failing"] > 0:
        return EXIT_REGRESSION
    if args.fail_on_new_skips and s["newly_skipped"] > 0:
        return EXIT_REGRESSION
    if args.fail_on_missing_tests and s["missing_tests"] > 0:
        return EXIT_REGRESSION
    if s["duration_threshold_violations"] > 0:
        return EXIT_REGRESSION
    return EXIT_OK


if __name__ == "__main__":
    raise SystemExit(main())
