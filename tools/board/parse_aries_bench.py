#!/usr/bin/env python3
"""Parse APP_009 Renode boot.log into a structured benchmark JSON report."""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Any, Dict


def parse_bench_log(log_text: str) -> Dict[str, Any]:
    metrics: Dict[str, Any] = {
        "app": "APP_009",
        "execution_domain": "UNKNOWN",
        "percentiles_cycles": {},
        "counters": {},
        "memory": {},
        "status": "FAIL",
    }

    for line in log_text.splitlines():
        if "EXECUTION_DOMAIN=" in line:
            metrics["execution_domain"] = line.split("EXECUTION_DOMAIN=", 1)[1].strip()
        m_pct = re.search(
            r"\[APP-009\]\s+(\S+)\s+min=(\d+)\s+p50=(\d+)\s+p95=(\d+)\s+p99=(\d+)\s+max=(\d+)\s+(\S+)",
            line,
        )
        if m_pct:
            metrics["percentiles_cycles"][m_pct.group(1)] = {
                "min": int(m_pct.group(2)),
                "p50": int(m_pct.group(3)),
                "p95": int(m_pct.group(4)),
                "p99": int(m_pct.group(5)),
                "max": int(m_pct.group(6)),
                "unit": m_pct.group(7),
            }
        if "[APP-009] task_activation_cycles=" in line:
            for k, v in re.findall(r"(\w+)=(-?\d+)", line):
                metrics["counters"][k] = int(v)
        if "[APP-009] cpu_busy_us=" in line:
            for k, v in re.findall(r"(\w+)=(\d+)", line):
                metrics["counters"][k] = int(v)
        if "[APP-009] sram_total_bytes=" in line:
            for k, v in re.findall(r"(\w+)=(\d+)", line):
                metrics["memory"][k] = int(v)
        if "[APP-009] Benchmark complete: PASS" in line:
            metrics["status"] = "PASS"

    return metrics


def main() -> int:
    parser = argparse.ArgumentParser(description="Parse APP_009 boot.log to benchmark JSON")
    parser.add_argument("--log", type=Path, required=True, help="Path to boot.log")
    parser.add_argument("--out", type=Path, required=True, help="Output benchmark.json path")
    args = parser.parse_args()

    if not args.log.is_file():
        print(f"ERROR: log file not found: {args.log}")
        return 1

    report = parse_bench_log(args.log.read_text(encoding="utf-8", errors="replace"))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Wrote benchmark report to {args.out} (status={report['status']})")
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
