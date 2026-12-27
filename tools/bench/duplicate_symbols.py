#!/usr/bin/env python3
"""Read-only duplicate global symbol analyzer (FB-020).

Detects potentially conflicting global symbol definitions across ELF objects,
executables, and static archives without executing inspected binaries. Reuses
read-only ELF/ar metadata inspection from tools/bench/symbol_dependencies.py.

Exit codes:
  0  Analysis/comparison completed and configured policies satisfied.
  1  Explicit conflict policy or regression threshold violated.
  2  Missing, invalid, unsupported, or insufficient inspection evidence.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Set, Tuple

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from bench.symbol_dependencies import (  # noqa: E402
    AnalysisError,
    ArtifactMetadata,
    inspect_artifact_metadata,
    resolve_nm_tool,
)

EXIT_OK = 0
EXIT_CONFLICT_OR_POLICY = 1
EXIT_INVALID = 2

DEFAULT_TIMEOUT_SECONDS = 30

# nm -S BSD format: [addr [size]] TYPE NAME
_NM_SIZE_LINE_RE = re.compile(
    r"^(?:([0-9a-fA-Fx]+)\s+(?:([0-9a-fA-Fx]+)\s+)?)?([A-Za-z?])\s+([^\s]+)(?:\s.*)?$"
)

STRONG_GLOBAL_TYPES = frozenset({"T", "D", "R", "B", "G", "S", "A", "I"})
WEAK_GLOBAL_TYPES = frozenset({"W", "V"})
COMMON_TYPES = frozenset({"C"})
LOCAL_TYPES = frozenset({"t", "d", "r", "b", "g", "s", "a", "n"})
UNDEFINED_TYPES = frozenset({"U", "w", "v"})


@dataclass(frozen=True)
class DefinedOrRefSymbol:
    name: str
    nm_type: str
    binding: str  # global | weak | local | undefined
    strength: str  # strong | weak | common | local | undefined
    artifact: str
    artifact_type: str
    namespace: str
    member: Optional[str] = None
    size_bytes: Optional[int] = None

    def to_dict(self) -> Dict[str, Any]:
        d: Dict[str, Any] = {
            "name": self.name,
            "nm_type": self.nm_type,
            "binding": self.binding,
            "strength": self.strength,
            "artifact": self.artifact,
            "artifact_type": self.artifact_type,
            "namespace": self.namespace,
        }
        if self.member is not None:
            d["member"] = self.member
        if self.size_bytes is not None:
            d["size_bytes"] = self.size_bytes
        return d


def run_nm_with_sizes(tool: str, artifact: Path, timeout: int = DEFAULT_TIMEOUT_SECONDS) -> str:
    """Invoke nm -S read-only with bounded timeout."""
    cmd = [tool, "-S", str(artifact)]
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            errors="replace",
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise AnalysisError(f"Inspection tool timed out after {timeout}s: {' '.join(cmd)}") from exc
    except OSError as exc:
        raise AnalysisError(f"Failed to invoke {tool}: {exc}") from exc

    if proc.returncode != 0:
        raise AnalysisError(f"Inspection tool {tool} failed (exit {proc.returncode}): {proc.stderr.strip()}")
    return proc.stdout


def parse_nm_symbols(
    output: str,
    meta: ArtifactMetadata,
    namespace: str,
) -> List[DefinedOrRefSymbol]:
    symbols: List[DefinedOrRefSymbol] = []
    current_member: Optional[str] = None

    for raw in output.splitlines():
        line = raw.rstrip()
        if not line.strip():
            continue
        stripped = line.strip()
        if stripped.endswith(":") and " " not in stripped[:-1]:
            current_member = Path(stripped[:-1]).name
            continue

        m = _NM_SIZE_LINE_RE.match(line)
        if not m:
            continue
        _addr_s, size_s, nm_type, name = m.groups()
        size_val: Optional[int] = None
        if size_s is not None:
            try:
                size_val = int(size_s, 16)
            except ValueError:
                size_val = None

        if nm_type in STRONG_GLOBAL_TYPES:
            binding, strength = "global", "strong"
        elif nm_type in WEAK_GLOBAL_TYPES:
            binding, strength = "weak", "weak"
        elif nm_type in COMMON_TYPES:
            binding, strength = "global", "common"
        elif nm_type in LOCAL_TYPES:
            binding, strength = "local", "local"
        elif nm_type in UNDEFINED_TYPES:
            binding = "weak" if nm_type in ("w", "v") else "global"
            strength = "undefined"
        else:
            binding, strength = "unknown", "unknown"

        symbols.append(
            DefinedOrRefSymbol(
                name=name,
                nm_type=nm_type,
                binding=binding,
                strength=strength,
                artifact=meta.path,
                artifact_type=meta.artifact_type,
                namespace=namespace,
                member=current_member,
                size_bytes=size_val,
            )
        )
    return symbols


def _matches(pattern: str, name: str) -> bool:
    if any(ch in pattern for ch in "*?["):
        return fnmatch.fnmatchcase(name, pattern)
    return pattern == name


def _is_allowed(name: str, allow: Sequence[str], deny: Sequence[str]) -> Tuple[bool, Optional[str]]:
    for d in deny:
        if _matches(d, name):
            return False, d
    for a in allow:
        if _matches(a, name):
            return True, a
    return False, None


def analyze_namespaces(
    namespace_artifacts: Dict[str, Sequence[Path]],
    explicit_nm: Optional[str] = None,
    allow: Sequence[str] = (),
    deny: Sequence[str] = (),
    timeout: int = DEFAULT_TIMEOUT_SECONDS,
) -> Dict[str, Any]:
    if not namespace_artifacts:
        raise AnalysisError("At least one artifact must be provided")

    all_records: List[DefinedOrRefSymbol] = []
    inspected_artifacts: List[Dict[str, Any]] = []
    tools_used: Set[str] = set()

    for ns in sorted(namespace_artifacts):
        for art_path in namespace_artifacts[ns]:
            meta = inspect_artifact_metadata(art_path)
            if meta.artifact_type != "static_archive" and meta.stripped and not meta.has_dynsym:
                raise AnalysisError(
                    f"Artifact {art_path} is stripped and lacks .symtab/.dynsym; "
                    "cannot verify absence of duplicate symbols"
                )
            tool = resolve_nm_tool(explicit_nm, meta.architecture)
            tools_used.add(tool)
            out = run_nm_with_sizes(tool, art_path, timeout=timeout)
            parsed = parse_nm_symbols(out, meta, namespace=ns)
            if meta.artifact_type == "static_archive" and not parsed:
                raise AnalysisError(f"Static archive {art_path} yielded no readable symbols")
            all_records.extend(parsed)
            inspected_artifacts.append({
                "path": meta.path,
                "type": meta.artifact_type,
                "architecture": meta.architecture,
                "namespace": ns,
            })

    strong_conflicts: List[Dict[str, Any]] = []
    potential_archive_conflicts: List[Dict[str, Any]] = []
    strong_weak_overlaps: List[Dict[str, Any]] = []
    weak_overlaps: List[Dict[str, Any]] = []
    common_symbols: List[Dict[str, Any]] = []
    local_collisions: List[Dict[str, Any]] = []
    policy_violations: List[Dict[str, Any]] = []

    by_ns_name: Dict[Tuple[str, str], List[DefinedOrRefSymbol]] = {}
    for rec in all_records:
        by_ns_name.setdefault((rec.namespace, rec.name), []).append(rec)

    for (ns, sym_name) in sorted(by_ns_name):
        entries = by_ns_name[(ns, sym_name)]
        strongs = [e for e in entries if e.strength == "strong"]
        weaks = [e for e in entries if e.strength == "weak"]
        commons = [e for e in entries if e.strength == "common"]
        locals_ = [e for e in entries if e.strength == "local"]

        allowed, matched_rule = _is_allowed(sym_name, allow, deny)

        if len(strongs) >= 2:
            all_non_archive = all(e.artifact_type != "static_archive" for e in strongs)
            conflict_obj = {
                "symbol": sym_name,
                "namespace": ns,
                "classification": "demonstrated_strong_conflict" if all_non_archive else "potential_archive_strong_conflict",
                "definitions": [e.to_dict() for e in strongs],
                "allowed_by_policy": allowed,
            }
            if all_non_archive:
                strong_conflicts.append(conflict_obj)
            else:
                potential_archive_conflicts.append(conflict_obj)
            if not allowed:
                policy_violations.append({
                    "symbol": sym_name,
                    "namespace": ns,
                    "kind": conflict_obj["classification"],
                    "reason": f"Matched deny rule '{matched_rule}'" if matched_rule and not allowed else "Multiple strong global definitions",
                })
        elif len(strongs) >= 1 and len(weaks) >= 1:
            strong_weak_overlaps.append({
                "symbol": sym_name,
                "namespace": ns,
                "classification": "strong_overrides_weak",
                "definitions": [e.to_dict() for e in strongs + weaks],
            })
        elif len(weaks) >= 2:
            weak_overlaps.append({
                "symbol": sym_name,
                "namespace": ns,
                "classification": "multiple_weak_definitions",
                "definitions": [e.to_dict() for e in weaks],
            })

        if commons:
            common_symbols.append({
                "symbol": sym_name,
                "namespace": ns,
                "definitions": [e.to_dict() for e in commons],
            })
        if len(locals_) >= 2:
            local_collisions.append({
                "symbol": sym_name,
                "namespace": ns,
                "count": len(locals_),
            })

    undefined_refs = sorted(
        {r.name for r in all_records if r.strength == "undefined"}
    )

    return {
        "schema_version": 1,
        "inspection_tools": sorted(tools_used),
        "artifacts": inspected_artifacts,
        "summary": {
            "total_symbol_records": len(all_records),
            "demonstrated_strong_conflicts": len(strong_conflicts),
            "potential_archive_conflicts": len(potential_archive_conflicts),
            "strong_weak_overlaps": len(strong_weak_overlaps),
            "weak_overlaps": len(weak_overlaps),
            "common_symbols": len(common_symbols),
            "local_same_name": len(local_collisions),
            "undefined_references": len(undefined_refs),
            "policy_violations": len(policy_violations),
        },
        "demonstrated_strong_conflicts": strong_conflicts,
        "potential_archive_conflicts": potential_archive_conflicts,
        "strong_weak_overlaps": strong_weak_overlaps,
        "weak_overlaps": weak_overlaps,
        "common_symbols": common_symbols,
        "local_same_name": local_collisions,
        "undefined_references": undefined_refs,
        "policy_violations": policy_violations,
    }


def compare_symbol_reports(baseline: Dict[str, Any], candidate: Dict[str, Any]) -> Dict[str, Any]:
    b_conflicts = {
        (c["namespace"], c["symbol"]): c
        for c in baseline["demonstrated_strong_conflicts"] + baseline["potential_archive_conflicts"]
    }
    c_conflicts = {
        (c["namespace"], c["symbol"]): c
        for c in candidate["demonstrated_strong_conflicts"] + candidate["potential_archive_conflicts"]
    }
    new_conflicts = [c_conflicts[k] for k in sorted(set(c_conflicts) - set(b_conflicts))]
    resolved_conflicts = [b_conflicts[k] for k in sorted(set(b_conflicts) - set(c_conflicts))]

    b_sw = {(c["namespace"], c["symbol"]): c for c in baseline["strong_weak_overlaps"] + baseline["weak_overlaps"]}
    c_sw = {(c["namespace"], c["symbol"]): c for c in candidate["strong_weak_overlaps"] + candidate["weak_overlaps"]}

    return {
        "schema_version": 1,
        "summary": {
            "new_conflicts": len(new_conflicts),
            "resolved_conflicts": len(resolved_conflicts),
            "new_weak_or_override_overlaps": len(set(c_sw) - set(b_sw)),
            "resolved_weak_or_override_overlaps": len(set(b_sw) - set(c_sw)),
        },
        "new_conflicts": new_conflicts,
        "resolved_conflicts": resolved_conflicts,
    }


def format_analyze_text(report: Dict[str, Any]) -> str:
    s = report["summary"]
    lines = [
        f"Artifacts inspected: {len(report['artifacts'])} | Tools: {', '.join(report['inspection_tools'])}",
        (
            f"Strong conflicts: demonstrated={s['demonstrated_strong_conflicts']}, "
            f"potential_archive={s['potential_archive_conflicts']} | "
            f"strong+weak={s['strong_weak_overlaps']}, weak+weak={s['weak_overlaps']}, "
            f"common={s['common_symbols']}, local_same_name={s['local_same_name']}"
        ),
    ]
    for c in report["demonstrated_strong_conflicts"] + report["potential_archive_conflicts"]:
        locs = ", ".join(
            f"{Path(d['artifact']).name}" + (f":{d['member']}" if d.get("member") else "")
            for d in c["definitions"]
        )
        lines.append(f"  ! [{c['namespace']}] {c['symbol']} ({c['classification']}): {locs}")
    return "\n".join(lines)


def _build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--format", choices=("text", "json"), default="text", help="Output format")
    common.add_argument("--nm", default=None, help="Explicit path to nm / llvm-nm")
    common.add_argument("--allow", action="append", default=[], help="Allowlist symbol pattern")
    common.add_argument("--deny", action="append", default=[], help="Denylist symbol pattern (precedence)")
    common.add_argument("--timeout", type=int, default=DEFAULT_TIMEOUT_SECONDS, help="Tool timeout (s)")

    parser = argparse.ArgumentParser(
        prog="duplicate_symbols.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_an = sub.add_parser("analyze", parents=[common], help="Analyze duplicate global symbols")
    p_an.add_argument("artifacts", nargs="*", type=Path, help="Artifacts in default link namespace")
    p_an.add_argument(
        "--namespace",
        action="append",
        default=[],
        help="Named link namespace: NAME=path1,path2",
    )
    p_an.add_argument("--fail-on-strong-conflict", action="store_true", help="Exit 1 on strong duplicate conflict")
    p_an.add_argument("--fail-on-weak-conflict", action="store_true", help="Exit 1 on weak overlap")

    p_cmp = sub.add_parser("compare", parents=[common], help="Compare two saved JSON reports")
    p_cmp.add_argument("baseline", type=Path, help="Baseline JSON report")
    p_cmp.add_argument("candidate", type=Path, help="Candidate JSON report")
    p_cmp.add_argument("--fail-on-new-conflict", action="store_true", help="Exit 1 on new conflicts")
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_OK if exc.code == 0 else EXIT_INVALID

    try:
        if args.command == "analyze":
            ns_map: Dict[str, List[Path]] = {}
            if args.artifacts:
                ns_map["default"] = list(args.artifacts)
            for spec in args.namespace:
                if "=" not in spec:
                    raise AnalysisError(f"Invalid --namespace '{spec}'; expected NAME=p1,p2")
                ns_name, paths_str = spec.split("=", 1)
                ns_map.setdefault(ns_name.strip(), []).extend(
                    Path(p.strip()) for p in paths_str.split(",") if p.strip()
                )
            report = analyze_namespaces(
                ns_map,
                explicit_nm=args.nm,
                allow=args.allow,
                deny=args.deny,
                timeout=args.timeout,
            )
            if args.format == "json":
                print(json.dumps(report, indent=2, sort_keys=True))
            else:
                print(format_analyze_text(report))

            s = report["summary"]
            if args.fail_on_strong_conflict and s["policy_violations"] > 0:
                return EXIT_CONFLICT_OR_POLICY
            if args.fail_on_weak_conflict and (s["strong_weak_overlaps"] + s["weak_overlaps"]) > 0:
                return EXIT_CONFLICT_OR_POLICY
            return EXIT_OK

        for p in (args.baseline, args.candidate):
            if not p.is_file():
                raise AnalysisError(f"Report file not found: {p}")
        base = json.loads(args.baseline.read_text(encoding="utf-8"))
        cand = json.loads(args.candidate.read_text(encoding="utf-8"))
        diff = compare_symbol_reports(base, cand)
        if args.format == "json":
            print(json.dumps(diff, indent=2, sort_keys=True))
        else:
            print(
                f"New conflicts: {diff['summary']['new_conflicts']} | "
                f"Resolved: {diff['summary']['resolved_conflicts']}"
            )
        if args.fail_on_new_conflict and diff["summary"]["new_conflicts"] > 0:
            return EXIT_CONFLICT_OR_POLICY
        return EXIT_OK
    except (AnalysisError, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_INVALID


if __name__ == "__main__":
    raise SystemExit(main())
