#!/usr/bin/env python3
"""Offline SDK artifact, sysroot and public-header checks."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any, Dict

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.sdk.sdk_checks import (  # noqa: E402
    ALL_LIBRARIES,
    SdkToolError,
    audit_public_headers,
    display_path,
    validate_artifact_set,
)


def _status_rank(status: str) -> int:
    return {"VALID": 0, "UNRESOLVED": 1, "INVALID": 2}.get(status, 2)


def _worst_status(*statuses: str) -> str:
    return max(statuses, key=_status_rank) if statuses else "VALID"


def _print_json(data: Dict[str, Any]) -> None:
    print(json.dumps(data, indent=2, sort_keys=True))


def _exit_code(status: str, strict: bool) -> int:
    if status == "INVALID":
        return 1
    if strict and status == "UNRESOLVED":
        return 1
    return 0


def _cmd_check_artifacts(args: argparse.Namespace) -> int:
    root = Path(args.repo_root).resolve() if args.repo_root else REPO_ROOT
    report = validate_artifact_set(
        Path(args.sdk_dir),
        expected_arch=args.expected_arch,
        expected_backend=args.expected_backend,
        expected_version=args.expected_version,
        expected_profile=args.expected_profile,
        expected_memory_model=args.expected_memory_model,
        expected_build_type=args.expected_build_type,
        expected_preset=args.expected_preset,
        required_libraries=args.required_libraries,
        manifest_path=Path(args.manifest) if args.manifest else None,
        repo_root=root,
        allow_missing_manifest=args.allow_missing_manifest,
        require_provenance=args.require_provenance,
    )
    if args.quiet:
        if report["status"] == "INVALID":
            for finding in report["findings"]:
                if finding["severity"] == "ERROR":
                    print(f"Error [{finding['code']}]: {finding['message']}", file=sys.stderr)
    elif args.json:
        _print_json(report)
    else:
        print(f"SDK artifacts: {report['status']} ({report['summary']})")
        for finding in report["findings"]:
            print(f"  {finding['severity']} {finding['code']}: {finding['message']}")
    return _exit_code(report["status"], args.strict)


def _cmd_check_sysroot(args: argparse.Namespace) -> int:
    root = Path(args.repo_root).resolve() if args.repo_root else REPO_ROOT
    sysroot = Path(args.sysroot)
    artifacts = validate_artifact_set(
        sysroot,
        expected_arch=args.expected_arch,
        expected_backend=args.expected_backend,
        expected_version=args.expected_version,
        expected_profile=args.expected_profile,
        expected_memory_model=args.expected_memory_model,
        expected_build_type=args.expected_build_type,
        expected_preset=args.expected_preset,
        required_libraries=args.required_libraries,
        repo_root=root,
        allow_missing_manifest=args.allow_missing_manifest,
        require_provenance=args.require_provenance,
    )
    headers = audit_public_headers(repo_root=root, sysroot=sysroot) if args.headers else None
    status = _worst_status(artifacts["status"], headers["status"] if headers else "VALID")
    report = {
        "schema_version": 1,
        "tool": "tools/sdk/check_sdk.py",
        "sysroot": display_path(sysroot, root),
        "status": status,
        "artifacts": artifacts,
        "public_headers": headers,
    }
    if args.quiet:
        if status == "INVALID":
            print(f"SDK sysroot check failed with status {status}", file=sys.stderr)
    elif args.json:
        _print_json(report)
    else:
        print(f"SDK sysroot: {status}")
        print(f"  artifacts: {artifacts['status']} {artifacts['summary']}")
        for finding in artifacts["findings"]:
            print(f"    {finding['severity']} {finding['code']}: {finding['message']}")
        if headers:
            print(f"  public headers: {headers['status']} {headers['summary']}")
            for finding in headers["findings"]:
                print(f"    {finding['severity']} {finding['code']}: {finding['message']}")
    return _exit_code(status, args.strict)


def _cmd_audit_headers(args: argparse.Namespace) -> int:
    root = Path(args.repo_root).resolve() if args.repo_root else REPO_ROOT
    report = audit_public_headers(
        repo_root=root,
        sysroot=Path(args.sysroot) if args.sysroot else None,
    )
    if args.json:
        _print_json(report)
    else:
        print(f"SDK public headers: {report['status']} ({report['summary']})")
        print(f"  authority: {report['authority']} (static check; compile check not run)")
        for finding in report["findings"]:
            location = finding.get("header") or finding.get("source") or ""
            print(f"  {finding['severity']} {finding['code']} [{location}]: {finding['message']}")
    return _exit_code(report["status"], args.strict)


def _add_artifact_options(parser: argparse.ArgumentParser, include_sdk_dir: bool = False) -> None:
    if include_sdk_dir:
        parser.add_argument("--sdk-dir", required=True, help="SDK build or sysroot directory")
    parser.add_argument("--manifest", help="Manifest path (default: <dir>/manifest.json)")
    parser.add_argument("--expected-arch", help="Expected architecture")
    parser.add_argument("--expected-backend", help="Expected backend (HOST or NATIVE)")
    parser.add_argument("--expected-version", help="Expected SDK version")
    parser.add_argument("--expected-profile", help="Expected device profile")
    parser.add_argument("--expected-memory-model", help="Expected NATIVE memory model (MMU_FULL, MMU_LITE, MPU_ONLY)")
    parser.add_argument("--expected-build-type", help="Expected CMake build type")
    parser.add_argument("--expected-preset", help="Expected configure preset")
    parser.add_argument(
        "--required-libraries",
        nargs="*",
        default=list(ALL_LIBRARIES),
        help="Required library names (without lib prefix or .a suffix)",
    )
    parser.add_argument("--allow-missing-manifest", action="store_true", help="Allow a HOST quick-start library set without a manifest")
    parser.add_argument("--require-provenance", action="store_true", help="Fail when the manifest is missing")
    parser.add_argument("--repo-root", default=None, help="Repository root for version/preset checks")
    parser.add_argument("--json", action="store_true", help="Print deterministic JSON")
    parser.add_argument("--strict", action="store_true", help="Fail also on UNRESOLVED findings")
    parser.add_argument("--quiet", action="store_true", help="Print only errors")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Bharat-OS SDK artifact and public-header checker")
    subparsers = parser.add_subparsers(dest="command", required=True)

    p_art = subparsers.add_parser("check-artifacts", help="Validate an installed or prebuilt SDK library set")
    _add_artifact_options(p_art, include_sdk_dir=True)
    p_art.set_defaults(func=_cmd_check_artifacts)

    p_sys = subparsers.add_parser("check-sysroot", help="Validate a sysroot manifest, artifacts and headers")
    p_sys.add_argument("--sysroot", required=True, help="Installed sysroot directory")
    p_sys.add_argument("--headers", action="store_true", help="Also audit public headers in the sysroot")
    p_sys.add_argument("--manifest", help="Manifest path (default: <sysroot>/manifest.json)")
    p_sys.add_argument("--expected-arch")
    p_sys.add_argument("--expected-backend")
    p_sys.add_argument("--expected-version")
    p_sys.add_argument("--expected-profile")
    p_sys.add_argument("--expected-memory-model")
    p_sys.add_argument("--expected-build-type")
    p_sys.add_argument("--expected-preset")
    p_sys.add_argument("--required-libraries", nargs="*", default=list(ALL_LIBRARIES))
    p_sys.add_argument("--allow-missing-manifest", action="store_true")
    p_sys.add_argument("--require-provenance", action="store_true")
    p_sys.add_argument("--repo-root", default=None)
    p_sys.add_argument("--json", action="store_true")
    p_sys.add_argument("--strict", action="store_true")
    p_sys.add_argument("--quiet", action="store_true")
    p_sys.set_defaults(func=_cmd_check_sysroot)

    p_hdr = subparsers.add_parser("audit-headers", help="Statically audit public header dependencies")
    p_hdr.add_argument("--repo-root", default=None)
    p_hdr.add_argument("--sysroot", help="Audit installed headers in a sysroot instead of source layout")
    p_hdr.add_argument("--json", action="store_true")
    p_hdr.add_argument("--strict", action="store_true")
    p_hdr.set_defaults(func=_cmd_audit_headers)
    return parser


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except SdkToolError as exc:
        print(f"Error [{exc.code}]: {exc.message}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
