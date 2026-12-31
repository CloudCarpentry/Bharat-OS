#!/usr/bin/env python3
"""Bharat-OS CMake Target-Dependency Linter.

Uses the CMake File API to extract target dependency structures
and enforce architecture-boundary policies.
"""

import os
import sys
import json
import argparse
import subprocess
from pathlib import Path

FORBIDDEN_RULES = [
    # (source_layer, target_layer, error_msg)
    ("kernel", "services", "Kernel core must never depend upward on services"),
    ("kernel", "personalities", "Kernel core must never depend on personalities"),
    ("hal_arch", "services", "HAL/Arch/Platform must never depend on services"),
    ("interface", "kernel", "Interface/UAPI contracts must never depend on kernel implementation"),
]
DEFAULT_BASELINE = "tools/lint/baselines/cmake_dependencies.json"
REPO_ROOT = Path(__file__).resolve().parents[2]


class DependencyAnalysisError(Exception):
    """Raised when the CMake File API graph is missing or inconsistent."""


def validate_hal_common_definition():
    """Keep the standalone generic HAL target independent of kernel internals."""
    cmake_path = REPO_ROOT / "core/hal/common/CMakeLists.txt"
    text = cmake_path.read_text(encoding="utf-8")
    forbidden = (
        "core/kernel/src",
        "core/kernel/include",
        "core/kernel/include/generated",
        "bharat_kernel_buildopts",
    )
    return [token for token in forbidden if token in text]

def register_query(build_dir):
    query_dir = os.path.join(build_dir, ".cmake", "api", "v1", "query", "client-linter")
    os.makedirs(query_dir, exist_ok=True)
    query_file = os.path.join(query_dir, "query.json")
    query_data = {
        "requests": [
            { "kind": "codemodel", "version": 2 }
        ]
    }
    with open(query_file, "w") as f:
        json.dump(query_data, f, indent=2)

def run_configure(preset):
    print(f"Configuring preset '{preset}' to update CMake File API codemodel...")
    res = subprocess.run(["cmake", "--preset", preset], capture_output=True, text=True)
    if res.returncode != 0:
        print(f"Error during CMake configure:\n{res.stderr}")
        return False
    return True

def get_layer(source_dir):
    if not source_dir:
        return "other"
    source_dir = source_dir.replace("\\", "/").strip("/")
    if source_dir.startswith("core/kernel"):
        return "kernel"
    if source_dir.startswith("core/hal") or source_dir.startswith("core/arch") or source_dir.startswith("core/platform"):
        return "hal_arch"
    if source_dir.startswith("core/services"):
        return "services"
    if source_dir.startswith("core/personalities"):
        return "personalities"
    if source_dir.startswith("interface"):
        return "interface"
    return "other"


def _load_json_object(path, description):
    try:
        with path.open("r", encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise DependencyAnalysisError(f"Cannot read {description} '{path}': {exc}") from exc
    if not isinstance(data, dict):
        raise DependencyAnalysisError(f"Malformed {description} '{path}': expected a JSON object")
    return data


def _reply_file(reply_dir, json_file, description):
    if not isinstance(json_file, str) or not json_file:
        raise DependencyAnalysisError(f"Malformed {description}: missing jsonFile")
    path = (reply_dir / json_file).resolve()
    try:
        path.relative_to(reply_dir.resolve())
    except ValueError as exc:
        raise DependencyAnalysisError(
            f"Malformed {description}: jsonFile escapes the reply directory"
        ) from exc
    return path


def _current_codemodel(reply_dir):
    indexes = list(reply_dir.glob("index-*.json"))
    if not indexes:
        raise DependencyAnalysisError(
            f"No CMake File API reply index found in '{reply_dir}'"
        )

    # The newest index identifies the replies for the most recent configure.
    # Do not fall back to an older index if this one is incomplete.
    index_path = max(indexes, key=lambda path: (path.stat().st_mtime_ns, path.name))
    index_data = _load_json_object(index_path, "CMake File API reply index")
    reply = index_data.get("reply")
    client_reply = reply.get("client-linter") if isinstance(reply, dict) else None
    query_reply = client_reply.get("query.json") if isinstance(client_reply, dict) else None
    responses = query_reply.get("responses") if isinstance(query_reply, dict) else None
    if not isinstance(responses, list):
        raise DependencyAnalysisError(
            f"Current reply index '{index_path}' has no client-linter query responses"
        )

    codemodel_responses = [
        response for response in responses
        if isinstance(response, dict) and response.get("kind") == "codemodel"
    ]
    if len(codemodel_responses) != 1:
        raise DependencyAnalysisError(
            f"Current reply index '{index_path}' must contain exactly one codemodel response"
        )
    response = codemodel_responses[0]
    version = response.get("version")
    if not isinstance(version, dict) or version.get("major") != 2:
        raise DependencyAnalysisError(
            f"Current reply index '{index_path}' has an invalid codemodel version"
        )
    codemodel_path = _reply_file(reply_dir, response.get("jsonFile"), "codemodel response")
    return codemodel_path, _load_json_object(codemodel_path, "CMake codemodel")


def analyze_dependencies(build_dir, baseline=None):
    reply_dir = Path(build_dir) / ".cmake" / "api" / "v1" / "reply"
    codemodel_path, data = _current_codemodel(reply_dir)
    configurations = data.get("configurations")
    if not isinstance(configurations, list) or not configurations:
        raise DependencyAnalysisError(
            f"CMake codemodel '{codemodel_path}' has no configurations"
        )

    violations = []
    for config_index, configuration in enumerate(configurations):
        if not isinstance(configuration, dict):
            raise DependencyAnalysisError(
                f"Malformed configuration at index {config_index}: expected a JSON object"
            )
        config_name = configuration.get("name", f"configuration-{config_index + 1}")
        if not isinstance(config_name, str):
            raise DependencyAnalysisError(
                f"Malformed configuration at index {config_index}: name must be a string"
            )
        target_refs = configuration.get("targets")
        if not isinstance(target_refs, list):
            raise DependencyAnalysisError(
                f"Malformed configuration '{config_name}': targets must be a JSON array"
            )

        targets_by_id = {}
        for target_ref in target_refs:
            if not isinstance(target_ref, dict):
                raise DependencyAnalysisError(
                    f"Malformed target reference in configuration '{config_name}'"
                )
            target_id = target_ref.get("id")
            if not isinstance(target_id, str) or not target_id:
                raise DependencyAnalysisError(
                    f"Target reference in configuration '{config_name}' has no identifier"
                )
            target_name = target_ref.get("name")
            if not isinstance(target_name, str) or not target_name:
                raise DependencyAnalysisError(
                    f"Target reference '{target_id}' in configuration "
                    f"'{config_name}' has no name"
                )
            target_path = _reply_file(
                reply_dir, target_ref.get("jsonFile"),
                f"target reference '{target_id}'",
            )
            target_data = _load_json_object(target_path, "CMake target")
            name = target_data.get("name")
            if not isinstance(name, str) or not name:
                raise DependencyAnalysisError(
                    f"Malformed target '{target_path}': missing target name"
                )
            if target_data.get("id") != target_id:
                raise DependencyAnalysisError(
                    f"Target identifier mismatch in '{target_path}': "
                    f"expected '{target_id}', got '{target_data.get('id')}'"
                )
            if target_name != name:
                raise DependencyAnalysisError(
                    f"Target name mismatch for identifier '{target_id}' "
                    f"in configuration '{config_name}'"
                )
            if target_id in targets_by_id:
                raise DependencyAnalysisError(
                    f"Duplicate target identifier '{target_id}' in configuration '{config_name}'"
                )
            paths = target_data.get("paths")
            if (
                not isinstance(paths, dict)
                or not isinstance(paths.get("source"), str)
                or not paths.get("source")
            ):
                raise DependencyAnalysisError(
                    f"Malformed target '{target_path}': paths.source must be a non-empty string"
                )
            source_dir = paths["source"]
            dependencies = target_data.get("dependencies", [])
            if not isinstance(dependencies, list):
                raise DependencyAnalysisError(
                    f"Malformed target '{target_path}': dependencies must be a JSON array"
                )
            targets_by_id[target_id] = {
                "name": name,
                "layer": get_layer(source_dir),
                "dependencies": dependencies,
            }

        for info in targets_by_id.values():
            for dependency in info["dependencies"]:
                if not isinstance(dependency, dict):
                    raise DependencyAnalysisError(
                        f"Malformed dependency of target '{info['name']}' "
                        f"in configuration '{config_name}'"
                    )
                dep_id = dependency.get("id")
                if not isinstance(dep_id, str) or not dep_id:
                    raise DependencyAnalysisError(
                        f"Dependency of target '{info['name']}' in configuration "
                        f"'{config_name}' has no identifier"
                    )
                # Imported/external link items are not target-ID dependencies in
                # the CMake File API and therefore do not appear in this array.
                dep_info = targets_by_id.get(dep_id)
                if dep_info is None:
                    raise DependencyAnalysisError(
                        f"Unresolved dependency identifier '{dep_id}' from target "
                        f"'{info['name']}' in configuration '{config_name}'"
                    )
                for rule_src, rule_dst, err_msg in FORBIDDEN_RULES:
                    if info["layer"] == rule_src and dep_info["layer"] == rule_dst:
                        violation_key = f"{info['name']} -> {dep_info['name']}"
                        if baseline and violation_key in baseline:
                            continue
                        violations.append({
                            "configuration": config_name,
                            "source_target": info["name"],
                            "source_layer": info["layer"],
                            "target_target": dep_info["name"],
                            "target_layer": dep_info["layer"],
                            "message": err_msg,
                        })

    return violations

def main():
    parser = argparse.ArgumentParser(description="CMake Target-Dependency Linter")
    parser.add_argument("--preset", default="x86_64-dev", help="CMake configure preset to analyze")
    parser.add_argument("--build-dir", default="build/x86_64-dev", help="Path to build directory")
    baseline_group = parser.add_mutually_exclusive_group()
    baseline_group.add_argument(
        "--baseline",
        default=DEFAULT_BASELINE,
        help=f"JSON file with known dependency debt (default: {DEFAULT_BASELINE})",
    )
    baseline_group.add_argument(
        "--no-baseline",
        action="store_true",
        help="Audit all dependency findings without applying the checked-in baseline",
    )
    parser.add_argument("--report", help="Output markdown report path")
    parser.add_argument("--strict", action="store_true", help="Fail with non-zero on violations")

    args = parser.parse_args()

    hal_common_violations = validate_hal_common_definition()
    if hal_common_violations:
        for token in hal_common_violations:
            print(f"[VIOLATION] hal_common references kernel-private input: {token}")
        sys.exit(1)

    # Register the File API query
    register_query(args.build_dir)

    # Run CMake configure to populate the API files
    if not run_configure(args.preset):
        sys.exit(1)

    # Load baseline
    baseline_set = set()
    baseline_path = REPO_ROOT / args.baseline if args.baseline else None
    if not args.no_baseline and baseline_path and baseline_path.exists():
        with baseline_path.open("r", encoding="utf-8") as f:
            baseline_set = set(json.load(f))

    # Analyze
    try:
        violations = analyze_dependencies(args.build_dir, baseline_set)
    except DependencyAnalysisError as exc:
        print(f"Analysis failed: {exc}", file=sys.stderr)
        sys.exit(1)

    print(f"\n--- CMake Dependency Linter Results ({args.preset}) ---")
    print(f"Violations found: {len(violations)}")
    for v in violations:
        print(f"  [VIOLATION] [{v['configuration']}] {v['source_target']} ({v['source_layer']}) -> {v['target_target']} ({v['target_layer']})")
        print(f"    Reason: {v['message']}")

    # Write report if requested
    if args.report:
        with open(args.report, "w") as f:
            f.write("# CMake Target-Dependency Linter Report\n\n")
            f.write(f"- Build Preset analyzed: **{args.preset}**\n")
            f.write(f"- Violations found: **{len(violations)}**\n\n")
            if violations:
                f.write("| Configuration | Source Target | Source Layer | Dependency | Target Layer | Error Message |\n")
                f.write("|---|---|---|---|---|---|\n")
                for v in violations:
                    f.write(f"| `{v['configuration']}` | `{v['source_target']}` | `{v['source_layer']}` | `{v['target_target']}` | `{v['target_layer']}` | {v['message']} |\n")
            else:
                f.write("No dependency violations detected. Architecture boundaries are clean!\n")
        print(f"Report written to {args.report}")

    if args.strict and violations:
        sys.exit(1)
    sys.exit(0)

if __name__ == "__main__":
    main()
