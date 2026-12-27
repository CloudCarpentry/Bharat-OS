#!/usr/bin/env python3
"""
Bharat-OS Git Patch Scope and Agent Ownership Validator (FB-015)
================================================================

Standalone, read-only, offline utility that verifies whether Git changes
remain strictly inside the file and directory ownership boundaries assigned
to a coding task.

Exit codes:
  0  All discovered changes satisfy the supplied policy (PASS or NO_CHANGES).
  1  One or more discovered changes violate the supplied policy (FAIL).
  2  Invalid CLI arguments, invalid/empty policy, invalid Git revision, or
     Git execution error (ERROR).
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple


EXIT_OK = 0
EXIT_VIOLATION = 1
EXIT_ERROR = 2

ALLOWED_POLICY_KEYS = frozenset({"task_id", "allow", "deny"})

GIT_STATUS_LABELS: Dict[str, str] = {
    "A": "added",
    "M": "modified",
    "D": "deleted",
    "R": "renamed",
    "C": "copied",
    "T": "type_changed",
    "U": "unmerged",
    "?": "untracked",
}

DRIVE_PREFIX_RE = re.compile(r"^[A-Za-z]:")
GLOB_META_CHARS = frozenset("*?[")


class PatchScopeError(Exception):
    """Base error that maps to exit code 2."""


class PolicyError(PatchScopeError):
    """Raised when an ownership policy or rule is missing, malformed, or unsafe."""


class GitExecutionError(PatchScopeError):
    """Raised when Git revision validation or command execution fails."""


@dataclass(frozen=True)
class PolicyRule:
    """A validated, normalized repository-relative ownership rule."""

    raw: str
    normalized: str
    kind: str  # "file" | "dir" | "glob"
    regex: Optional[re.Pattern[str]] = None

    def matches(self, rel_path: str) -> bool:
        if self.kind == "file":
            return rel_path == self.normalized
        if self.kind == "dir":
            return rel_path.startswith(self.normalized)
        if self.regex is not None:
            return self.regex.match(rel_path) is not None
        return False


@dataclass(frozen=True)
class OwnershipPolicy:
    """Combined task ownership policy (deny-by-default, deny precedes allow)."""

    task_id: Optional[str]
    allow: Tuple[PolicyRule, ...]
    deny: Tuple[PolicyRule, ...]
    policy_file: Optional[str] = None


@dataclass(frozen=True)
class GitChange:
    """Single discovered Git change from null-delimited Git output."""

    source: str  # "revision_range" | "staged" | "unstaged" | "untracked"
    git_status: str
    change_type: str
    path: str
    original_path: Optional[str] = None


@dataclass(frozen=True)
class PathEvaluation:
    """Policy decision for a single repository-relative path."""

    path: str
    decision: str  # "allowed" | "denied" | "out_of_scope"
    matched_rule: Optional[str]


@dataclass(frozen=True)
class ChangeEvaluation:
    """Policy decision for a GitChange (validating both paths for renames/copies)."""

    change: GitChange
    decision: str  # "allowed" | "denied" | "out_of_scope"
    matched_rule: Optional[str]
    original_evaluation: Optional[PathEvaluation]
    destination_evaluation: PathEvaluation


@dataclass(frozen=True)
class ComparisonConfig:
    """Validated comparison mode selection."""

    mode: str  # "revision_range" | "working_tree"
    base: Optional[str]
    head: Optional[str]
    staged: bool
    unstaged: bool
    include_untracked: bool


def _compile_glob_segment(segment: str) -> str:
    """Compile a single non-'**' POSIX path-segment glob into a regex fragment."""
    out: List[str] = []
    i = 0
    length = len(segment)
    while i < length:
        ch = segment[i]
        if ch == "*":
            out.append("[^/]*")
            i += 1
        elif ch == "?":
            out.append("[^/]")
            i += 1
        elif ch == "[":
            j = i + 1
            if j < length and segment[j] in ("!", "^"):
                j += 1
            if j < length and segment[j] == "]":
                j += 1
            while j < length and segment[j] != "]":
                j += 1
            if j >= length:
                raise PolicyError(f"Unclosed character class '[' in pattern rule: {segment!r}")
            body = segment[i + 1 : j]
            if body.startswith("!"):
                body = "^" + body[1:]
            body = body.replace("\\", "\\\\")
            out.append(f"(?!/)[{body}]")
            i = j + 1
        elif ch == "]":
            raise PolicyError(f"Unmatched closing ']' in pattern rule: {segment!r}")
        else:
            out.append(re.escape(ch))
            i += 1
    return "".join(out)


def _compile_glob_pattern(segments: Sequence[str], is_dir: bool) -> re.Pattern[str]:
    """Compile segment-aware POSIX glob segments into a full-path anchored regex."""
    for seg in segments:
        if "**" in seg and seg != "**":
            raise PolicyError(
                f"Unsupported '**' inside segment {seg!r}; '**' must be a standalone path segment"
            )

    parts: List[str] = ["^"]
    n = len(segments)
    for idx, seg in enumerate(segments):
        is_last = idx == n - 1
        if seg == "**":
            if is_last:
                # Matches one or more remaining characters/segments
                parts.append(".+")
            else:
                # Matches zero or more directory prefixes
                parts.append("(?:.+/)?")
        else:
            parts.append(_compile_glob_segment(seg))
            if not is_last:
                parts.append("/")
    if is_dir and segments[-1] != "**":
        parts.append("/.+")
    parts.append("$")
    return re.compile("".join(parts))


def parse_rule(raw_rule: Any) -> PolicyRule:
    """Validate and normalize a single allow/deny ownership rule."""
    if not isinstance(raw_rule, str):
        raise PolicyError(f"Policy rule must be a string, got {type(raw_rule).__name__}")
    if not raw_rule or not raw_rule.strip():
        raise PolicyError("Policy rule must not be empty or whitespace-only")
    if "\x00" in raw_rule or "\r" in raw_rule or "\n" in raw_rule:
        raise PolicyError(f"Policy rule contains forbidden control characters: {raw_rule!r}")
    if raw_rule.startswith("!"):
        raise PolicyError(
            f"Negation prefix '!' is unsupported in rule {raw_rule!r}; use explicit deny rules"
        )
    if DRIVE_PREFIX_RE.match(raw_rule) or raw_rule.startswith("\\\\") or raw_rule.startswith("/"):
        raise PolicyError(f"Policy rule must be repository-relative, not absolute: {raw_rule!r}")
    if raw_rule.startswith("\\"):
        raise PolicyError(f"Policy rule must be repository-relative, not absolute: {raw_rule!r}")

    normalized = raw_rule.replace("\\", "/")
    is_dir = normalized.endswith("/")
    trimmed = normalized[:-1] if is_dir else normalized
    if not trimmed:
        raise PolicyError(f"Policy rule must not be root directory: {raw_rule!r}")

    segments = trimmed.split("/")
    for seg in segments:
        if seg == "":
            raise PolicyError(f"Policy rule contains empty path segment: {raw_rule!r}")
        if seg == "..":
            raise PolicyError(f"Policy rule contains forbidden path traversal '..': {raw_rule!r}")
        if seg == ".":
            raise PolicyError(f"Policy rule contains non-canonical '.' segment: {raw_rule!r}")

    canonical = "/".join(segments) + ("/" if is_dir else "")
    has_glob = any(ch in canonical for ch in GLOB_META_CHARS) or ("]" in canonical)

    if has_glob:
        regex = _compile_glob_pattern(segments, is_dir=is_dir)
        return PolicyRule(raw=raw_rule, normalized=canonical, kind="glob", regex=regex)
    if is_dir:
        return PolicyRule(raw=raw_rule, normalized=canonical, kind="dir")
    return PolicyRule(raw=raw_rule, normalized=canonical, kind="file")


def load_policy_file(policy_path: Path) -> Tuple[str, List[str], List[str]]:
    """Load and strictly validate a JSON task ownership policy file."""
    try:
        raw_text = policy_path.read_text(encoding="utf-8")
    except OSError as exc:
        raise PolicyError(f"Failed to read policy file '{policy_path}': {exc}") from exc
    except UnicodeDecodeError as exc:
        raise PolicyError(f"Policy file '{policy_path}' is not valid UTF-8: {exc}") from exc

    try:
        data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        raise PolicyError(f"Malformed JSON in policy file '{policy_path}': {exc}") from exc

    if not isinstance(data, dict):
        raise PolicyError("Policy JSON root must be an object")

    unknown_keys = sorted(set(data.keys()) - ALLOWED_POLICY_KEYS)
    if unknown_keys:
        raise PolicyError(f"Unsupported policy keys: {', '.join(unknown_keys)}")

    task_id = data.get("task_id")
    if not isinstance(task_id, str) or not task_id.strip():
        raise PolicyError("Policy field 'task_id' must be a non-empty string")

    if "allow" not in data:
        raise PolicyError("Policy field 'allow' is required")
    allow_raw = data["allow"]
    if not isinstance(allow_raw, list):
        raise PolicyError("Policy field 'allow' must be a list of path rules")

    deny_raw = data.get("deny", [])
    if not isinstance(deny_raw, list):
        raise PolicyError("Policy field 'deny' must be a list of path rules")

    return task_id.strip(), allow_raw, deny_raw


def build_policy(
    policy_file: Optional[str],
    cli_allow: Sequence[str],
    cli_deny: Sequence[str],
) -> OwnershipPolicy:
    """Build and validate the effective OwnershipPolicy from optional file and CLI flags."""
    task_id: Optional[str] = None
    allow_raw: List[Any] = []
    deny_raw: List[Any] = []
    resolved_policy_file: Optional[str] = None

    if policy_file is not None:
        p = Path(policy_file)
        resolved_policy_file = str(p)
        task_id, file_allow, file_deny = load_policy_file(p)
        allow_raw.extend(file_allow)
        deny_raw.extend(file_deny)

    allow_raw.extend(cli_allow)
    deny_raw.extend(cli_deny)

    allow_rules = _dedupe_rules([parse_rule(r) for r in allow_raw])
    deny_rules = _dedupe_rules([parse_rule(r) for r in deny_raw])

    if not allow_rules:
        raise PolicyError(
            "Ownership policy has no allow rules; an empty or missing policy is rejected (deny-by-default)"
        )

    return OwnershipPolicy(
        task_id=task_id,
        allow=tuple(allow_rules),
        deny=tuple(deny_rules),
        policy_file=resolved_policy_file,
    )


def _dedupe_rules(rules: Sequence[PolicyRule]) -> List[PolicyRule]:
    """Deduplicate rules by normalized form while preserving first-seen order."""
    seen: set[str] = set()
    unique: List[PolicyRule] = []
    for rule in rules:
        if rule.normalized not in seen:
            seen.add(rule.normalized)
            unique.append(rule)
    return unique


def validate_comparison_config(args: argparse.Namespace) -> ComparisonConfig:
    """Validate CLI comparison mode flags and return a ComparisonConfig."""
    has_base = args.base is not None
    has_head = args.head is not None
    has_rev_mode = has_base or has_head
    has_wt_mode = bool(args.staged or args.unstaged or args.include_untracked)

    if has_rev_mode and has_wt_mode:
        raise PatchScopeError(
            "Cannot combine revision range options (--base/--head) with working-tree options "
            "(--staged/--unstaged/--include-untracked)"
        )

    if has_rev_mode:
        if not (has_base and has_head):
            raise PatchScopeError("Both --base and --head must be specified together for revision comparison")
        return ComparisonConfig(
            mode="revision_range",
            base=args.base,
            head=args.head,
            staged=False,
            unstaged=False,
            include_untracked=False,
        )

    if has_wt_mode:
        return ComparisonConfig(
            mode="working_tree",
            base=None,
            head=None,
            staged=bool(args.staged),
            unstaged=bool(args.unstaged),
            include_untracked=bool(args.include_untracked),
        )

    raise PatchScopeError(
        "No comparison mode selected; specify either (--base <rev> --head <rev>) "
        "or one or more of (--staged, --unstaged, --include-untracked)"
    )


def run_git(repo_root: Path, git_args: Sequence[str]) -> bytes:
    """Execute a read-only Git command with safe argument lists and return raw stdout."""
    cmd = ["git", "-C", str(repo_root), "-c", "core.quotePath=false", *git_args]
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
    except OSError as exc:
        raise GitExecutionError(f"Failed to execute git: {exc}") from exc

    if proc.returncode != 0:
        stderr_text = proc.stderr.decode("utf-8", errors="replace").strip()
        raise GitExecutionError(
            f"Git command failed (exit {proc.returncode}): {' '.join(git_args)}"
            + (f": {stderr_text}" if stderr_text else "")
        )
    return proc.stdout


def verify_git_repo(repo_root: Path) -> Path:
    """Verify that repo_root is an existing directory inside a Git work tree."""
    if not repo_root.exists() or not repo_root.is_dir():
        raise GitExecutionError(f"Repository root does not exist or is not a directory: {repo_root}")
    out = run_git(repo_root, ["rev-parse", "--is-inside-work-tree"])
    if out.decode("utf-8", errors="replace").strip() != "true":
        raise GitExecutionError(f"Path is not inside a Git work tree: {repo_root}")
    toplevel = run_git(repo_root, ["rev-parse", "--show-toplevel"])
    return Path(toplevel.decode("utf-8", errors="strict").strip())


def resolve_revision(repo_root: Path, rev: str) -> str:
    """Resolve and validate a Git commit revision, rejecting invalid or ambiguous refs."""
    if not rev or not rev.strip() or rev.startswith("-") or "\x00" in rev:
        raise GitExecutionError(f"Invalid Git revision: {rev!r}")
    out = run_git(repo_root, ["rev-parse", "--verify", "--quiet", "--end-of-options", f"{rev}^{{commit}}"])
    lines = [line.strip() for line in out.decode("utf-8", errors="strict").splitlines() if line.strip()]
    if len(lines) != 1:
        raise GitExecutionError(f"Ambiguous or invalid Git revision: {rev!r}")
    return lines[0]


def _normalize_git_path(raw_path: str) -> str:
    """Normalize a Git-reported repo-relative path to POSIX separators."""
    return raw_path.replace("\\", "/")


def parse_name_status_z(raw_bytes: bytes, source: str) -> List[GitChange]:
    """Parse null-delimited `git diff --name-status -z` output."""
    if not raw_bytes:
        return []
    tokens = raw_bytes.split(b"\x00")
    if tokens and tokens[-1] == b"":
        tokens.pop()

    changes: List[GitChange] = []
    idx = 0
    total = len(tokens)
    while idx < total:
        status_token = tokens[idx].decode("utf-8", errors="strict")
        if not status_token:
            raise GitExecutionError("Unexpected empty status token in git diff -z output")
        code = status_token[0]
        change_type = GIT_STATUS_LABELS.get(code, f"unknown_{code}")
        if code in ("R", "C"):
            if idx + 2 >= total:
                raise GitExecutionError(
                    f"Truncated rename/copy record in git diff -z output for status {status_token!r}"
                )
            orig_path = _normalize_git_path(tokens[idx + 1].decode("utf-8", errors="strict"))
            dest_path = _normalize_git_path(tokens[idx + 2].decode("utf-8", errors="strict"))
            changes.append(
                GitChange(
                    source=source,
                    git_status=status_token,
                    change_type=change_type,
                    path=dest_path,
                    original_path=orig_path,
                )
            )
            idx += 3
        else:
            if idx + 1 >= total:
                raise GitExecutionError(
                    f"Truncated diff record in git diff -z output for status {status_token!r}"
                )
            path = _normalize_git_path(tokens[idx + 1].decode("utf-8", errors="strict"))
            changes.append(
                GitChange(
                    source=source,
                    git_status=status_token,
                    change_type=change_type,
                    path=path,
                    original_path=None,
                )
            )
            idx += 2
    return changes


def parse_ls_files_z(raw_bytes: bytes) -> List[GitChange]:
    """Parse null-delimited `git ls-files --others --exclude-standard -z` output."""
    if not raw_bytes:
        return []
    tokens = raw_bytes.split(b"\x00")
    if tokens and tokens[-1] == b"":
        tokens.pop()
    changes: List[GitChange] = []
    for tok in tokens:
        path = _normalize_git_path(tok.decode("utf-8", errors="strict"))
        changes.append(
            GitChange(
                source="untracked",
                git_status="?",
                change_type="untracked",
                path=path,
                original_path=None,
            )
        )
    return changes


def discover_changes(
    repo_root: Path, config: ComparisonConfig
) -> Tuple[List[GitChange], Optional[str], Optional[str]]:
    """Discover Git changes according to ComparisonConfig using read-only commands."""
    changes: List[GitChange] = []
    base_oid: Optional[str] = None
    head_oid: Optional[str] = None

    if config.mode == "revision_range":
        assert config.base is not None and config.head is not None
        base_oid = resolve_revision(repo_root, config.base)
        head_oid = resolve_revision(repo_root, config.head)
        raw = run_git(
            repo_root,
            [
                "diff",
                "--name-status",
                "-z",
                "-M",
                "-C",
                "--no-ext-diff",
                "--no-textconv",
                base_oid,
                head_oid,
                "--",
            ],
        )
        changes.extend(parse_name_status_z(raw, source="revision_range"))
    else:
        if config.staged:
            raw = run_git(
                repo_root,
                [
                    "diff",
                    "--cached",
                    "--name-status",
                    "-z",
                    "-M",
                    "-C",
                    "--no-ext-diff",
                    "--no-textconv",
                    "--",
                ],
            )
            changes.extend(parse_name_status_z(raw, source="staged"))
        if config.unstaged:
            raw = run_git(
                repo_root,
                [
                    "diff",
                    "--name-status",
                    "-z",
                    "-M",
                    "-C",
                    "--no-ext-diff",
                    "--no-textconv",
                    "--",
                ],
            )
            changes.extend(parse_name_status_z(raw, source="unstaged"))
        if config.include_untracked:
            raw = run_git(
                repo_root,
                ["ls-files", "--others", "--exclude-standard", "-z"],
            )
            changes.extend(parse_ls_files_z(raw))

    changes.sort(key=lambda c: (c.path, c.original_path or "", c.change_type, c.source, c.git_status))
    return changes, base_oid, head_oid


def evaluate_path(rel_path: str, policy: OwnershipPolicy) -> PathEvaluation:
    """Evaluate a single path against OwnershipPolicy (deny precedes allow, deny-by-default)."""
    for rule in policy.deny:
        if rule.matches(rel_path):
            return PathEvaluation(path=rel_path, decision="denied", matched_rule=rule.normalized)
    for rule in policy.allow:
        if rule.matches(rel_path):
            return PathEvaluation(path=rel_path, decision="allowed", matched_rule=rule.normalized)
    return PathEvaluation(path=rel_path, decision="out_of_scope", matched_rule=None)


def evaluate_change(change: GitChange, policy: OwnershipPolicy) -> ChangeEvaluation:
    """Evaluate a GitChange; for renames and copies, validate both original and destination."""
    dest_eval = evaluate_path(change.path, policy)
    if change.original_path is None:
        return ChangeEvaluation(
            change=change,
            decision=dest_eval.decision,
            matched_rule=dest_eval.matched_rule,
            original_evaluation=None,
            destination_evaluation=dest_eval,
        )

    orig_eval = evaluate_path(change.original_path, policy)
    if orig_eval.decision == "denied":
        decision = "denied"
        matched_rule = orig_eval.matched_rule
    elif dest_eval.decision == "denied":
        decision = "denied"
        matched_rule = dest_eval.matched_rule
    elif orig_eval.decision == "out_of_scope" or dest_eval.decision == "out_of_scope":
        decision = "out_of_scope"
        matched_rule = None
    else:
        decision = "allowed"
        matched_rule = dest_eval.matched_rule

    return ChangeEvaluation(
        change=change,
        decision=decision,
        matched_rule=matched_rule,
        original_evaluation=orig_eval,
        destination_evaluation=dest_eval,
    )


def _serialize_change_eval(ev: ChangeEvaluation) -> Dict[str, Any]:
    record: Dict[str, Any] = {
        "change_type": ev.change.change_type,
        "decision": ev.decision,
        "destination_matched_rule": ev.destination_evaluation.matched_rule,
        "destination_path": ev.change.path,
        "git_status": ev.change.git_status,
        "matched_rule": ev.matched_rule,
        "original_matched_rule": (
            ev.original_evaluation.matched_rule if ev.original_evaluation is not None else None
        ),
        "original_path": ev.change.original_path,
        "path": ev.change.path,
        "source": ev.change.source,
    }
    if ev.original_evaluation is not None:
        record["original_decision"] = ev.original_evaluation.decision
        record["destination_decision"] = ev.destination_evaluation.decision
    return record


def build_report(
    repo_root: Path,
    config: ComparisonConfig,
    policy: OwnershipPolicy,
    evaluations: Sequence[ChangeEvaluation],
    base_oid: Optional[str],
    head_oid: Optional[str],
) -> Tuple[Dict[str, Any], int]:
    """Assemble the deterministic report dictionary and exit code."""
    allowed = [_serialize_change_eval(e) for e in evaluations if e.decision == "allowed"]
    out_of_scope = [_serialize_change_eval(e) for e in evaluations if e.decision == "out_of_scope"]
    denied = [_serialize_change_eval(e) for e in evaluations if e.decision == "denied"]
    all_changes = [_serialize_change_eval(e) for e in evaluations]

    if not evaluations:
        status = "NO_CHANGES"
        exit_code = EXIT_OK
    elif out_of_scope or denied:
        status = "FAIL"
        exit_code = EXIT_VIOLATION
    else:
        status = "PASS"
        exit_code = EXIT_OK

    report: Dict[str, Any] = {
        "allowed_changes": allowed,
        "changes": all_changes,
        "comparison": {
            "base": config.base,
            "base_oid": base_oid,
            "head": config.head,
            "head_oid": head_oid,
            "include_untracked": config.include_untracked,
            "mode": config.mode,
            "staged": config.staged,
            "unstaged": config.unstaged,
        },
        "denied_changes": denied,
        "out_of_scope_changes": out_of_scope,
        "policy": {
            "allow": [r.normalized for r in policy.allow],
            "deny": [r.normalized for r in policy.deny],
            "policy_file": policy.policy_file,
            "task_id": policy.task_id,
        },
        "repo_root": repo_root.as_posix(),
        "status": status,
        "summary": {
            "allowed_count": len(allowed),
            "denied_count": len(denied),
            "out_of_scope_count": len(out_of_scope),
            "total_changed_files": len(all_changes),
        },
    }
    return report, exit_code


def format_json_report(payload: Dict[str, Any]) -> str:
    """Format report payload as deterministic, UTF-8-preserving JSON."""
    return json.dumps(payload, indent=2, sort_keys=True, ensure_ascii=False)


def _format_change_line(item: Dict[str, Any]) -> str:
    if item["original_path"] is not None:
        path_desc = f"{item['original_path']} -> {item['destination_path']}"
        rule_desc = (
            f"orig={item.get('original_decision')}(rule={item['original_matched_rule']}), "
            f"dest={item.get('destination_decision')}(rule={item['destination_matched_rule']})"
        )
    else:
        path_desc = item["path"]
        rule_desc = f"rule={item['matched_rule']}"
    return f"  - [{item['change_type']}/{item['git_status']}] ({item['source']}) {path_desc} ({rule_desc})"


def format_text_report(report: Dict[str, Any]) -> str:
    """Format report payload as deterministic human-readable text."""
    summary = report["summary"]
    policy = report["policy"]
    lines: List[str] = [
        f"Status: {report['status']}",
        f"Repository: {report['repo_root']}",
    ]
    if policy["task_id"]:
        lines.append(f"Task ID: {policy['task_id']}")
    lines.extend(
        [
            f"Total changed files: {summary['total_changed_files']}",
            f"Allowed changes: {summary['allowed_count']}",
            f"Out-of-scope changes: {summary['out_of_scope_count']}",
            f"Explicitly denied changes: {summary['denied_count']}",
        ]
    )

    if report["status"] == "NO_CHANGES":
        lines.append("Note: No changes discovered in the selected comparison scope (NO_CHANGES).")

    if report["allowed_changes"]:
        lines.append("")
        lines.append("Allowed:")
        for item in report["allowed_changes"]:
            lines.append(_format_change_line(item))

    if report["out_of_scope_changes"]:
        lines.append("")
        lines.append("Out of scope:")
        for item in report["out_of_scope_changes"]:
            lines.append(_format_change_line(item))

    if report["denied_changes"]:
        lines.append("")
        lines.append("Explicitly denied:")
        for item in report["denied_changes"]:
            lines.append(_format_change_line(item))

    return "\n".join(lines)


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="check_patch_scope.py",
        description=(
            "Read-only Git patch scope and agent ownership validator. "
            "Verifies that discovered Git changes stay within explicit allow/deny boundaries "
            "(deny-by-default, deny takes precedence over allow)."
        ),
        epilog=(
            "Supported comparison modes:\n"
            "  1. Revision range: --base <rev> --head <rev> (both required; mutually exclusive with working-tree flags)\n"
            "  2. Working tree:   any combination of --staged, --unstaged, --include-untracked\n\n"
            "Exit codes:\n"
            "  0  PASS or NO_CHANGES\n"
            "  1  FAIL (policy violation)\n"
            "  2  ERROR (invalid CLI arguments, invalid/empty policy, invalid Git revision, or Git error)"
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--repo-root",
        default=".",
        help="Path to the target Git repository (default: current directory).",
    )
    parser.add_argument(
        "--base",
        default=None,
        help="Base Git revision for committed diff comparison (requires --head).",
    )
    parser.add_argument(
        "--head",
        default=None,
        help="Head Git revision for committed diff comparison (requires --base).",
    )
    parser.add_argument(
        "--staged",
        action="store_true",
        help="Validate staged (index vs HEAD) changes.",
    )
    parser.add_argument(
        "--unstaged",
        action="store_true",
        help="Validate unstaged tracked (working tree vs index) changes.",
    )
    parser.add_argument(
        "--include-untracked",
        action="store_true",
        help="Include untracked (non-ignored) files.",
    )
    parser.add_argument(
        "--allow",
        action="append",
        default=[],
        metavar="RULE",
        help="Allowed file path, directory prefix (ending with '/'), or glob pattern. Repeatable.",
    )
    parser.add_argument(
        "--deny",
        action="append",
        default=[],
        metavar="RULE",
        help="Explicitly denied file path, directory prefix (ending with '/'), or glob pattern. Repeatable.",
    )
    parser.add_argument(
        "--policy",
        default=None,
        metavar="PATH",
        help="Path to optional JSON ownership policy file containing task_id, allow, and optional deny.",
    )
    parser.add_argument(
        "--format",
        choices=("text", "json"),
        default="text",
        help="Output format: 'text' (default) or 'json'.",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    try:
        config = validate_comparison_config(args)
        policy = build_policy(args.policy, args.allow, args.deny)
        repo_root = verify_git_repo(Path(args.repo_root))
        changes, base_oid, head_oid = discover_changes(repo_root, config)
        evaluations = [evaluate_change(ch, policy) for ch in changes]
        report, exit_code = build_report(
            repo_root=repo_root,
            config=config,
            policy=policy,
            evaluations=evaluations,
            base_oid=base_oid,
            head_oid=head_oid,
        )
    except PatchScopeError as exc:
        if args.format == "json":
            error_payload = {
                "error": str(exc),
                "status": "ERROR",
            }
            print(format_json_report(error_payload))
        else:
            print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_ERROR

    if args.format == "json":
        print(format_json_report(report))
    else:
        print(format_text_report(report))
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
