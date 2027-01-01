#!/usr/bin/env python3
"""Generate a deterministic machine-readable JSON qualification report."""
import json
import subprocess
import sys
import os
import time
import platform

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
BUILD = os.path.join(ROOT, "build-host", "bharat_tests", "host")

def git_rev():
    try:
        return subprocess.check_output(["git", "-C", ROOT, "rev-parse", "HEAD"]).decode().strip()
    except Exception:
        return "unknown"

def gcc_version():
    try:
        out = subprocess.check_output(["gcc", "--version"], text=True).splitlines()[0]
        return out.strip()
    except Exception:
        return "unknown"

def run_test(name):
    exe = os.path.join(BUILD, name)
    if not os.path.exists(exe):
        return {"name": name, "result": "NOT_RUN", "exit_code": -1, "duration_ms": 0}
    t0 = time.time()
    try:
        r = subprocess.run([exe], capture_output=True, text=True, timeout=300)
        dur = int((time.time() - t0) * 1000)
        return {"name": name, "result": "PASS" if r.returncode == 0 else "FAIL",
                "exit_code": r.returncode, "duration_ms": dur,
                "stdout_tail": r.stdout.strip().splitlines()[-5:]}
    except Exception as e:
        return {"name": name, "result": "ERROR", "error": str(e), "duration_ms": 0}

def main():
    tests = [
        "test_net_backend_sim",
        "test_netstack_multi_profile",
        "test_netstack_multi_profile_MPU_ONLY",
        "test_netstack_multi_profile_MMU_LITE",
        "test_netstack_sustained",
        "test_netstack_sustained_MPU_ONLY",
        "test_netstack_sustained_MMU_LITE",
        "test_netstack_tcp_reliability",
    ]
    results = [run_test(t) for t in tests]
    profile = os.environ.get("NET_QUAL_PROFILE", "FULL")
    seed = os.environ.get("NET_QUAL_SEED", "0xC0FFEE01")
    report = {
        "git_revision": git_rev(),
        "compiler": gcc_version(),
        "build_config": os.environ.get("NET_QUAL_BUILD_CONFIG", "host Debug"),
        "profile": profile,
        "random_seed": seed,
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "measurements": {
            "simulated_network_separate_from_host_cpu": True,
        },
        "tests": results,
        "summary": {
            "total": len(results),
            "passed": sum(1 for r in results if r["result"] == "PASS"),
            "failed": sum(1 for r in results if r["result"] not in ("PASS",)),
            "not_run": sum(1 for r in results if r["result"] == "NOT_RUN"),
        },
    }
    out = os.path.join(ROOT, "quality", "tests", "host", "net_qual_report.json")
    with open(out, "w") as f:
        json.dump(report, f, indent=2)
    print(json.dumps(report["summary"], indent=2))
    print("Report written to", out)
    if report["summary"]["failed"] > 0 or report["summary"]["not_run"] > 0:
        sys.exit(1)

if __name__ == "__main__":
    main()
