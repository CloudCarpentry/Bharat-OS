#!/usr/bin/env python3
"""Bharat-OS Doc Path Checker.

Validates that local file paths, directories, images, and backtick references in
documentation actually exist in the repository to prevent documentation-code drift.

Exit codes:
  0 - all scanned local references are valid
  1 - broken or unsafe local path references were found
  2 - one or more Markdown files or directories could not be scanned completely
"""

import os
import re
import sys
from pathlib import Path
from urllib.parse import unquote

# Match Markdown links and images like [label](path), ![alt](path),
# including optional <...> destinations and optional titles.
LINK_RE = re.compile(
    r"(?P<image>!?)\[(?P<label>[^\]]*)\]"
    r"\(\s*"
    r"(?P<dest><[^>\n]*>|(?:[^()\s]|\([^()\s]*\))*)"
    r"(?:\s+(?:\"[^\"]*\"|'[^']*'|\([^)]*\)))?"
    r"\s*\)"
)

# Match backtick references like `path`
BACKTICK_RE = re.compile(r"`([^`]+)`")

# Match inline code spans so examples are not parsed as Markdown links.
INLINE_CODE_RE = re.compile(r"(`+)(.+?)\1")

# Match fenced code block delimiters (up to three spaces of indentation).
FENCE_RE = re.compile(r"^ {0,3}(`{3,}|~{3,})(.*)$")

# Match a URI scheme at the start of a reference.
URI_SCHEME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:")

# Match absolute Windows drive paths after normalizing separators.
WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:/")

EXCLUDED_DIRS = {".git", "build", "node_modules", "third_party", "ext"}

EXIT_SUCCESS = 0
EXIT_BROKEN_REFERENCES = 1
EXIT_SCAN_ERRORS = 2

SCAN_ERROR_REF_TYPE = "Scan Error"

PATH_SUFFIXES = (
    ".md",
    ".json",
    ".yaml",
    ".c",
    ".h",
    ".S",
    ".py",
    ".sh",
    ".ld",
    ".png",
    ".jpg",
)


# Skip absolute web URLs
def is_web_url(url):
    lower = url.lower()
    return lower.startswith("http://") or lower.startswith("https://") or lower.startswith("mailto:")


def is_external_url(url):
    """Return True for external URL schemes that must not be validated locally."""
    if url.startswith("//"):
        return True
    match = URI_SCHEME_RE.match(url)
    if not match:
        return False
    scheme = match.group(0)[:-1].lower()
    # A single-letter scheme is a Windows drive letter, not a URL.
    if len(scheme) == 1:
        return False
    # file: URLs are local filesystem references, not external websites.
    if scheme == "file":
        return False
    return True


# Check if a string looks like a path reference (contains slashes or file extensions)
def looks_like_path(s):
    # If it contains standard path chars
    if "/" in s or "\\" in s:
        # Ignore things that look like commands/regex/code
        if any(c in s for c in [" ", "*", "$", "<", ">", "|", "!", "==", "=", "(", ")", "{", "}"]):
            return False
        # Ignore include headers (e.g. <string.h>)
        if s.startswith("<") or s.endswith(">"):
            return False
        return True
    # If it ends with typical documentation or source file extensions
    if s.endswith(PATH_SUFFIXES):
        return True
    return False


def _is_within_repo(path, repo_root):
    try:
        path.relative_to(repo_root)
        return True
    except ValueError:
        return False


def _display_relative(path, repo_root):
    """Return a deterministic path relative to the repository root."""
    try:
        relative = Path(path).relative_to(repo_root)
        return relative.as_posix() or "."
    except ValueError:
        try:
            relative = os.path.relpath(str(path), str(repo_root))
        except ValueError:
            relative = str(path)
        return Path(relative).as_posix()


def _iter_active_lines(content):
    """Yield (line_number, line) pairs outside fenced code blocks."""
    in_fence = False
    fence_char = ""
    fence_len = 0

    for line_idx, line in enumerate(content.splitlines(), 1):
        match = FENCE_RE.match(line)
        if not in_fence:
            if match:
                fence = match.group(1)
                info = match.group(2)
                # Backtick fence info strings cannot contain backticks.
                if not (fence[0] == "`" and "`" in info):
                    in_fence = True
                    fence_char = fence[0]
                    fence_len = len(fence)
                    continue
            yield line_idx, line
        else:
            if (
                match
                and match.group(1)[0] == fence_char
                and len(match.group(1)) >= fence_len
                and not match.group(2).strip()
            ):
                in_fence = False
            continue


def _clean_local_reference(raw_target):
    """Classify a Markdown destination or backtick reference.

    Returns ("ignore", None), ("outside", display_path), or ("path", path_part).
    """
    target = raw_target.strip()
    if not target or target.startswith("#"):
        return "ignore", None
    if is_external_url(target):
        return "ignore", None

    # Strip the fragment before decoding so encoded '#' stays in the filename.
    path_part = target.split("#", 1)[0]
    if not path_part:
        return "ignore", None

    path_part = unquote(path_part).replace("\\", "/")

    # Absolute host paths and file: URLs are local references outside the repo.
    if path_part.lower().startswith("file:"):
        return "outside", path_part
    if WINDOWS_DRIVE_RE.match(path_part) or path_part.startswith("//"):
        return "outside", path_part

    return "path", path_part


def _resolve_candidate(candidate, repo_root):
    """Resolve one candidate path without reading files outside the repository."""
    try:
        resolved = candidate.resolve(strict=False)
    except (OSError, RuntimeError):
        return "invalid", _display_relative(candidate, repo_root)

    display = _display_relative(resolved, repo_root)
    if not _is_within_repo(resolved, repo_root):
        return "outside", display
    if not resolved.exists():
        return "missing", display
    return "ok", display


def _resolve_reference(raw_target, current_file_path, repo_root, allow_root_fallback=False):
    """Resolve a local reference and return (status, display_path)."""
    kind, value = _clean_local_reference(raw_target)
    if kind == "ignore":
        return "ignore", ""
    if kind == "outside":
        return "outside", value

    path_part = value
    current_file = Path(current_file_path)
    candidates = []

    if path_part.startswith("/"):
        candidates.append(repo_root / path_part.lstrip("/"))
    else:
        candidates.append(current_file.parent / path_part)
        if allow_root_fallback:
            candidates.append(repo_root / path_part)

    first_result = None
    for index, candidate in enumerate(candidates):
        status, display = _resolve_candidate(candidate, repo_root)
        if status == "ok":
            return "ok", display
        if status in ("outside", "invalid"):
            if index == 0:
                return status, display
            # A fallback candidate must not hide a missing document-relative path
            # when the fallback itself is outside the repository.
            return first_result or (status, display)
        if first_result is None:
            first_result = (status, display)
        if index == len(candidates) - 1:
            return status, display

    return first_result or ("ignore", "")


def clean_path_reference(p, current_file_path, repo_root):
    """Compatibility helper: resolve a local path reference without validation."""
    p = p.split("#", 1)[0]
    if not p:
        return None

    path_part = unquote(p).replace("\\", "/")
    if path_part.startswith("/"):
        full_path = Path(repo_root) / path_part.lstrip("/")
    else:
        full_path = Path(current_file_path).parent / path_part

    return full_path.resolve(strict=False)


def _make_violation(relative_file, line_idx, ref_type, raw_ref, resolved_path, reason):
    return {
        "file": relative_file,
        "line": line_idx,
        "ref_type": ref_type,
        "raw_ref": raw_ref,
        "resolved_path": resolved_path,
        "reason": reason,
    }


def _make_scan_error(relative_file, message):
    return {
        "file": relative_file,
        "line": 0,
        "ref_type": SCAN_ERROR_REF_TYPE,
        "raw_ref": "",
        "resolved_path": "",
        "reason": "scan_error",
        "message": message,
    }


def scan_markdown_content(content, current_file_path, repo_root):
    """Validate local references in Markdown content and return violation entries."""
    repo_root = Path(repo_root).resolve()
    current_file = Path(current_file_path)
    if not current_file.is_absolute():
        current_file = repo_root / current_file
    relative_file = _display_relative(current_file, repo_root)
    violations = []

    for line_idx, line in _iter_active_lines(content):
        # Parse links on a copy where inline code spans are masked, so code
        # snippets like `[example](missing.md)` are not treated as real links.
        link_line = INLINE_CODE_RE.sub(" ", line)
        for match in LINK_RE.finditer(link_line):
            ref_type = "Markdown Image" if match.group("image") else "Markdown Link"
            target = (match.group("dest") or "").strip()
            if target.startswith("<") and target.endswith(">"):
                target = target[1:-1].strip()

            status, resolved = _resolve_reference(
                target, current_file, repo_root, allow_root_fallback=False
            )
            if status in ("missing", "outside", "invalid"):
                violations.append(
                    _make_violation(relative_file, line_idx, ref_type, target, resolved, status)
                )

        for match in BACKTICK_RE.finditer(line):
            target = match.group(1).strip()
            if looks_like_path(target):
                status, resolved = _resolve_reference(
                    target, current_file, repo_root, allow_root_fallback=True
                )
                if status in ("missing", "outside", "invalid"):
                    violations.append(
                        _make_violation(relative_file, line_idx, "Backtick Path", target, resolved, status)
                    )

    return violations


def scan_markdown_file(filepath, repo_root):
    """Scan one Markdown file.

    Returns a list of violation entries. Read and decoding failures are returned
    as entries with ref_type 'Scan Error' instead of being ignored.
    """
    repo_root = Path(repo_root).resolve()
    filepath = Path(filepath)
    if not filepath.is_absolute():
        filepath = repo_root / filepath
    relative_file = _display_relative(filepath, repo_root)

    try:
        resolved_file = filepath.resolve(strict=False)
    except (OSError, RuntimeError) as exc:
        return [_make_scan_error(relative_file, f"Could not resolve Markdown file: {exc}")]

    if not _is_within_repo(resolved_file, repo_root):
        return [_make_scan_error(relative_file, "Markdown file resolves outside the repository.")]

    try:
        raw_content = resolved_file.read_bytes()
    except FileNotFoundError:
        return [_make_scan_error(relative_file, "Markdown file does not exist.")]
    except OSError as exc:
        reason = exc.strerror or str(exc)
        return [_make_scan_error(relative_file, f"Could not read Markdown file: {reason}")]

    try:
        content = raw_content.decode("utf-8-sig")
    except UnicodeDecodeError as exc:
        return [_make_scan_error(relative_file, f"Invalid UTF-8 in Markdown file: {exc}")]

    return scan_markdown_content(content, filepath, repo_root)


def collect_markdown_files(repo_root):
    """Collect Markdown files deterministically and report traversal errors."""
    repo_root = Path(repo_root).resolve()
    markdown_files = []
    scan_errors = []

    def on_error(exc):
        filename = getattr(exc, "filename", None)
        relative_file = _display_relative(Path(filename), repo_root) if filename else "."
        reason = getattr(exc, "strerror", None) or str(exc)
        scan_errors.append(
            _make_scan_error(relative_file, f"Could not scan directory: {reason}")
        )

    for root, dirs, files in os.walk(repo_root, onerror=on_error, followlinks=False):
        dirs[:] = sorted(d for d in dirs if d not in EXCLUDED_DIRS)
        for filename in sorted(files):
            if filename.endswith(".md"):
                markdown_files.append(Path(root) / filename)

    markdown_files.sort(key=lambda path: _display_relative(path, repo_root))
    scan_errors.sort(key=lambda entry: (entry["file"], entry["message"]))
    return markdown_files, scan_errors


def _violation_sort_key(violation):
    return (
        violation["file"],
        violation["line"],
        violation["ref_type"],
        violation["raw_ref"],
        violation["resolved_path"],
        violation.get("reason", ""),
    )


def check_repository(repo_root):
    """Run the checker over a repository and return deterministic results."""
    repo_root = Path(repo_root).resolve()
    markdown_files, scan_errors = collect_markdown_files(repo_root)
    violations = []

    for markdown_file in markdown_files:
        entries = scan_markdown_file(markdown_file, repo_root)
        for entry in entries:
            if entry["ref_type"] == SCAN_ERROR_REF_TYPE:
                scan_errors.append(entry)
            else:
                violations.append(entry)

    violations.sort(key=_violation_sort_key)
    scan_errors.sort(key=lambda entry: (entry["file"], entry["line"], entry["message"]))
    return {
        "scanned": len(markdown_files),
        "violations": violations,
        "scan_errors": scan_errors,
    }


def main(repo_root=None):
    if repo_root is None:
        repo_root = Path(__file__).resolve().parents[2]

    result = check_repository(repo_root)
    violations = result["violations"]
    scan_errors = result["scan_errors"]

    print("--- Doc Path Checker Results ---")
    print(f"Scanned {result['scanned']} Markdown files.")
    print(f"Found {len(violations)} broken path references.")
    print(f"Found {len(scan_errors)} scan errors.\n")

    if violations:
        print("Broken References:")
        for violation in violations:
            reason = violation.get("reason")
            if reason == "outside":
                detail = "resolves outside the repository"
            elif reason == "invalid":
                detail = "cannot be resolved safely"
            else:
                detail = "does not exist"
            print(
                f"  [DRIFT] {violation['file']}:{violation['line']} "
                f"({violation['ref_type']}): '{violation['raw_ref']}' {detail}."
            )

    if scan_errors:
        if violations:
            print()
        print("Scan Errors:")
        for error in scan_errors:
            print(f"  [ERROR] {error['file']}: {error['message']}")

    if violations or scan_errors:
        print()
        if scan_errors:
            sys.exit(EXIT_SCAN_ERRORS)
        sys.exit(EXIT_BROKEN_REFERENCES)

    print("All local documentation paths are valid and up-to-date!")
    sys.exit(EXIT_SUCCESS)


if __name__ == "__main__":
    main()
