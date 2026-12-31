"""Opt-in configuration governance check for Bharat-OS execution profiles.

This module audits target YAML definitions and their effective CMake profile
selections for contradictory execution-profile, device-profile, personality and
product-pack metadata.  It is intentionally opt-in: it is not wired into any
mandatory CI gate.  See docs/reviews/BH-RT-ADMISSION-001F.md.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional

try:
    import yaml  # type: ignore
except ModuleNotFoundError:  # pragma: no cover
    yaml = None

REPO_ROOT_DEFAULT = Path(__file__).resolve().parents[2]

# Mapping from device profile to the kernel execution profile that CMake resolves.
# Mirrors the logic in CMakeLists.txt ("Determine Kernel Execution Profile").
DEVICE_TO_EXECUTION = {
    "RTOS": "RT",
    "DRONE": "RT",
    "ROBOT": "RT",
    "AUTOMOTIVE_ECU": "RT",
    "EDGE": "MIX",
    "MOBILE": "MIX",
    "AUTOMOTIVE_INFOTAINMENT": "MIX",
}


def effective_execution_profile(device_profile: Any) -> str:
    """Return the kernel execution profile CMake resolves for a device profile."""
    key = str(device_profile or "").strip().upper()
    return DEVICE_TO_EXECUTION.get(key, "GP")


def _load_yaml(path: Path) -> Dict[str, Any]:
    if yaml is None:
        raise RuntimeError("PyYAML is required for rt_config_check")
    with open(path, "r", encoding="utf-8") as f:
        data = yaml.safe_load(f)
    return data if isinstance(data, dict) else {}


def _norm_profile(value: Any) -> Optional[str]:
    if value is None:
        return None
    text = str(value).strip().upper()
    return text if text else None


def audit_target(path: Path, repo_root: Optional[Path] = None) -> Dict[str, Any]:
    """Audit a single target YAML for contradictory configuration."""
    root = repo_root or REPO_ROOT_DEFAULT
    raw = _load_yaml(path)
    name = str(raw.get("name") or path.stem)
    device_profile = raw.get("device_profile")
    execution_profile = raw.get("execution_profile")
    personality_profile = raw.get("personality_profile")

    effective = effective_execution_profile(device_profile)

    declared_exec = _norm_profile(execution_profile)
    effective_exec = _norm_profile(effective)
    cmake_defs = raw.get("build", {}).get("cmake_defs", {}) or {}

    findings: List[Dict[str, Any]] = []

    # 1. Execution profile vs effective CMake profile selection.
    if declared_exec is not None and declared_exec != effective_exec:
        findings.append({
            "kind": "execution_profile_mismatch",
            "severity": "contradiction",
            "detail": (
                f"declared execution_profile '{declared_exec}' differs from "
                f"effective profile '{effective_exec}' resolved from device_profile "
                f"'{str(device_profile).upper()}'"
            ),
        })

    # 2. Device profile consistency between YAML and CMake defs.
    cmake_device = _norm_profile(cmake_defs.get("BHARAT_DEVICE_PROFILE"))
    if cmake_device is not None and _norm_profile(device_profile) != cmake_device:
        findings.append({
            "kind": "device_profile_mismatch",
            "severity": "contradiction",
            "detail": (
                f"YAML device_profile '{_norm_profile(device_profile)}' differs from "
                f"CMake BHARAT_DEVICE_PROFILE '{cmake_device}'"
            ),
        })

    # 3. Personality declaration consistency.
    cmake_personality = _norm_profile(cmake_defs.get("BHARAT_PERSONALITY_PROFILE"))
    if cmake_personality is not None and _norm_profile(personality_profile) != cmake_personality:
        findings.append({
            "kind": "personality_mismatch",
            "severity": "contradiction",
            "detail": (
                f"YAML personality_profile '{_norm_profile(personality_profile)}' differs from "
                f"CMake BHARAT_PERSONALITY_PROFILE '{cmake_personality}'"
            ),
        })

    # 4. Effective CMake profile selection consistency (BHARAT_SYSTEM_PROFILE).
    cmake_system = _norm_profile(cmake_defs.get("BHARAT_SYSTEM_PROFILE"))
    if cmake_system is not None and declared_exec is not None and cmake_system != declared_exec:
        findings.append({
            "kind": "cmake_system_profile_mismatch",
            "severity": "contradiction",
            "detail": (
                f"CMake BHARAT_SYSTEM_PROFILE '{cmake_system}' differs from "
                f"declared execution_profile '{declared_exec}'"
            ),
        })

    # 5. Product pack execution profile (best-effort: scan packs referencing target name).
    pack_findings = audit_product_packs(name, raw, root)
    findings.extend(pack_findings)

    status = "OK" if not findings else "CONTRADICTION"
    return {
        "target": name,
        "path": str(path),
        "device_profile": _norm_profile(device_profile),
        "execution_profile": declared_exec,
        "effective_execution_profile": effective_exec,
        "personality_profile": _norm_profile(personality_profile),
        "findings": findings,
        "status": status,
    }


def audit_product_packs(target_name: str, raw_target: Dict[str, Any], repo_root: Path) -> List[Dict[str, Any]]:
    """Best-effort check that product packs agree with the target execution profile."""
    findings: List[Dict[str, Any]] = []
    packs_dir = repo_root / "delivery" / "packs" if (repo_root / "delivery" / "packs").is_dir() else None
    if packs_dir is None:
        # Some repos use delivery/packs? fallback search
        for cand in (repo_root / "delivery",):
            if (cand / "packs").is_dir():
                packs_dir = cand / "packs"
                break
    if packs_dir is None or not packs_dir.is_dir():
        return findings

    declared_exec = _norm_profile(raw_target.get("execution_profile"))
    try:
        import yaml as _y
    except Exception:
        return findings

    for p in packs_dir.rglob("*.yaml"):
        try:
            data = _y.safe_load(p.read_text(encoding="utf-8"))
        except Exception:
            continue
        if not isinstance(data, dict):
            continue
        # Only check packs that explicitly reference this target.
        target_ref = data.get("target", {})
        ref_name = target_ref.get("name") if isinstance(target_ref, dict) else None
        if ref_name != target_name:
            continue
        pack_exec = _norm_profile(data.get("profiles", {}).get("execution") if isinstance(data.get("profiles"), dict) else None)
        if pack_exec is not None and declared_exec is not None and pack_exec != declared_exec:
            findings.append({
                "kind": "product_pack_execution_mismatch",
                "severity": "contradiction",
                "detail": (
                    f"product pack '{p.relative_to(repo_root).as_posix()}' declares execution "
                    f"'{pack_exec}' but target '{target_name}' declares '{declared_exec}'"
                ),
            })
    return findings


def discover_targets(repo_root: Path) -> List[Path]:
    targets: List[Path] = []
    for base in (repo_root / "delivery" / "targets",):
        if base.is_dir():
            targets.extend(sorted(base.rglob("*.yaml")))
    # legacy alias
    legacy = repo_root / "tools" / "targets"
    if legacy.is_dir():
        targets.extend(sorted(legacy.rglob("*.yaml")))
    # de-dup by resolved path
    seen = set()
    out = []
    for t in targets:
        key = str(t.resolve())
        if key in seen:
            continue
        seen.add(key)
        out.append(t)
    return out


def audit_all(repo_root: Path) -> List[Dict[str, Any]]:
    results = []
    for t in discover_targets(repo_root):
        try:
            results.append(audit_target(t, repo_root))
        except Exception as exc:  # pragma: no cover
            results.append({
                "target": t.stem,
                "path": str(t),
                "findings": [{"kind": "error", "severity": "error", "detail": str(exc)}],
                "status": "ERROR",
            })
    return results


def render_report(results: List[Dict[str, Any]], as_json: bool = False) -> str:
    if as_json:
        return json.dumps(results, indent=2, sort_keys=True)
    lines = []
    lines.append("RT configuration audit (opt-in)")
    lines.append("=" * 40)
    contradictions = 0
    for r in results:
        findings = r.get("findings", [])
        if findings:
            contradictions += len(findings)
            lines.append(f"[CONTRADICTION] {r['target']} ({r.get('path')})")
            for f in findings:
                lines.append(f"  - {f['kind']}: {f['detail']}")
        else:
            lines.append(f"[OK] {r['target']}")
    lines.append("")
    lines.append(f"Targets audited: {len(results)}")
    lines.append(f"Contradictions: {contradictions}")
    return "\n".join(lines)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Opt-in RT configuration contradiction audit.")
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT_DEFAULT)
    parser.add_argument("--target", type=Path, help="Audit a single target YAML.")
    parser.add_argument("--json", action="store_true", help="Emit JSON report.")
    parser.add_argument("--strict", action="store_true", help="Fail on any contradiction.")
    parser.add_argument("--preflight", action="store_true",
                        help="Run as opt-in preflight: reject confirmed contradictions.")
    args = parser.parse_args(argv)

    root = args.repo_root.resolve()
    if args.target:
        t = args.target
        if not t.is_absolute():
            t = (root / t).resolve()
        results = [audit_target(t, root)]
    else:
        results = audit_all(root)

    report = render_report(results, as_json=args.json)
    print(report)

    has_contradiction = any(r.get("findings") for r in results)
    # Confirmed contradictions are those where declared exec != effective exec for
    # targets whose effective profile is GP but declared is MIX/RT without a
    # documented justification. We treat all execution_profile_mismatch as
    # confirmed contradictions for preflight purposes.
    confirmed = any(
        any(f.get("kind") == "execution_profile_mismatch" for f in r.get("findings", []))
        for r in results
    )

    if args.strict and has_contradiction:
        return 1
    if args.preflight and confirmed:
        return 1
    return 0


def preflight(repo_root=None, target=None):
    """Opt-in preflight entry point. Returns 0 on success, 1 on confirmed contradiction."""
    root = Path(repo_root).resolve() if repo_root is not None else REPO_ROOT_DEFAULT
    if target is not None:
        t = Path(target)
        if not t.is_absolute():
            t = (root / t).resolve()
        results = [audit_target(t, root)]
    else:
        results = audit_all(root)
    confirmed = any(
        any(f.get("kind") == "execution_profile_mismatch" for f in r.get("findings", []))
        for r in results
    )
    return 1 if confirmed else 0


def run_preflight(*args, **kwargs):
    return preflight(*args, **kwargs)


if __name__ == "__main__":
    sys.exit(main())