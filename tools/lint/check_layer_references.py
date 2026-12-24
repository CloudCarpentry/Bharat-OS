#!/usr/bin/env python3
"""Bharat-OS layer reference linter.

Checks include-level architecture boundaries across C/C++ source and header files.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<\"])([^>\"]+)[>\"]')
SYMBOL_LEAKAGE_RE = re.compile(r'\b(fsd_|netmgr_|devmgr_)[a-zA-Z0-9_]+')

LAYER_PREFIXES = {
    "kernel": ("core/kernel/", "kernel/"),
    "hal": ("core/hal/", "hal/"),
    "arch": ("core/arch/", "arch/"),
    "platform": ("core/platform/", "platform/"),
    "drivers": ("core/drivers/", "drivers/"),
    "services": ("core/services/", "services/"),
    "stacks": ("core/stacks/", "stacks/"),
    "user": ("experience/user/", "user/"),
    "sdk": ("interface/sdk/", "sdk/"),
    "uapi": ("interface/uapi/",),
    "lib": ("core/lib/", "lib/"),
    "boot": ("core/boot/", "boot/"),
    "include": ("interface/include/", "include/"),
    "personalities": ("core/personalities/", "personalities/"),
    "tests": ("quality/tests/", "tests/"),
}

# Policy keeps kernel-side layers freestanding and prevents upward dependencies.
ALLOWED_REFS = {
    "kernel": {"kernel", "hal", "arch", "platform", "include", "uapi", "boot"},
    "hal": {"hal", "arch", "platform", "include", "uapi", "boot"},
    "arch": {"arch", "hal", "platform", "include", "uapi", "boot"},
    "platform": {"platform", "hal", "arch", "include", "uapi", "boot", "drivers"},
    "drivers": {"drivers", "hal", "arch", "platform", "kernel", "lib", "include", "uapi"},
    "services": {"services", "stacks", "lib", "include", "uapi", "sdk", "user", "personalities"},
    "stacks": {"stacks", "services", "lib", "include", "uapi", "sdk", "user", "personalities"},
    "user": {"user", "sdk", "lib", "include", "uapi", "services", "stacks", "personalities"},
    "sdk": {"sdk", "lib", "include", "uapi", "user", "personalities"},
    "uapi": {"uapi", "include", "lib"},
    "lib": {"lib", "include", "uapi"},
    "boot": {"boot", "hal", "arch", "platform", "include", "uapi"},
    "include": set(LAYER_PREFIXES.keys()) | {"other"},
    "personalities": {"personalities", "sdk", "lib", "include", "uapi", "services", "stacks", "user"},
    "tests": set(LAYER_PREFIXES.keys()) | {"other"},
    "other": set(LAYER_PREFIXES.keys()) | {"other"},
}

FREESTANDING_LAYERS = {"kernel", "hal", "arch", "boot", "platform"}
FORBIDDEN_HOSTED_HEADERS = {"stdio.h", "stdlib.h", "string.h"}
FORBIDDEN_KERNEL_UI_HEADERS = {"lvgl.h", "tiny_ui.h", "bharat/ui/tiny_ui.h"}

EXCLUDED_DIRS = {".git", "build", "out"}
CODE_SUFFIXES = (".c", ".h", ".cc", ".cpp", ".hpp", ".S")
DEFAULT_BASELINE = "tools/lint/baselines/layer_references.allowlist"


def get_remediation(rule: str) -> str:
    remediations = {
        "symbol-leakage": "Use standard interfaces or opaque handles instead of direct service symbols.",
        "layer-reference": "Refactor to use interfaces/HALs or move logic to a lower layer.",
        "freestanding-header": "Use kernel/lib alternatives instead of hosted standard library headers.",
        "kernel-ui-leakage": "Remove UI dependencies from the kernel.",
    }
    return remediations.get(rule, "Review architectural layer rules.")


@dataclass(frozen=True)
class Violation:
    file: str
    line: int
    include: str
    source_layer: str
    target_layer: str
    rule: str = "layer-reference"

    def key(self) -> str:
        return (
            f"{self.rule}|{self.file}|{self.line}|{self.source_layer}|"
            f"{self.target_layer}|{self.include}"
        )


def detect_layer(path: str) -> str:
    for layer, prefixes in LAYER_PREFIXES.items():
        if any(path.startswith(prefix) for prefix in prefixes):
            return layer
    return "other"


def include_target_layer(
    repo_root: Path,
    source_path: Path,
    source_layer: str,
    include_target: str,
    quoted: bool,
) -> str | None:
    resolved_relative = False
    if quoted:
        # Check if it's explicitly relative (starts with .)
        # or if it exists locally in the same directory as the source file
        resolved = (source_path.parent / include_target).resolve()

        # We need to distinguish between standard library includes and actual local files.
        # If it doesn't start with '.', check if the local file actually exists.
        if include_target.startswith(".") or (resolved.exists() and resolved.is_file()):
            try:
                include_target = resolved.relative_to(repo_root).as_posix()
                resolved_relative = True
            except ValueError:
                return "other"

    if resolved_relative:
        return detect_layer(include_target)

    # For full repo-relative paths (e.g. core/services/...) or virtual roots
    # Check match with layer prefix first by iterating layers
    for layer, prefixes in LAYER_PREFIXES.items():
        if any(include_target.startswith(prefix) or include_target.split("/", 1)[0] == prefix.rstrip("/") for prefix in prefixes):
            # Treat kernel-private headers (kernel/include/lib/*) as kernel internals,
            # not top-level hosted /lib dependencies.
            if (
                layer == "lib"
                and source_layer in FREESTANDING_LAYERS
                and (repo_root / "core" / "kernel" / "include" / include_target).exists()
            ):
                return "kernel"
            # core/kernel/include/tests/* is the kernel's own self-test API, not
            # quality/tests. Other layers that include it are still reported.
            if (
                layer == "tests"
                and source_layer == "kernel"
                and (repo_root / "core" / "kernel" / "include" / include_target).exists()
            ):
                return "kernel"
            return layer
    return None


def strip_comments_and_strings(line: str, in_multiline_comment: bool, in_string: bool) -> tuple[str, bool, bool]:
    """Lightweight single-pass comment and string literal stripper."""
    result = []
    i = 0
    n = len(line)
    in_char = False
    escape = False

    while i < n:
        if in_multiline_comment:
            if i + 1 < n and line[i] == '*' and line[i+1] == '/':
                in_multiline_comment = False
                i += 2
                continue
            i += 1
            continue

        if in_string:
            if escape:
                escape = False
            elif line[i] == '\\':
                escape = True
            elif line[i] == '"':
                in_string = False
            i += 1
            continue

        if in_char:
            if escape:
                escape = False
            elif line[i] == '\\':
                escape = True
            elif line[i] == "'":
                in_char = False
            i += 1
            continue

        if i + 1 < n and line[i] == '/' and line[i+1] == '/':
            break

        if i + 1 < n and line[i] == '/' and line[i+1] == '*':
            in_multiline_comment = True
            i += 2
            continue

        if line[i] == '"':
            in_string = True
            i += 1
            continue

        if line[i] == "'":
            in_char = True
            i += 1
            continue

        result.append(line[i])
        i += 1

    return "".join(result), in_multiline_comment, in_string


def iter_code_files(repo_root: Path):
    for root, dirs, files in os.walk(repo_root):
        dirs[:] = [d for d in dirs if d not in EXCLUDED_DIRS and not d.startswith("build-")]
        for name in files:
            if name.endswith(CODE_SUFFIXES):
                p = Path(root) / name
                rel = p.relative_to(repo_root).as_posix()
                yield p, rel


def scan(repo_root: Path) -> tuple[list[Violation], int]:
    violations: list[Violation] = []
    file_count = 0

    for abspath, relpath in iter_code_files(repo_root):
        file_count += 1
        src_layer = detect_layer(relpath)

        try:
            with abspath.open("r", encoding="utf-8", errors="ignore") as f:
                in_multiline_comment = False
                in_string = False
                for ln, line in enumerate(f, start=1):
                    clean_line, in_multiline_comment, in_string = strip_comments_and_strings(line, in_multiline_comment, in_string)

                    # Symbol leakage check for lib/sdk
                    if src_layer in {"lib", "sdk"}:
                        for match in SYMBOL_LEAKAGE_RE.finditer(clean_line):
                            violations.append(
                                Violation(
                                    relpath,
                                    ln,
                                    match.group(0),
                                    src_layer,
                                    "service-symbol",
                                    rule="symbol-leakage",
                                )
                            )

                    m = INCLUDE_RE.match(line)
                    if not m:
                        continue

                    quoted = m.group(1) == '"'
                    include_target = m.group(2)
                    if src_layer in FREESTANDING_LAYERS and include_target in FORBIDDEN_HOSTED_HEADERS:
                        violations.append(
                            Violation(
                                relpath,
                                ln,
                                include_target,
                                src_layer,
                                "hosted-header",
                                rule="freestanding-header",
                            )
                        )
                    elif src_layer in FREESTANDING_LAYERS and (include_target in FORBIDDEN_KERNEL_UI_HEADERS or include_target.startswith("bharat/ui/")):
                        violations.append(
                            Violation(
                                relpath,
                                ln,
                                include_target,
                                src_layer,
                                "ui-header",
                                rule="kernel-ui-leakage",
                            )
                        )
                    else:
                        target = include_target_layer(
                            repo_root, abspath, src_layer, include_target, quoted
                        )
                        if target is not None and target not in ALLOWED_REFS.get(src_layer, set()):
                            violations.append(
                                Violation(relpath, ln, include_target, src_layer, target)
                            )
        except OSError:
            continue

    return violations, file_count


def parse_baseline(path: Path | None) -> set[str]:
    if path is None or not path.exists():
        return set()

    entries: set[str] = set()
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        entries.add(line)
    return entries


def write_report(path: Path, violations: list[Violation], files_scanned: int) -> None:
    by_pair = Counter((v.rule, v.source_layer, v.target_layer) for v in violations)
    examples: dict[tuple[str, str, str], list[Violation]] = defaultdict(list)
    for v in violations:
        key = (v.rule, v.source_layer, v.target_layer)
        if len(examples[key]) < 8:
            examples[key].append(v)

    lines = []
    lines.append("# Layer Reference Gap Analysis (Generated)")
    lines.append("")
    lines.append(f"- Files scanned: **{files_scanned}**")
    lines.append(f"- Violations found: **{len(violations)}**")
    lines.append("")
    lines.append("## Violation Summary")
    lines.append("")
    if not violations:
        lines.append("No layer-reference violations detected.")
    else:
        lines.append("| Rule | Source Layer | Target Layer | Count |")
        lines.append("|---|---|---|---:|")
        for (rule, src, dst), count in by_pair.most_common():
            lines.append(f"| `{rule}` | `{src}` | `{dst}` | {count} |")

        lines.append("")
        lines.append("## Representative Violations")
        lines.append("")
        for key, _count in by_pair.most_common():
            rule, src, dst = key
            lines.append(f"### `{rule}`: `{src}` -> `{dst}`")
            lines.append(f"**Remediation:** {get_remediation(rule)}")
            lines.append("")
            for v in examples[key]:
                lines.append(f"- `{v.file}:{v.line}` includes `{v.include}`")
            lines.append("")

    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_baseline(path: Path, violations: list[Violation]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        "# Baseline keys for tools/lint/check_layer_references.py",
        "# Format: rule|file|line|source_layer|target_layer|include",
    ]
    for v in sorted(violations, key=lambda x: x.key()):
        lines.append(v.key())
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Check include-layer architecture references")
    parser.add_argument("--report", type=str, help="Optional path to write markdown report")
    parser.add_argument("--strict", action="store_true", help="Return non-zero when non-baselined violations are present")
    baseline_group = parser.add_mutually_exclusive_group()
    baseline_group.add_argument(
        "--baseline",
        type=str,
        default=DEFAULT_BASELINE,
        help=f"Baseline file containing known debt (default: {DEFAULT_BASELINE})",
    )
    baseline_group.add_argument(
        "--no-baseline",
        action="store_true",
        help="Audit all findings without applying the checked-in baseline",
    )
    parser.add_argument("--write-baseline", type=str, help="Write baseline entries for current violations to this path")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    violations, files_scanned = scan(repo_root)

    baseline_path = None if args.no_baseline else (repo_root / args.baseline).resolve()
    baseline_entries = parse_baseline(baseline_path)
    new_violations = [v for v in violations if v.key() not in baseline_entries]

    print(f"Scanned {files_scanned} code/header files")
    print(f"Violations found: {len(new_violations)}")
    if baseline_entries:
        print(f"Known baseline debt: {len(violations) - len(new_violations)}")

    if new_violations:
        print("\n--- New Violations ---")
        for v in sorted(new_violations, key=lambda x: (x.file, x.line)):
            print(f"{v.file}:{v.line}: [{v.rule}] {v.source_layer} -> {v.target_layer}")
            print(f"  Reference: {v.include}")
            print(f"  Remediation: {get_remediation(v.rule)}")
        print("----------------------\n")

    if args.report:
        report_path = (repo_root / args.report).resolve()
        report_path.parent.mkdir(parents=True, exist_ok=True)
        write_report(report_path, new_violations, files_scanned)
        print(f"Report written to: {report_path}")

    if args.write_baseline:
        baseline_path = (repo_root / args.write_baseline).resolve()
        write_baseline(baseline_path, violations)
        print(f"Baseline written to: {baseline_path}")

    if args.strict and new_violations:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
