#!/usr/bin/env python3
"""
Bharat-OS Profile Consistency Checker
Scans build_config.json for active profiles and ensures they are documented in README/docs.

Exit codes:
  0 - valid configuration and all build profiles are documented
  1 - validation failure (missing or unreadable documentation)
  2 - missing, unreadable, malformed or invalid build configuration
"""

import json
import re
import sys
from pathlib import Path

# Configuration
REPO_ROOT = Path(__file__).parent.parent
BUILD_CONFIG = REPO_ROOT / "build_config.json"
DOCS_DIRS = [
    REPO_ROOT / "README.md",
    REPO_ROOT / "docs/architecture",
]

# Exact normalized matching aliases
PROFILE_ALIASES = {
    "AUTOMOBILE": {"AUTOMOBILE", "AUTOMOTIVE", "AUTOMOTIVE_PROFILE"},
    "EV_AUTOMOBILE": {"EV_AUTOMOBILE", "EV_AUTOMOTIVE", "ELECTRIC_VEHICLE", "EV"},
    "MOBILE": {"MOBILE"},
    "IOT": {"IOT"},
    "LAPTOP": {"LAPTOP"},
    "MEDICAL": {"MEDICAL"},
}

PROFILE_TOKEN_RE = re.compile(r"^[A-Z][A-Z0-9_]*$")
DOC_TOKEN_RE = re.compile(r"\b[A-Z][A-Z0-9_-]*[A-Z0-9_]\b")


class ProfileCheckerError(Exception):
    """Base error for checker failures with a deterministic exit code."""

    exit_code = 1

    def __init__(self, errors):
        if isinstance(errors, str):
            errors = [errors]
        self.errors = tuple(sorted(errors))
        super().__init__("; ".join(self.errors))


class ConfigError(ProfileCheckerError):
    """Configuration could not be loaded or validated."""

    exit_code = 2


class MissingConfigError(ConfigError):
    """Configuration file does not exist."""


class InvalidConfigError(ConfigError):
    """Configuration file is unreadable, malformed or fails validation."""


class DocumentationError(ProfileCheckerError):
    """Documentation could not be read completely."""


def normalize_token(token):
    """Normalize a token for comparison: uppercase, replace spaces and - with _."""
    return re.sub(r"[\s-]+", "_", token.strip()).upper()


def get_profile_aliases(profile):
    """Return normalized aliases for a normalized profile name."""
    normalized = normalize_token(profile)
    aliases = set()
    for key, values in PROFILE_ALIASES.items():
        if normalize_token(key) == normalized:
            aliases.update(normalize_token(alias) for alias in values)
    return aliases


def validate_build_config(data):
    """Validate build_config.json data and return the normalized profile set."""
    if not isinstance(data, dict):
        raise InvalidConfigError("configuration root must be a JSON object")

    if "builds" not in data:
        raise InvalidConfigError("configuration must contain a 'builds' field")

    builds = data["builds"]
    if not isinstance(builds, dict):
        raise InvalidConfigError("'builds' must be a JSON object")

    if not builds:
        raise InvalidConfigError("'builds' must contain at least one build entry")

    errors = []
    profiles = set()

    for build_id in sorted(builds, key=lambda key: str(key)):
        build_config = builds[build_id]

        if not isinstance(build_id, str) or not build_id.strip():
            errors.append("build entries must have non-empty string identifiers")
            continue

        if not isinstance(build_config, dict):
            errors.append(f"build '{build_id}' must be a JSON object")
            continue

        if "profile" not in build_config:
            errors.append(f"build '{build_id}' is missing the 'profile' field")
            continue

        profile = build_config["profile"]
        if not isinstance(profile, str):
            errors.append(f"build '{build_id}' profile must be a string")
            continue

        if not profile.strip():
            errors.append(f"build '{build_id}' profile must not be empty")
            continue

        normalized = normalize_token(profile)
        if not PROFILE_TOKEN_RE.fullmatch(normalized):
            errors.append(f"build '{build_id}' has invalid profile value {profile!r}")
            continue

        profiles.add(normalized)

    if errors:
        raise InvalidConfigError(errors)

    if not profiles:
        raise InvalidConfigError("'builds' must define at least one profile")

    return profiles


def get_build_profiles(config_path):
    """Extract unique normalized profile names from build_config.json.

    Raises MissingConfigError for a missing file and InvalidConfigError for an
    unreadable, malformed or invalid file.
    """
    path = Path(config_path)

    if not path.exists():
        raise MissingConfigError(f"{path} not found")

    if not path.is_file():
        raise InvalidConfigError(f"{path} is not a file")

    try:
        raw = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        raise InvalidConfigError(f"cannot read {path}: {exc}") from exc

    try:
        data = json.loads(raw)
    except (json.JSONDecodeError, RecursionError) as exc:
        raise InvalidConfigError(f"cannot parse {path}: {exc}") from exc

    try:
        return validate_build_config(data)
    except InvalidConfigError as exc:
        raise InvalidConfigError([f"{path}: {error}" for error in exc.errors]) from exc


def get_documented_tokens(paths):
    """Scan files and recursively scan directories for uppercase tokens.

    Raises DocumentationError if a configured path is missing or any
    documentation file cannot be read.
    """
    tokens = set()
    errors = []

    for configured_path in paths:
        path = Path(configured_path)

        try:
            if path.is_file():
                files = [path]
            elif path.is_dir():
                files = sorted(path.rglob("*.md"), key=lambda item: str(item))
            else:
                errors.append(f"documentation path not found: {path}")
                continue
        except OSError as exc:
            errors.append(f"cannot access documentation path {path}: {exc}")
            continue

        for file in files:
            try:
                content = file.read_text(encoding="utf-8")
            except (OSError, UnicodeDecodeError) as exc:
                errors.append(f"cannot read documentation file {file}: {exc}")
                continue
            tokens.update(normalize_token(token) for token in DOC_TOKEN_RE.findall(content))

    if errors:
        raise DocumentationError(errors)

    return tokens


def main(config_path=None, docs_paths=None):
    print("Bharat-OS Profile Inventory Checker")
    print("-" * 40)

    config_path = BUILD_CONFIG if config_path is None else config_path
    docs_paths = DOCS_DIRS if docs_paths is None else docs_paths

    try:
        build_profiles = get_build_profiles(config_path)
    except ConfigError as exc:
        for error in exc.errors:
            print(f"Error: {error}")
        return exc.exit_code

    profiles = sorted(build_profiles)
    print("Known build profiles:")
    for profile in profiles:
        print(f"- {profile}")

    try:
        doc_tokens = get_documented_tokens(docs_paths)
    except DocumentationError as exc:
        for error in exc.errors:
            print(f"Error: {error}")
        return exc.exit_code

    # Check for undocumented profiles using exact normalized token matching.
    missing = []
    for profile in profiles:
        if profile in doc_tokens:
            continue

        aliases = get_profile_aliases(profile)
        if any(alias in doc_tokens for alias in aliases):
            continue

        missing.append(profile)
    missing.sort()

    print("\nDocumented profile tokens (subset):")
    # Only print tokens that resemble profiles for brevity
    relevant_tokens = sorted(
        token for token in doc_tokens
        if any(profile in token or token in profile for profile in profiles)
        or token in {"RT", "SAFETY"}
    )
    for token in relevant_tokens[:15]:
        print(f"- {token}")
    if len(relevant_tokens) > 15:
        print(f"- ... ({len(relevant_tokens) - 15} more)")

    if missing:
        print("\nERR: The following build profiles are not mentioned in README or docs:")
        for profile in missing:
            print(f"- {profile}")
        print("\nPlease update README.md or docs/architecture/ to include these profiles.")
        return 1

    print("\nOK: All build_config profiles are mentioned in README/docs.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
