"""Configuration metadata and CLI helpers for authentic footprint reports."""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any, Optional

from tools.build.elf_measurement import (
    STATUS_BLOCKED,
    STATUS_FAIL,
    STATUS_PASS,
    STATUS_REPORT_ONLY,
    compare_footprint_measurements,
)
from tools.build.models import ResolvedTarget
from tools.pack_resolver import image


_PROFILE_OPTIONS = (
    "BHARAT_PROFILE_MMU_FULL",
    "BHARAT_PROFILE_MMU_LITE",
    "BHARAT_PROFILE_MPU_ONLY",
)
_BUILD_OPTION_RE = re.compile(
    r"^(?:BHARAT_[A-Z0-9_]+|ARCH|CMAKE_BUILD_TYPE|"
    r"CMAKE_C_FLAGS(?:_[A-Z]+)?|CMAKE_CXX_FLAGS(?:_[A-Z]+)?|"
    r"CMAKE_ASM_FLAGS(?:_[A-Z]+)?|CMAKE_EXE_LINKER_FLAGS(?:_[A-Z]+)?|"
    r"CMAKE_SHARED_LINKER_FLAGS(?:_[A-Z]+)?|CMAKE_MODULE_LINKER_FLAGS(?:_[A-Z]+)?)$"
)
_PATH_OPTION_RE = re.compile(r"(?:^|_)(?:DIR|FILE|PATH|ROOT|OUTPUT|OBJDUMP)$")


class FootprintReportError(ValueError):
    """Raised when build metadata cannot safely qualify a footprint report."""


def _read_cache(path: Path) -> dict[str, str]:
    if not path.is_file():
        raise FootprintReportError(f"Build cache is missing: {path}")
    values: dict[str, str] = {}
    try:
        contents = path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise FootprintReportError(f"Cannot read build cache {path}: {exc}") from exc
    for line in contents.splitlines():
        if not line or line.startswith(("#", "//")) or ":" not in line or "=" not in line:
            continue
        left, value = line.split("=", 1)
        key, _value_type = left.split(":", 1)
        values[key] = value
    return values


def _cmake_compiler_info(build_dir: Path, language: str) -> dict[str, str]:
    compiler_files = list((build_dir / "CMakeFiles").glob(f"*/CMake{language}Compiler.cmake"))
    if not compiler_files:
        raise FootprintReportError(f"Generated CMake {language} compiler metadata is missing")
    compiler_file = max(
        compiler_files,
        key=lambda path: tuple(int(part) for part in re.findall(r"\d+", path.parent.name)),
    )
    try:
        text = compiler_file.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise FootprintReportError(
            f"Cannot read generated CMake {language} compiler metadata: {exc}"
        ) from exc

    def extract(variable: str, required: bool = True) -> str:
        match = re.search(
            rf'^set\({re.escape(variable)}\s+"([^"]*)"\)',
            text,
            re.MULTILINE,
        )
        value = match.group(1).strip() if match else ""
        if required and not value:
            raise FootprintReportError(
                f"Generated CMake compiler metadata lacks {variable}"
            )
        return value

    return {
        "path": extract(f"CMAKE_{language}_COMPILER"),
        "id": extract(f"CMAKE_{language}_COMPILER_ID"),
        "version": extract(f"CMAKE_{language}_COMPILER_VERSION", required=False),
        "target": extract(f"CMAKE_{language}_COMPILER_TARGET", required=False),
    }


def _tool_version(executable: str) -> str:
    try:
        result = subprocess.run(
            [executable, "--version"],
            capture_output=True,
            text=True,
            timeout=10,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise FootprintReportError(
            f"Cannot determine tool version using {Path(executable).name}: {exc}"
        ) from exc
    output = (result.stdout or result.stderr).splitlines()
    if result.returncode != 0 or not output or not output[0].strip():
        raise FootprintReportError(
            f"Cannot determine tool version using {Path(executable).name}"
        )
    return output[0].strip()


def _resolve_linker(
    build_dir: Path,
    cache: dict[str, str],
    compiler: dict[str, str],
) -> str:
    configured = cache.get("CMAKE_LINKER", "").strip()
    if configured:
        resolved = shutil.which(configured) or configured
        if Path(resolved).is_file():
            return str(Path(resolved).absolute())
        raise FootprintReportError(f"Configured CMAKE_LINKER is unavailable: {configured}")

    ninja_file = build_dir / "build.ninja"
    if not ninja_file.is_file():
        raise FootprintReportError(
            "CMake cache does not identify CMAKE_LINKER and generated Ninja rules are missing"
        )
    try:
        ninja_rules = ninja_file.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise FootprintReportError(f"Cannot read generated Ninja rules: {exc}") from exc
    linkers = sorted(set(re.findall(r"-fuse-ld=([A-Za-z0-9._+-]+)", ninja_rules)))
    if len(linkers) > 1:
        raise FootprintReportError("Generated build uses multiple linker selections")
    linker_arg = f"-print-prog-name=ld.{linkers[0]}" if linkers else "-print-prog-name=ld"
    try:
        result = subprocess.run(
            [compiler["path"], linker_arg],
            capture_output=True,
            text=True,
            timeout=10,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        raise FootprintReportError(f"Cannot resolve the configured linker: {exc}") from exc
    reported = result.stdout.strip()
    resolved = shutil.which(reported) or reported
    if result.returncode != 0 or not resolved or not Path(resolved).is_file():
        selection = linkers[0] if linkers else "compiler default"
        raise FootprintReportError(
            f"Cannot resolve linker {selection!r} from generated build settings"
        )
    return str(Path(resolved).absolute())


def _enabled(value: Optional[str]) -> bool:
    return str(value or "").strip().upper() in ("1", "ON", "TRUE", "YES")


def _memory_profile(cache: dict[str, str], config_header: Path) -> str:
    configured = [key for key in _PROFILE_OPTIONS if _enabled(cache.get(key))]
    if len(configured) != 1:
        raise FootprintReportError(
            "CMake cache must enable exactly one supported memory profile "
            "(Full MMU, MMU-Lite, or MPU-only)"
        )
    if not config_header.is_file():
        raise FootprintReportError(f"Generated configuration header is missing: {config_header}")
    try:
        header = config_header.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        raise FootprintReportError(f"Cannot read generated configuration header: {exc}") from exc
    generated_profiles = {}
    for macro in _PROFILE_OPTIONS:
        matches = re.findall(
            rf"^\s*#\s*define\s+{re.escape(macro)}\b[ \t]*(\S*)",
            header,
            re.MULTILINE,
        )
        if matches:
            generated_profiles[macro] = matches[-1] not in ("0", "OFF", "FALSE")
    if generated_profiles:
        if (
            configured[0] not in generated_profiles
            or not generated_profiles[configured[0]]
            or any(enabled for macro, enabled in generated_profiles.items() if macro != configured[0])
        ):
            raise FootprintReportError("CMake cache and generated header disagree on memory profile")
    else:
        def defined(name: str) -> bool:
            matches = re.findall(
                rf"^\s*#\s*define\s+{re.escape(name)}\b[ \t]*(\S*)",
                header,
                re.MULTILINE,
            )
            return bool(matches) and matches[-1] not in ("0", "OFF", "FALSE")

        if configured[0] == "BHARAT_PROFILE_MPU_ONLY":
            agrees = defined("BHARAT_ENABLE_MPU") and not defined("BHARAT_ENABLE_MMU")
        else:
            agrees = defined("BHARAT_ENABLE_MMU")
        if not agrees:
            raise FootprintReportError(
                "CMake memory profile is inconsistent with generated MMU/MPU configuration"
            )
    if configured[0] == "BHARAT_PROFILE_MMU_FULL":
        return "MMU_FULL"
    if configured[0] == "BHARAT_PROFILE_MMU_LITE":
        return "MMU_LITE"
    return "MPU_ONLY"


def _build_options(
    cache: dict[str, str],
    compilers: dict[str, dict[str, str]],
    linker: str,
    build_dir: Path,
    source_dir: Path,
) -> dict[str, Any]:
    options: dict[str, Any] = {}
    for name, value in cache.items():
        if not _BUILD_OPTION_RE.fullmatch(name) or _PATH_OPTION_RE.search(name):
            continue
        normalized = value.strip()
        if Path(normalized).is_absolute():
            continue
        normalized = normalized.replace(str(build_dir.resolve()), "<BUILD>")
        normalized = normalized.replace(str(source_dir.resolve()), "<SOURCE>")
        options[name] = normalized
    for language, compiler in compilers.items():
        options[f"CMAKE_{language}_COMPILER_ID"] = compiler["id"]
        options[f"CMAKE_{language}_COMPILER_VERSION"] = compiler["version"]
        options[f"CMAKE_{language}_COMPILER_VERSION_OUTPUT"] = compiler["version_output"]
        if compiler["target"]:
            options[f"CMAKE_{language}_COMPILER_TARGET"] = compiler["target"]
    options["CMAKE_LINKER"] = Path(linker).name
    options["CMAKE_LINKER_VERSION"] = _tool_version(linker)
    return dict(sorted(options.items()))


def build_configuration(
    target: ResolvedTarget,
    build_dir: Path,
) -> dict[str, Any]:
    """Derive comparable configuration only from resolved target and CMake evidence."""
    cache = _read_cache(Path(build_dir) / "CMakeCache.txt")
    compilers = {"C": _cmake_compiler_info(Path(build_dir), "C")}
    for language in ("CXX", "ASM"):
        compiler_files = list((Path(build_dir) / "CMakeFiles").glob(f"*/CMake{language}Compiler.cmake"))
        if compiler_files:
            compilers[language] = _cmake_compiler_info(Path(build_dir), language)
    for metadata in compilers.values():
        metadata["version_output"] = _tool_version(metadata["path"])

    linker = _resolve_linker(Path(build_dir), cache, compilers["C"])
    toolchain_file = cache.get("CMAKE_TOOLCHAIN_FILE", "").strip()
    if not toolchain_file:
        raise FootprintReportError("CMake cache does not identify CMAKE_TOOLCHAIN_FILE")
    toolchain_path = Path(toolchain_file)
    if not toolchain_path.is_file():
        raise FootprintReportError(f"Configured CMake toolchain file is missing: {toolchain_file}")
    try:
        toolchain_digest = hashlib.sha256(toolchain_path.read_bytes()).hexdigest()
    except OSError as exc:
        raise FootprintReportError(f"Cannot read configured CMake toolchain file: {exc}") from exc

    configured_board = cache.get("BHARAT_TARGET_BOARD", "").strip()
    if not configured_board:
        raise FootprintReportError("CMake cache does not identify BHARAT_TARGET_BOARD")
    configured_personality = cache.get("BHARAT_PERSONALITY_PROFILE", "").strip().upper()
    if not isinstance(target.personality_profile, str):
        raise FootprintReportError("Resolved target personality is unavailable")
    target_personality = target.personality_profile.strip().upper()
    if not configured_personality or configured_personality != target_personality:
        raise FootprintReportError(
            "Resolved target personality does not match BHARAT_PERSONALITY_PROFILE "
            f"({target_personality!r} != {configured_personality!r})"
        )

    raw_cpu_count = cache.get("BHARAT_MAX_CORES", "").strip()
    if not raw_cpu_count or raw_cpu_count.upper() == "AUTO":
        raw_cpu_count = cache.get("BHARAT_LOGICAL_CPU_COUNT", "").strip()
    if (not raw_cpu_count or raw_cpu_count.upper() == "AUTO") and target.run and target.run.smp is not None:
        raw_cpu_count = str(target.run.smp)
    try:
        cpu_count = int(raw_cpu_count)
    except (TypeError, ValueError) as exc:
        raise FootprintReportError("Resolved CPU count is unavailable or malformed") from exc
    if cpu_count < 1:
        raise FootprintReportError("Resolved CPU count must be positive")

    memory_profile = _memory_profile(
        cache,
        Path(build_dir) / image.CONFIG_HEADER,
    )
    compiler = "; ".join(
        f"{language}={metadata['id']}"
        f"{' ' + metadata['version'] if metadata['version'] else ''} "
        f"({metadata['version_output']})"
        for language, metadata in sorted(compilers.items())
    )
    if not all(
        isinstance(value, str) and value.strip()
        for value in (target.arch, target.board, target.name)
    ):
        raise FootprintReportError("Resolved target lacks architecture, board, or target name")

    return {
        "board": target.board.strip(),
        "target": target.name.strip(),
        "memory_profile": memory_profile,
        "personality_profile": configured_personality,
        "cpu_count": cpu_count,
        "compiler": compiler,
        "toolchain": (
            f"{toolchain_path.name} sha256:"
            f"{toolchain_digest}"
        ),
        "build_options": _build_options(
            cache,
            compilers,
            linker,
            Path(build_dir),
            Path(__file__).resolve().parents[2],
        ),
    }


def _load_report(path: Path) -> tuple[dict[str, Any], Optional[dict[str, Any]]]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise FootprintReportError(f"Cannot read footprint report {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise FootprintReportError(f"Footprint report must be a JSON object: {path}")
    provenance = data.get("provenance")
    if provenance is not None and not isinstance(provenance, dict):
        provenance = None
    measurement = data.get("elf_measurement", data)
    if not isinstance(measurement, dict):
        raise FootprintReportError(f"ELF measurement is unavailable in {path}")
    normalized = dict(measurement)
    if "architecture" not in normalized and isinstance(data.get("arch"), str):
        normalized["architecture"] = data["arch"]
    if "configuration" not in normalized and isinstance(data.get("configuration"), dict):
        normalized["configuration"] = data["configuration"]
    return normalized, provenance


def _format_result(result: dict[str, Any], output_format: str) -> str:
    if output_format == "json":
        return json.dumps(result, indent=2, sort_keys=True) + "\n"
    lines = [
        f"Status: {result['status']}",
        f"Comparison: {result.get('comparison_status', result['status'])}",
    ]
    if result.get("thresholds"):
        lines.append("Thresholds: " + json.dumps(result["thresholds"], sort_keys=True))
    else:
        lines.append("Thresholds: none (report-only)")
    if result.get("deltas"):
        for metric, delta in result["deltas"].items():
            lines.append(f"{metric}: {delta if delta is not None else 'unavailable'}")
    for reason in result.get("blocked", []):
        lines.append(f"BLOCKED: {reason}")
    for reason in result.get("exceeded", []):
        lines.append(f"EXCEEDED: {reason}")
    return "\n".join(lines) + "\n"


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Compare two canonical Bharat-OS footprint-report.json files."
    )
    parser.add_argument("--baseline", type=Path, required=True, help="Baseline footprint report")
    parser.add_argument("--candidate", type=Path, required=True, help="Candidate footprint report")
    parser.add_argument(
        "--max-text-growth", type=int, help="Maximum allowed .text growth in bytes"
    )
    parser.add_argument(
        "--max-bss-growth", type=int, help="Maximum allowed .bss growth in bytes"
    )
    parser.add_argument(
        "--max-per-cpu-growth", type=int, help="Maximum allowed per-CPU storage growth in bytes"
    )
    parser.add_argument(
        "--max-packaged-growth", type=int, help="Maximum allowed packaged ELF growth in bytes"
    )
    parser.add_argument(
        "--max-ram-growth", type=int, help="Maximum allowed static lower-bound RAM growth in bytes"
    )
    parser.add_argument(
        "--format", choices=("text", "json"), default="text", help="Output format"
    )
    return parser


def main(argv: Optional[list[str]] = None) -> int:
    args = _parser().parse_args(argv)
    baseline = candidate = None
    thresholds = {
        "max_text_growth": args.max_text_growth,
        "max_bss_growth": args.max_bss_growth,
        "max_per_cpu_growth": args.max_per_cpu_growth,
        "max_packaged_growth": args.max_packaged_growth,
        "max_ram_growth": args.max_ram_growth,
    }
    active_thresholds = {key: value for key, value in thresholds.items() if value is not None}

    try:
        baseline, baseline_provenance = _load_report(args.baseline)
        candidate, candidate_provenance = _load_report(args.candidate)
        comparison = compare_footprint_measurements(
            baseline,
            candidate,
            **thresholds,
        )
    except FootprintReportError as exc:
        comparison = {
            "status": STATUS_BLOCKED,
            "deltas": {},
            "exceeded": [],
            "blocked": [str(exc)],
        }
        baseline_provenance = None
        candidate_provenance = None
    if comparison["status"] == STATUS_BLOCKED:
        for label, report in (("baseline", baseline), ("candidate", candidate)):
            if isinstance(report, dict) and report.get("configuration_error"):
                comparison["blocked"].append(
                    f"{label} configuration unavailable: {report['configuration_error']}"
                )

    result = {
        **comparison,
        "comparison_status": comparison["status"],
        "status": (
            STATUS_REPORT_ONLY
            if not active_thresholds and comparison["status"] == STATUS_PASS
            else comparison["status"]
        ),
        "thresholds": dict(sorted(active_thresholds.items())),
        "baseline_provenance": baseline_provenance,
        "candidate_provenance": candidate_provenance,
    }
    sys.stdout.write(_format_result(result, args.format))
    if comparison["status"] == STATUS_BLOCKED:
        return 2
    if comparison["status"] == STATUS_FAIL:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
