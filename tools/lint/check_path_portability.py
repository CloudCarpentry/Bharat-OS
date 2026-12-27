#!/usr/bin/env python3
"""Bharat-OS Cross-Platform Repository Portability Checker.

Read-only checker for tracked repository paths. It uses Git's tracked-file
inventory (`git ls-files -z`) as the authoritative input and detects names or
paths that are incompatible with Windows, Linux, WSL or macOS.

The checker never depends on the host filesystem accepting the tested names,
so it can run on any host operating system. It only reports findings and never
renames or modifies files.

Exit codes:
  0 - no blocking portability violations (warnings are non-blocking unless
      strict mode is enabled)
  1 - portability violations detected (or warnings with --strict)
  2 - checker execution or inventory error
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import unicodedata
from pathlib import Path

TOOL_NAME = "check_path_portability"
SCHEMA_VERSION = 1

DEFAULT_MAX_PATH_LENGTH = 240

EXIT_SUCCESS = 0
EXIT_VIOLATIONS = 1
EXIT_ERROR = 2

SEVERITY_VIOLATION = "violation"
SEVERITY_WARNING = "warning"

CATEGORY_CASE_COLLISION = "case-collision"
CATEGORY_FILE_DIRECTORY_COLLISION = "file-directory-collision"
CATEGORY_WINDOWS_RESERVED_NAME = "windows-reserved-name"
CATEGORY_WINDOWS_INVALID_CHARACTER = "windows-invalid-character"
CATEGORY_CONTROL_CHARACTER = "control-character"
CATEGORY_TRAILING_SPACE_OR_PERIOD = "trailing-space-or-period"
CATEGORY_TRAILING_NORMALIZATION_COLLISION = "trailing-normalization-collision"
CATEGORY_UNICODE_NORMALIZATION_COLLISION = "unicode-normalization-collision"
CATEGORY_PATH_LENGTH_WARNING = "path-length-warning"

WINDOWS_RESERVED_NAMES = frozenset(
    ["CON", "PRN", "AUX", "NUL"]
    + [f"COM{i}" for i in range(1, 10)]
    + [f"LPT{i}" for i in range(1, 10)]
)

WINDOWS_INVALID_CHARACTERS = frozenset('<>:"/\\|?*')


class InventoryError(Exception):
    """Raised when the Git tracked-file inventory cannot be obtained."""


def _decode_git_path(raw: bytes) -> str:
    """Decode a Git path deterministically, preserving valid UTF-8."""
    return raw.decode("utf-8", errors="backslashreplace")


def parse_git_inventory(data: bytes) -> list[str]:
    """Parse null-delimited `git ls-files -z` output into tracked paths."""
    paths: list[str] = []
    for entry in data.split(b"\0"):
        if not entry:
            continue
        paths.append(_decode_git_path(entry))
    return paths


def collect_tracked_paths(repo_root: str | Path) -> list[str]:
    """Return the tracked paths reported by Git for `repo_root`.

    Raises InventoryError when Git is missing, the path is not a Git
    repository root, or the inventory command fails.
    """
    root = Path(repo_root)
    if not root.is_dir():
        raise InventoryError(f"repository root is not a directory: {repo_root}")

    try:
        top = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "--show-toplevel"],
            check=False,
            capture_output=True,
        )
    except FileNotFoundError as exc:
        raise InventoryError("Git executable not found in PATH") from exc
    except OSError as exc:
        raise InventoryError(f"could not execute Git: {exc}") from exc

    if top.returncode != 0:
        detail = top.stderr.decode("utf-8", errors="replace").strip()
        raise InventoryError(
            f"not a valid Git repository: {repo_root}"
            + (f" ({detail})" if detail else "")
        )

    try:
        top_path = Path(top.stdout.decode("utf-8", errors="replace").strip()).resolve()
        root_path = root.resolve()
    except OSError as exc:
        raise InventoryError(f"could not resolve repository root: {exc}") from exc

    if top_path != root_path:
        raise InventoryError(
            f"--repo-root must be the Git repository root: {repo_root}"
        )

    try:
        result = subprocess.run(
            ["git", "-C", str(root), "ls-files", "-z"],
            check=False,
            capture_output=True,
        )
    except FileNotFoundError as exc:
        raise InventoryError("Git executable not found in PATH") from exc
    except OSError as exc:
        raise InventoryError(f"could not execute Git: {exc}") from exc

    if result.returncode != 0:
        detail = result.stderr.decode("utf-8", errors="replace").strip()
        raise InventoryError(
            "git ls-files failed"
            + (f": {detail}" if detail else f" with exit code {result.returncode}")
        )

    return parse_git_inventory(result.stdout)


def _nfc(text: str) -> str:
    return unicodedata.normalize("NFC", text)


def _case_key_component(component: str) -> str:
    """Conservative Unicode case-folded component key.

    Unicode normalization is intentionally not applied here so that
    normalization collisions are reported separately from case collisions.
    """
    return component.casefold()


def _strip_key_component(component: str) -> str:
    """Case-folded key after Windows trailing space and period removal."""
    return _case_key_component(component.rstrip(" ."))


def _node_key(parts: tuple[str, ...], component_fn) -> str:
    return "/".join(component_fn(part) for part in parts)


def _is_reserved_windows_name(component: str) -> bool:
    stripped = _nfc(component).rstrip(" .")
    base = stripped.split(".", 1)[0].rstrip(" ")
    return base.upper() in WINDOWS_RESERVED_NAMES


class _Node:
    __slots__ = ("raw", "parts", "is_file", "paths")

    def __init__(self, raw: str, parts: tuple[str, ...], is_file: bool) -> None:
        self.raw = raw
        self.parts = parts
        self.is_file = is_file
        self.paths: set[str] = set()


def _make_finding(
    category: str,
    severity: str,
    paths: list[str] | tuple[str, ...],
    normalized_path: str | None,
    message: str,
    suggested_action: str,
    component: str | None = None,
) -> dict:
    ordered_paths = sorted(set(paths))
    finding = {
        "category": category,
        "severity": severity,
        "path": ordered_paths[0] if ordered_paths else "",
        "paths": ordered_paths,
        "normalized_path": normalized_path,
        "component": component,
        "message": message,
        "suggested_action": suggested_action,
    }
    return finding


def _finding_sort_key(finding: dict) -> tuple:
    return (
        finding["category"],
        tuple(finding["paths"]),
        finding["normalized_path"] or "",
        finding["component"] or "",
        finding["message"],
    )


def _collect_nodes(paths: list[str]) -> dict[str, _Node]:
    nodes: dict[str, _Node] = {}
    for path in paths:
        parts = tuple(path.split("/"))
        for index in range(len(parts)):
            prefix_parts = parts[: index + 1]
            raw = "/".join(prefix_parts)
            is_file = index == len(parts) - 1
            node = nodes.get(raw)
            if node is None:
                node = _Node(raw, prefix_parts, is_file)
                nodes[raw] = node
            elif is_file:
                node.is_file = True
            node.paths.add(path)
    return nodes


def _collision_finding(
    category: str,
    nodes: list[_Node],
    normalized_path: str,
    entry_kind: str,
    message: str,
    suggested_action: str,
) -> dict:
    affected: set[str] = set()
    for node in nodes:
        affected.update(node.paths)
    return _make_finding(
        category=category,
        severity=SEVERITY_VIOLATION,
        paths=sorted(affected),
        normalized_path=normalized_path,
        message=message,
        suggested_action=suggested_action,
        component=entry_kind,
    )


def _check_case_collisions(nodes: dict[str, _Node]) -> list[dict]:
    groups: dict[str, list[_Node]] = {}
    for node in nodes.values():
        key = _node_key(node.parts, _case_key_component)
        groups.setdefault(key, []).append(node)

    findings: list[dict] = []
    for key in sorted(groups):
        group = sorted(groups[key], key=lambda n: n.raw)
        if len(group) < 2:
            continue
        files = [node for node in group if node.is_file]
        dirs = [node for node in group if not node.is_file]

        if files and dirs:
            findings.append(
                _collision_finding(
                    CATEGORY_FILE_DIRECTORY_COLLISION,
                    group,
                    key,
                    "file-vs-directory",
                    "A file and a directory resolve to the same case-insensitive path.",
                    "Rename the file or directory so one is not a case variant of the other.",
                )
            )
        if len(files) > 1:
            findings.append(
                _collision_finding(
                    CATEGORY_CASE_COLLISION,
                    files,
                    key,
                    "file",
                    "Tracked files differ only by letter case.",
                    "Rename the files so every path is unique without regard to case.",
                )
            )
        if len(dirs) > 1:
            findings.append(
                _collision_finding(
                    CATEGORY_CASE_COLLISION,
                    dirs,
                    key,
                    "directory",
                    "Tracked directories differ only by letter case.",
                    "Rename the directories so every path is unique without regard to case.",
                )
            )
    return findings


def _check_trailing_normalization_collisions(nodes: dict[str, _Node]) -> list[dict]:
    groups: dict[str, list[_Node]] = {}
    for node in nodes.values():
        key = _node_key(node.parts, _strip_key_component)
        groups.setdefault(key, []).append(node)

    findings: list[dict] = []
    for key in sorted(groups):
        group = sorted(groups[key], key=lambda n: n.raw)
        if len(group) < 2:
            continue
        # Sub-group by the case-only key. A collision here means trailing
        # spaces or periods caused paths that differ beyond case to collide.
        case_keys = {
            _node_key(node.parts, _case_key_component) for node in group
        }
        if len(case_keys) < 2:
            continue
        findings.append(
            _collision_finding(
                CATEGORY_TRAILING_NORMALIZATION_COLLISION,
                group,
                key,
                "trailing-space-or-period",
                "Windows trailing space or period removal makes these paths collide.",
                "Remove trailing spaces and periods from the affected path components.",
            )
        )
    return findings


def _check_unicode_normalization_collisions(nodes: dict[str, _Node]) -> list[dict]:
    groups: dict[str, list[_Node]] = {}
    for node in nodes.values():
        key = _node_key(node.parts, lambda part: _nfc(part).casefold())
        groups.setdefault(key, []).append(node)

    findings: list[dict] = []
    for key in sorted(groups):
        group = sorted(groups[key], key=lambda n: n.raw)
        if len(group) < 2:
            continue
        if not any(_node_key(node.parts, _nfc) != node.raw for node in group):
            # Pure case differences are reported as case collisions instead.
            continue
        findings.append(
            _collision_finding(
                CATEGORY_UNICODE_NORMALIZATION_COLLISION,
                group,
                key,
                "unicode-normalization",
                "Tracked paths use different Unicode normalization forms for the same name.",
                "Rename paths to one consistent Unicode normalization form (prefer NFC).",
            )
        )
    return findings


def _check_component_rules(paths: list[str]) -> list[dict]:
    findings: list[dict] = []
    for path in sorted(paths):
        for component in path.split("/"):
            if not component:
                continue

            if _is_reserved_windows_name(component):
                findings.append(
                    _make_finding(
                        CATEGORY_WINDOWS_RESERVED_NAME,
                        SEVERITY_VIOLATION,
                        [path],
                        None,
                        f"Component {component!r} is a Windows-reserved device name.",
                        "Rename the component so it does not match a reserved Windows device name.",
                        component=component,
                    )
                )

            invalid_chars = sorted(
                {ch for ch in component if ch in WINDOWS_INVALID_CHARACTERS}
            )
            if invalid_chars:
                rendered = ", ".join(repr(ch) for ch in invalid_chars)
                findings.append(
                    _make_finding(
                        CATEGORY_WINDOWS_INVALID_CHARACTER,
                        SEVERITY_VIOLATION,
                        [path],
                        None,
                        f"Component {component!r} contains Windows-prohibited characters: {rendered}.",
                        "Rename the component to remove characters prohibited on Windows.",
                        component=component,
                    )
                )

            control_chars = sorted(
                {ch for ch in component if ord(ch) < 32}
            )
            if control_chars:
                rendered = ", ".join(f"0x{ord(ch):02X}" for ch in control_chars)
                findings.append(
                    _make_finding(
                        CATEGORY_CONTROL_CHARACTER,
                        SEVERITY_VIOLATION,
                        [path],
                        None,
                        f"Component {component!r} contains ASCII control characters: {rendered}.",
                        "Rename the component to remove ASCII control characters.",
                        component=component,
                    )
                )

            if component.endswith(" ") or component.endswith("."):
                findings.append(
                    _make_finding(
                        CATEGORY_TRAILING_SPACE_OR_PERIOD,
                        SEVERITY_VIOLATION,
                        [path],
                        None,
                        f"Component {component!r} has a trailing space or period.",
                        "Rename the component to remove trailing spaces and periods.",
                        component=component,
                    )
                )
    return findings


def _check_path_lengths(paths: list[str], max_path_length: int) -> list[dict]:
    findings: list[dict] = []
    for path in sorted(paths):
        length = len(path)
        if length > max_path_length:
            findings.append(
                _make_finding(
                    CATEGORY_PATH_LENGTH_WARNING,
                    SEVERITY_WARNING,
                    [path],
                    None,
                    f"Repository-relative path length {length} exceeds warning limit {max_path_length}.",
                    "Shorten the path if it may exceed a platform path-length limit.",
                )
            )
    return findings


def check_paths(
    paths: list[str], max_path_length: int = DEFAULT_MAX_PATH_LENGTH
) -> dict:
    """Check a list of repository-relative tracked paths.

    Returns a report dictionary with sorted findings and counts.
    """
    unique_paths = sorted(set(paths))
    nodes = _collect_nodes(unique_paths)

    violations: list[dict] = []
    violations.extend(_check_case_collisions(nodes))
    violations.extend(_check_trailing_normalization_collisions(nodes))
    violations.extend(_check_unicode_normalization_collisions(nodes))
    violations.extend(_check_component_rules(unique_paths))
    violations.sort(key=_finding_sort_key)

    warnings = _check_path_lengths(unique_paths, max_path_length)
    warnings.sort(key=_finding_sort_key)

    return {
        "scanned_paths": len(unique_paths),
        "violation_count": len(violations),
        "warning_count": len(warnings),
        "violations": violations,
        "warnings": warnings,
    }


def _build_json_output(report: dict, strict: bool, max_path_length: int) -> dict:
    return {
        "tool": TOOL_NAME,
        "schema_version": SCHEMA_VERSION,
        "strict": strict,
        "max_path_length": max_path_length,
        "scanned_paths": report["scanned_paths"],
        "violation_count": report["violation_count"],
        "warning_count": report["warning_count"],
        "violations": report["violations"],
        "warnings": report["warnings"],
    }


def _format_finding(finding: dict) -> list[str]:
    label = "[VIOLATION]" if finding["severity"] == SEVERITY_VIOLATION else "[WARNING]"
    lines = [f"{label} {finding['category']}: {finding['path']}"]
    if len(finding["paths"]) > 1:
        lines.append(f"  paths: {', '.join(finding['paths'])}")
    if finding["normalized_path"] is not None:
        lines.append(f"  normalized: {finding['normalized_path']}")
    if finding["component"] is not None:
        lines.append(f"  detail: {finding['component']}")
    lines.append(f"  message: {finding['message']}")
    lines.append(f"  action: {finding['suggested_action']}")
    return lines


def _format_text_output(report: dict, strict: bool) -> str:
    lines = [
        "Repository Portability Check",
        f"Scanned tracked paths: {report['scanned_paths']}",
        f"Definite violations: {report['violation_count']}",
        f"Conservative warnings: {report['warning_count']}",
    ]
    for finding in report["violations"]:
        lines.extend(_format_finding(finding))
    for finding in report["warnings"]:
        lines.extend(_format_finding(finding))

    blocking = report["violation_count"] > 0 or (
        strict and report["warning_count"] > 0
    )
    if blocking:
        lines.append("Result: FAIL")
    else:
        lines.append("Result: PASS")
    return "\n".join(lines) + "\n"


def _positive_int(value: str) -> int:
    try:
        parsed = int(value)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("must be an integer") from exc
    if parsed <= 0:
        raise argparse.ArgumentTypeError("must be greater than zero")
    return parsed


def build_parser() -> argparse.ArgumentParser:
    default_repo_root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(
        prog="check_path_portability.py",
        description=(
            "Read-only check of tracked repository paths for Windows, Linux, "
            "WSL and macOS portability problems."
        ),
    )
    parser.add_argument(
        "--repo-root",
        default=str(default_repo_root),
        help="Git repository root to check (default: repository containing this tool).",
    )
    parser.add_argument(
        "--format",
        choices=["text", "json"],
        default="text",
        help="Output format (default: text).",
    )
    parser.add_argument(
        "--max-path-length",
        type=_positive_int,
        default=DEFAULT_MAX_PATH_LENGTH,
        help=(
            "Warn when a repository-relative path exceeds this many characters "
            f"(default: {DEFAULT_MAX_PATH_LENGTH})."
        ),
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Treat conservative warnings as blocking for the exit code.",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        paths = collect_tracked_paths(args.repo_root)
    except InventoryError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return EXIT_ERROR

    report = check_paths(paths, max_path_length=args.max_path_length)

    if args.format == "json":
        output = _build_json_output(report, args.strict, args.max_path_length)
        print(json.dumps(output, indent=2, sort_keys=True, ensure_ascii=True))
    else:
        sys.stdout.write(_format_text_output(report, args.strict))

    blocking = report["violation_count"] > 0 or (
        args.strict and report["warning_count"] > 0
    )
    return EXIT_VIOLATIONS if blocking else EXIT_SUCCESS


if __name__ == "__main__":
    sys.exit(main())
