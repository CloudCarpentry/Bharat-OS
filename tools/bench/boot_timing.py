#!/usr/bin/env python3
"""Read-only boot timing regression analyzer (FB-011).

Extracts structured [BH-DIAG] BOOT_STAGE timestamps from boot logs, computes
inter-milestone elapsed times, detects incomplete/failed/untimestamped/corrupt
boot evidence, and compares baseline vs. candidate boot timing.

Reuses authoritative stage definitions from tools/testing/check_boot_evidence.py
without modifying it.

Exit codes:
  0  Analysis/comparison completed and configured regression thresholds satisfied.
  1  Configured boot or stage timing regression threshold violated.
  2  Invalid, missing, incomplete, failed, or insufficient timing evidence.
"""

from __future__ import annotations

import argparse
import json
import re
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from testing.check_boot_evidence import (  # noqa: E402
    PAT as BOOT_STAGE_PAT,
    RESULTS as STAGE_RESULTS,
    STAGES as BOOT_STAGES,
    detect_fatal_line,
)

EXIT_OK = 0
EXIT_REGRESSION = 1
EXIT_INSUFFICIENT = 2

MAX_LINE = 4096
MAX_LINES = 1_000_000

META_PAT = re.compile(
    r"^\[BH-DIAG\]\s+BOOT_META\s+(.+)$"
)
KV_PAT = re.compile(r"([a-zA-Z0-9_]+)=([^\s]+)")

MILESTONE_STAGES: Tuple[Tuple[str, str], ...] = (
    ("time_to_memory_init", "BOOT_MEMORY_READY"),
    ("time_to_scheduler_ready", "BOOT_SCHEDULER_READY"),
    ("time_to_userspace_entry", "BOOT_USERSPACE_REACHED"),
    ("time_to_service_handoff", "BOOT_SERVICE_HANDOFF"),
    ("total_boot", "BOOT_COMPLETE"),
)


class BootTimingError(Exception):
    """Raised when boot log input is missing, invalid, or lacks timing evidence."""


@dataclass(frozen=True)
class ObservedStage:
    stage: str
    status: str
    timestamp_ns: Optional[int]
    line_number: int
    source_line: str

    def to_dict(self) -> Dict[str, Any]:
        return {
            "stage": self.stage,
            "status": self.status,
            "timestamp_ns": self.timestamp_ns,
            "line_number": self.line_number,
            "source_line": self.source_line,
        }


def _ns_to_ms(ns: int) -> float:
    return round(ns / 1_000_000.0, 4)


def _pct_delta(base: float, cand: float) -> Optional[float]:
    if base == 0.0:
        return None
    return round((cand - base) / base * 100.0, 2)


def analyze_boot_log(path: Path) -> Dict[str, Any]:
    """Parse one boot log and compute inter-milestone timings if valid evidence exists."""
    if not path.exists():
        raise BootTimingError(f"Boot log not found: {path}")
    if not path.is_file():
        raise BootTimingError(f"Boot log is not a regular file: {path}")
    if path.stat().st_size == 0:
        raise BootTimingError(f"Boot log is empty: {path}")

    observed: List[ObservedStage] = []
    seen_stages: Dict[str, int] = {}
    duplicate_markers: List[str] = []
    out_of_order_stages: List[str] = []
    decreasing_timestamps: List[Dict[str, Any]] = []
    unsuccessful_stages: List[Dict[str, Any]] = []
    missing_timestamps: List[str] = []
    metadata: Dict[str, str] = {}
    warnings: List[str] = []
    fatal_lines: List[Dict[str, Any]] = []
    truncated_input = False
    boot_complete_line: Optional[int] = None

    stage_index = {name: idx for idx, name in enumerate(BOOT_STAGES)}
    max_order = -1
    last_ts_ns: Optional[int] = None
    last_ts_stage: Optional[str] = None

    with path.open("r", encoding="utf-8", errors="replace") as f:
        for line_no, raw in enumerate(f, 1):
            if line_no > MAX_LINES:
                warnings.append(f"Input truncated at {MAX_LINES} lines")
                truncated_input = True
                break
            raw_line = raw.rstrip("\r\n")
            if len(raw_line) > MAX_LINE:
                truncated_input = True
                warnings.append(f"line {line_no}: line exceeded {MAX_LINE} characters")
            line = raw_line[:MAX_LINE]

            meta_m = META_PAT.fullmatch(line)
            if meta_m:
                for k, v in KV_PAT.findall(meta_m.group(1)):
                    metadata[k] = v
                continue

            m = BOOT_STAGE_PAT.fullmatch(line)
            if not m:
                if line.startswith("[BH-DIAG] BOOT_STAGE"):
                    warnings.append(f"line {line_no}: malformed BOOT_STAGE marker")
                else:
                    fatal = detect_fatal_line(line)
                    if fatal is not None and len(fatal_lines) < 32:
                        fatal_lines.append({"line_number": line_no, "category": fatal,
                                            "text": line[:240]})
                continue

            stage, status, ts_str = m.groups()
            if stage not in stage_index:
                warnings.append(f"line {line_no}: unknown stage '{stage}'")
                continue
            if status not in STAGE_RESULTS:
                warnings.append(f"line {line_no}: invalid status '{status}' for {stage}")
                continue

            ts_ns: Optional[int] = int(ts_str) if ts_str is not None else None
            if ts_ns is None:
                missing_timestamps.append(stage)

            idx = stage_index[stage]
            if stage in seen_stages:
                duplicate_markers.append(stage)
            if idx < max_order:
                out_of_order_stages.append(stage)
            max_order = max(max_order, idx)
            seen_stages[stage] = line_no

            if status == "FAILED":
                unsuccessful_stages.append({"stage": stage, "line_number": line_no})
            if stage == "BOOT_COMPLETE" and status == "SUCCEEDED":
                boot_complete_line = line_no

            if ts_ns is not None:
                if last_ts_ns is not None and ts_ns < last_ts_ns:
                    decreasing_timestamps.append({
                        "stage": stage,
                        "timestamp_ns": ts_ns,
                        "previous_stage": last_ts_stage,
                        "previous_timestamp_ns": last_ts_ns,
                    })
                last_ts_ns = ts_ns
                last_ts_stage = stage

            observed.append(
                ObservedStage(
                    stage=stage,
                    status=status,
                    timestamp_ns=ts_ns,
                    line_number=line_no,
                    source_line=line,
                )
            )
            fatal = detect_fatal_line(line)
            if fatal is not None and len(fatal_lines) < 32:
                fatal_lines.append({"line_number": line_no, "category": fatal,
                                    "text": line[:240]})

    if not observed:
        raise BootTimingError(f"No structured [BH-DIAG] BOOT_STAGE markers found in {path}")

    boot_complete_ok = any(
        o.stage == "BOOT_COMPLETE" and o.status == "SUCCEEDED" for o in observed
    )
    incomplete_boot = not boot_complete_ok

    timestamped = [o for o in observed if o.timestamp_ns is not None]
    runtime_fatal_lines = [
        item for item in fatal_lines
        if boot_complete_line is None or item["line_number"] > boot_complete_line
    ]
    evidence_valid = (
        len(timestamped) >= 2
        and boot_complete_ok
        and not unsuccessful_stages
        and not duplicate_markers
        and not out_of_order_stages
        and not decreasing_timestamps
        and not runtime_fatal_lines
        and not truncated_input
    )

    inter_stage: List[Dict[str, Any]] = []
    milestones: Dict[str, Optional[float]] = {name: None for name, _ in MILESTONE_STAGES}

    if not decreasing_timestamps and len(timestamped) >= 2:
        first_ts = timestamped[0].timestamp_ns
        assert first_ts is not None
        by_stage_ts: Dict[str, int] = {}
        for o in timestamped:
            if o.stage not in by_stage_ts and o.timestamp_ns is not None:
                by_stage_ts[o.stage] = o.timestamp_ns

        for i in range(1, len(timestamped)):
            prev = timestamped[i - 1]
            curr = timestamped[i]
            assert prev.timestamp_ns is not None and curr.timestamp_ns is not None
            delta_ns = curr.timestamp_ns - prev.timestamp_ns
            inter_stage.append({
                "from_stage": prev.stage,
                "to_stage": curr.stage,
                "elapsed_ns": delta_ns,
                "elapsed_ms": _ns_to_ms(delta_ns),
            })

        for key, target_stage in MILESTONE_STAGES:
            if target_stage in by_stage_ts:
                milestones[key] = _ns_to_ms(by_stage_ts[target_stage] - first_ts)

    if len(timestamped) < 2:
        warnings.append("Insufficient timestamped boot milestones (need at least 2)")
    if incomplete_boot:
        warnings.append("Boot did not reach BOOT_COMPLETE with status=SUCCEEDED")
    if missing_timestamps:
        warnings.append(f"Stages missing timestamp_ns: {', '.join(sorted(set(missing_timestamps)))}")
    if runtime_fatal_lines:
        warnings.append("Fatal panic/fault evidence observed after boot completion")

    return {
        "schema_version": 1,
        "log_path": str(path),
        "timing_semantics": "inter-milestone elapsed time (not subsystem execution duration)",
        "metadata": dict(sorted(metadata.items())),
        "boot_complete": boot_complete_ok,
        "evidence_valid": evidence_valid,
        "observed_stages": [o.to_dict() for o in observed],
        "milestones_ms": milestones,
        "inter_stage": inter_stage,
        "anomalies": {
            "duplicate_markers": sorted(set(duplicate_markers)),
            "out_of_order_stages": sorted(set(out_of_order_stages)),
            "decreasing_timestamps": decreasing_timestamps,
            "unsuccessful_stages": unsuccessful_stages,
            "missing_timestamps": sorted(set(missing_timestamps)),
            "fatal_evidence": fatal_lines,
            "truncated_input": truncated_input,
            "incomplete_boot": incomplete_boot,
        },
        "warnings": sorted(set(warnings)),
    }


def _aggregate_runs(runs: Sequence[Dict[str, Any]]) -> Dict[str, Any]:
    """Aggregate one or more independent boot timing runs using median values."""
    if not runs:
        raise BootTimingError("No boot timing runs provided")
    base = runs[0]
    if len(runs) == 1:
        return base

    agg_milestones: Dict[str, Optional[float]] = {}
    for key, _ in MILESTONE_STAGES:
        vals = [r["milestones_ms"][key] for r in runs if r["milestones_ms"].get(key) is not None]
        agg_milestones[key] = round(statistics.median(vals), 4) if vals else None

    stage_pairs: Dict[Tuple[str, str], List[float]] = {}
    for r in runs:
        for seg in r["inter_stage"]:
            stage_pairs.setdefault((seg["from_stage"], seg["to_stage"]), []).append(seg["elapsed_ms"])

    agg_inter_stage = [
        {
            "from_stage": k[0],
            "to_stage": k[1],
            "elapsed_ms": round(statistics.median(v), 4),
            "elapsed_ns": int(round(statistics.median(v) * 1_000_000.0)),
        }
        for k, v in sorted(stage_pairs.items())
    ]
    merged = dict(base)
    merged["run_count"] = len(runs)
    merged["milestones_ms"] = agg_milestones
    merged["inter_stage"] = agg_inter_stage
    merged["evidence_valid"] = all(r["evidence_valid"] for r in runs)
    return merged


def compare_boots(
    baseline: Dict[str, Any],
    candidate: Dict[str, Any],
    max_boot_growth_ms: Optional[float] = None,
    max_stage_growth_ms: Optional[float] = None,
) -> Dict[str, Any]:
    warnings: List[str] = list(baseline.get("warnings", [])) + list(candidate.get("warnings", []))

    b_meta = baseline.get("metadata", {})
    c_meta = candidate.get("metadata", {})
    for key in ("arch", "target", "cpus", "emulator", "clock_domain"):
        if key in b_meta and key in c_meta and b_meta[key] != c_meta[key]:
            warnings.append(
                f"Metadata mismatch for '{key}': baseline='{b_meta[key]}', candidate='{c_meta[key]}'"
            )

    milestone_diffs: Dict[str, Any] = {}
    for key, _ in MILESTONE_STAGES:
        b_val = baseline["milestones_ms"].get(key)
        c_val = candidate["milestones_ms"].get(key)
        if b_val is not None and c_val is not None:
            delta_ms = round(c_val - b_val, 4)
            milestone_diffs[key] = {
                "baseline_ms": b_val,
                "candidate_ms": c_val,
                "delta_ms": delta_ms,
                "delta_percent": _pct_delta(b_val, c_val),
            }
        else:
            milestone_diffs[key] = {
                "baseline_ms": b_val,
                "candidate_ms": c_val,
                "delta_ms": None,
                "delta_percent": None,
            }

    b_segs = {(s["from_stage"], s["to_stage"]): s["elapsed_ms"] for s in baseline["inter_stage"]}
    c_segs = {(s["from_stage"], s["to_stage"]): s["elapsed_ms"] for s in candidate["inter_stage"]}

    stage_changes: List[Dict[str, Any]] = []
    missing_timing_evidence: List[str] = []
    for pair in sorted(set(b_segs.keys()) | set(c_segs.keys())):
        b_ms = b_segs.get(pair)
        c_ms = c_segs.get(pair)
        label = f"{pair[0]} -> {pair[1]}"
        if b_ms is None or c_ms is None:
            missing_timing_evidence.append(label)
            stage_changes.append({
                "transition": label,
                "baseline_ms": b_ms,
                "candidate_ms": c_ms,
                "delta_ms": None,
                "delta_percent": None,
            })
        else:
            delta_ms = round(c_ms - b_ms, 4)
            stage_changes.append({
                "transition": label,
                "baseline_ms": b_ms,
                "candidate_ms": c_ms,
                "delta_ms": delta_ms,
                "delta_percent": _pct_delta(b_ms, c_ms),
            })

    regressions = [s for s in stage_changes if s["delta_ms"] is not None and s["delta_ms"] > 0.0]
    regressions.sort(key=lambda s: (-s["delta_ms"], s["transition"]))

    threshold_violations: List[Dict[str, Any]] = []
    total_boot = milestone_diffs.get("total_boot", {})
    if (
        max_boot_growth_ms is not None
        and total_boot.get("delta_ms") is not None
        and total_boot["delta_ms"] > max_boot_growth_ms
    ):
        threshold_violations.append({
            "kind": "total_boot",
            "delta_ms": total_boot["delta_ms"],
            "limit_ms": max_boot_growth_ms,
        })

    if max_stage_growth_ms is not None:
        for seg in regressions:
            if seg["delta_ms"] > max_stage_growth_ms:
                threshold_violations.append({
                    "kind": "stage_transition",
                    "transition": seg["transition"],
                    "delta_ms": seg["delta_ms"],
                    "limit_ms": max_stage_growth_ms,
                })

    return {
        "schema_version": 1,
        "timing_semantics": "inter-milestone elapsed time (not subsystem execution duration)",
        "baseline": {
            "log_path": baseline["log_path"],
            "metadata": b_meta,
            "evidence_valid": baseline["evidence_valid"],
            "boot_complete": baseline["boot_complete"],
            "anomalies": baseline["anomalies"],
        },
        "candidate": {
            "log_path": candidate["log_path"],
            "metadata": c_meta,
            "evidence_valid": candidate["evidence_valid"],
            "boot_complete": candidate["boot_complete"],
            "anomalies": candidate["anomalies"],
        },
        "warnings": sorted(set(warnings)),
        "milestones": milestone_diffs,
        "stage_changes": stage_changes,
        "largest_regressions": regressions,
        "missing_timing_evidence": sorted(missing_timing_evidence),
        "threshold_violations": threshold_violations,
    }


def format_analyze_text(report: Dict[str, Any]) -> str:
    lines = [
        f"Boot log: {report['log_path']}",
        f"Valid timing evidence: {report['evidence_valid']} | Boot complete: {report['boot_complete']}",
        f"Semantics: {report['timing_semantics']}",
    ]
    if report["metadata"]:
        lines.append(f"Metadata: {report['metadata']}")
    lines.append("Milestones (ms):")
    for key, val in report["milestones_ms"].items():
        lines.append(f"  {key}: {val if val is not None else 'n/a'}")
    if report["inter_stage"]:
        lines.append("Inter-stage elapsed (ms):")
        for seg in report["inter_stage"]:
            lines.append(f"  {seg['from_stage']} -> {seg['to_stage']}: {seg['elapsed_ms']}")
    for w in report["warnings"]:
        lines.append(f"WARNING: {w}")
    return "\n".join(lines)


def format_compare_text(diff: Dict[str, Any]) -> str:
    tb = diff["milestones"]["total_boot"]
    lines = [
        f"Baseline:  {diff['baseline']['log_path']} (valid={diff['baseline']['evidence_valid']})",
        f"Candidate: {diff['candidate']['log_path']} (valid={diff['candidate']['evidence_valid']})",
        (
            f"Total boot: baseline={tb['baseline_ms']} ms, candidate={tb['candidate_ms']} ms, "
            f"delta={tb['delta_ms']} ms ({tb['delta_percent']}%)"
        ),
    ]
    for w in diff["warnings"]:
        lines.append(f"WARNING: {w}")
    if diff["largest_regressions"]:
        lines.append("Largest stage regressions:")
        for seg in diff["largest_regressions"][:5]:
            lines.append(f"  + {seg['transition']}: +{seg['delta_ms']} ms ({seg['delta_percent']}%)")
    if diff["threshold_violations"]:
        lines.append("Threshold violations:")
        for v in diff["threshold_violations"]:
            lines.append(f"  ! {v}")
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--format", choices=("text", "json"), default="text", help="Output format")

    parser = argparse.ArgumentParser(
        prog="boot_timing.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_analyze = sub.add_parser("analyze", parents=[common], help="Analyze boot timing in one boot log")
    p_analyze.add_argument("log", type=Path, help="Path to boot log")

    p_compare = sub.add_parser("compare", parents=[common], help="Compare baseline and candidate boot logs")
    p_compare.add_argument("baseline", type=Path, help="Baseline boot log")
    p_compare.add_argument("candidate", type=Path, help="Candidate boot log")
    p_compare.add_argument("--baseline-extra", type=Path, action="append", default=[], help="Additional baseline runs")
    p_compare.add_argument("--candidate-extra", type=Path, action="append", default=[], help="Additional candidate runs")
    p_compare.add_argument("--max-boot-growth-ms", type=float, default=None, help="Max allowed total boot growth (ms)")
    p_compare.add_argument("--max-stage-growth-ms", type=float, default=None, help="Max allowed stage growth (ms)")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INSUFFICIENT

    try:
        if args.command == "analyze":
            report = analyze_boot_log(args.log)
            if args.format == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_analyze_text(report))
            return EXIT_OK if report["evidence_valid"] else EXIT_INSUFFICIENT

        if args.max_boot_growth_ms is not None and args.max_boot_growth_ms < 0:
            raise BootTimingError("--max-boot-growth-ms must be non-negative")
        if args.max_stage_growth_ms is not None and args.max_stage_growth_ms < 0:
            raise BootTimingError("--max-stage-growth-ms must be non-negative")

        b_runs = [analyze_boot_log(p) for p in [args.baseline, *args.baseline_extra]]
        c_runs = [analyze_boot_log(p) for p in [args.candidate, *args.candidate_extra]]
        base_agg = _aggregate_runs(b_runs)
        cand_agg = _aggregate_runs(c_runs)
        diff = compare_boots(base_agg, cand_agg, args.max_boot_growth_ms, args.max_stage_growth_ms)

        if args.format == "json":
            print(json.dumps(diff, indent=2, sort_keys=True))
        else:
            print(format_compare_text(diff))

        if not base_agg["evidence_valid"] or not cand_agg["evidence_valid"]:
            return EXIT_INSUFFICIENT
        if diff["threshold_violations"]:
            return EXIT_REGRESSION
        return EXIT_OK
    except BootTimingError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INSUFFICIENT


if __name__ == "__main__":
    raise SystemExit(main())
