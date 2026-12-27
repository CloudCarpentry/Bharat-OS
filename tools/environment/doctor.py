#!/usr/bin/env python3
"""Probe the host against tools/environment/toolchains.yaml.

Every line is the result of a probe that ran:
  PASS     present, recent enough and working
  FAIL     present but too old or broken
  BLOCKED  missing, so work that needs it cannot run

Exit code: 0 when every requested probe passed, 1 otherwise, 2 on usage errors.
"""

from __future__ import annotations

import argparse
import functools
import importlib.util
import json
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
MANIFEST_PATH = Path(__file__).resolve().parent / "toolchains.yaml"
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

PASS, FAIL, BLOCKED = "PASS", "FAIL", "BLOCKED"
Probe = Tuple[str, str]


def detect_host() -> str:
    if sys.platform == "win32":
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    if "microsoft" in platform.release().lower():
        return "wsl"
    return "linux"


def package_manager(host: str) -> Optional[str]:
    if host == "windows":
        return "winget"
    if host == "macos":
        return "brew"
    return "apt" if shutil.which("apt-get") else None


def load_manifest(path: Path = MANIFEST_PATH) -> Dict[str, Any]:
    import yaml

    return yaml.safe_load(path.read_text(encoding="utf-8"))


def parse_version(text: str) -> Optional[Tuple[int, ...]]:
    match = re.search(r"(\d+(?:\.\d+)+)", text)
    return tuple(int(p) for p in match.group(1).split(".")) if match else None


def run(cmd: List[str], timeout: int = 30) -> Tuple[int, str]:
    try:
        proc = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace",
                              timeout=timeout)
        return proc.returncode, proc.stdout
    except (OSError, subprocess.TimeoutExpired) as exc:
        return -1, str(exc)


def probe_command(tool: Dict[str, Any]) -> Probe:
    path = next((p for p in map(shutil.which, tool["commands"]) if p), None)
    if not path:
        return BLOCKED, f"not on PATH: {' or '.join(tool['commands'])}"
    code, out = run([path, "--version"])
    if code != 0:
        return FAIL, f"{path} --version exited {code}"
    version = parse_version(out)
    label = ".".join(map(str, version)) if version else "version unknown"
    minimum = tool.get("min_version")
    if minimum:
        if version is None:
            return FAIL, f"{path}: cannot read a version, need >= {minimum}"
        if version < parse_version(minimum):
            return FAIL, f"{label} is older than the required {minimum} ({path})"
    return PASS, f"{label} ({path})"


def probe_python(tool: Dict[str, Any]) -> Probe:
    label = platform.python_version()
    if sys.version_info[:2] < parse_version(tool["min_version"]):
        return FAIL, f"{label} is older than the required {tool['min_version']}"
    return PASS, f"{label} ({sys.executable})"


def probe_python_module(tool: Dict[str, Any]) -> Probe:
    if importlib.util.find_spec(tool["module"]) is None:
        return BLOCKED, f"module '{tool['module']}' not importable by {sys.executable}"
    return PASS, f"module '{tool['module']}'"


def probe_qemu_firmware(tool: Dict[str, Any]) -> Probe:
    candidates = [Path(p) for p in tool.get("paths", [])]
    emulator = shutil.which(tool["emulator"])
    if emulator:
        # QEMU prints its own firmware search directories.
        _, out = run([emulator, "-L", "help"])
        candidates += [Path(d.strip()) / tool["file"] for d in out.splitlines() if d.strip()]
    found = next((p for p in candidates if p.is_file()), None)
    return (PASS, str(found)) if found else (BLOCKED, f"{tool['file']} not found")


def probe_qemu_machine(tool: Dict[str, Any]) -> Probe:
    from tools.run.emulator import find_emulator

    emulator = find_emulator(tool["emulator"], tool["machine"])
    if emulator:
        return PASS, f"{tool['machine']} ({emulator})"
    return BLOCKED, f"no {tool['emulator']} has the board {tool['machine']}"


def probe_renode(_: Dict[str, Any]) -> Probe:
    from tools.runners.runner_renode import find_renode_executable

    path = find_renode_executable()
    if not path:
        return BLOCKED, "Renode not found (RENODE_PATH, PATH or standard install locations)"
    code, out = run([str(path), "--version"], timeout=60)
    version = parse_version(out)
    if code != 0 or version is None:
        return FAIL, f"{path} --version exited {code}: {out.strip()[:120]}"
    return PASS, f"{'.'.join(map(str, version))} ({path})"


PROBES = {
    "command": probe_command,
    "python": probe_python,
    "python_module": probe_python_module,
    "qemu_firmware": probe_qemu_firmware,
    "qemu_machine": probe_qemu_machine,
    "renode": probe_renode,
}


def probe_cross_target(spec: Dict[str, Any]) -> Probe:
    clang, lld = shutil.which("clang"), shutil.which("ld.lld")
    if not clang or not lld:
        return BLOCKED, "needs clang and ld.lld"
    with tempfile.TemporaryDirectory() as tmp:
        src, obj, elf = (Path(tmp) / n for n in ("probe.c", "probe.o", "probe.elf"))
        src.write_text("void _start(void) { for (;;) {} }\n", encoding="utf-8")
        for step in (
            [clang, f"--target={spec['triple']}", *spec.get("flags", []),
             "-ffreestanding", "-c", str(src), "-o", str(obj)],
            [lld, "-e", "_start", str(obj), "-o", str(elf)],
        ):
            code, out = run(step)
            if code != 0:
                reason = (out.strip().splitlines() or ["no output"])[0]
                return FAIL, f"{Path(step[0]).name}: {reason[:120]}"
    return PASS, f"compiled and linked for {spec['triple']}"


def selected_tools(manifest: Dict[str, Any], profiles: Iterable[str]) -> List[Dict[str, Any]]:
    wanted = set(profiles)
    host = detect_host()
    return [t for t in manifest["tools"]
            if wanted & set(t["profiles"]) and host in t.get("hosts", [host])]


def package_names(tool: Dict[str, Any], manager: Optional[str]) -> List[str]:
    return [available_name(name) for name in tool.get("packages", {}).get(manager or "", [])]


@functools.lru_cache(maxsize=None)
def available_name(name: str) -> str:
    """Of "new|old", the first package this release has; the last one if none is known."""
    *preferred, fallback = name.split("|")
    for candidate in preferred:
        if shutil.which("apt-cache") and subprocess.run(
                ["apt-cache", "show", candidate], capture_output=True).returncode == 0:
            return candidate
    return fallback


def packages_for(manifest: Dict[str, Any], profiles: Iterable[str], manager: str) -> List[str]:
    names: List[str] = []
    for tool in selected_tools(manifest, profiles):
        found = [tool["pip"]] if manager == "pip" and "pip" in tool else \
            package_names(tool, manager)
        names += [n for n in found if n not in names]
    return names


def install_hint(tool: Dict[str, Any], manager: Optional[str]) -> str:
    names = package_names(tool, manager)
    if names:
        command = {"apt": "sudo apt-get install", "brew": "brew install",
                   "winget": "winget install -e --id"}[manager]
        return f"{command} {' '.join(names)}"
    if "pip" in tool:
        return f"{sys.executable} -m pip install {tool['pip']}"
    return tool.get("hint", "see BUILD.md, Host prerequisites")


def diagnose(manifest: Dict[str, Any], profiles: List[str]) -> Dict[str, Any]:
    host = detect_host()
    manager = package_manager(host)
    checks = []
    for tool in selected_tools(manifest, profiles):
        status, detail = PROBES[tool["kind"]](tool)
        check = {"id": tool["id"], "status": status, "detail": detail,
                 "needed_by": tool["needed_by"]}
        if status != PASS:
            check["fix"] = install_hint(tool, manager)
        checks.append(check)
    if "build" in profiles:
        for arch, spec in manifest["cross_targets"].items():
            status, detail = probe_cross_target(spec)
            checks.append({"id": f"cross-{arch}", "status": status, "detail": detail,
                           "needed_by": f"{arch} kernel builds"})
    statuses = {c["status"] for c in checks}
    verdict = FAIL if FAIL in statuses else BLOCKED if BLOCKED in statuses else PASS
    return {"host": host, "machine": platform.machine(), "profiles": profiles,
            "verdict": verdict, "checks": checks}


def print_report(report: Dict[str, Any]) -> None:
    print("Bharat-OS Development Environment")
    print(f"Host: {report['host']} ({report['machine']})   "
          f"Profiles: {', '.join(report['profiles'])}\n")
    for check in report["checks"]:
        print(f"  [{check['status']:<7}] {check['id']:<16} {check['detail']}")
        if check["status"] != PASS:
            print(f"{'':12} needed by: {check['needed_by']}")
            if "fix" in check:
                print(f"{'':12} fix: {check['fix']}")
    bad = [c["id"] for c in report["checks"] if c["status"] != PASS]
    print(f"\n[VERDICT] {report['verdict']}" + (f": {', '.join(bad)}" if bad else ""))


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(prog="nirmaan doctor", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--profile", action="append", metavar="NAME",
                        help="profile to check; repeatable (default: build, qemu, test, abi)")
    parser.add_argument("--all", action="store_true", help="check every profile")
    parser.add_argument("--json", action="store_true", help="print a machine-readable report")
    parser.add_argument("--list-packages", choices=["apt", "brew", "winget", "pip"],
                        help="print the packages the profiles need, one per line, and exit")
    args = parser.parse_args(argv)

    try:
        manifest = load_manifest()
    except ImportError:
        print("[BLOCKED] PyYAML is missing, so the tool manifest cannot be read.\n"
              f"  fix: sudo apt-get install python3-yaml, or {sys.executable} -m pip install pyyaml")
        return 1

    profiles = list(manifest["profiles"]) if args.all else \
        args.profile or manifest["default_profiles"]
    unknown = [p for p in profiles if p not in manifest["profiles"]]
    if unknown:
        parser.error(f"unknown profile {', '.join(unknown)}; "
                     f"choose from {', '.join(manifest['profiles'])}")

    if args.list_packages:
        print("\n".join(packages_for(manifest, profiles, args.list_packages)))
        return 0

    report = diagnose(manifest, profiles)
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print_report(report)
    return 0 if report["verdict"] == PASS else 1


if __name__ == "__main__":
    sys.exit(main())
