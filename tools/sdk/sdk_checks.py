#!/usr/bin/env python3
"""Offline SDK sysroot, artifact and public-header validation helpers.

This module is static and read-only unless ``build_sysroot.py`` asks it to scan
an installed sysroot and write its manifest. It does not run a compiler,
linker, emulator or CMake. It reuses the existing archive/ELF inspection
modules for archive validation and the existing SDK header-containment include
paths as its authority.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import struct
import subprocess
import sys
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any, Dict, List, Optional, Sequence, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bench import archive_footprint as _archive_footprint  # noqa: E402
from tools.bench import elf_footprint as _elf_footprint  # noqa: E402

SCHEMA_VERSION = 1
MANIFEST_SCHEMA_VERSION = 2

SUPPORTED_ARCHITECTURES = ("x86_64", "arm64", "riscv64", "arm32", "riscv32")
SUPPORTED_BACKENDS = ("HOST", "NATIVE")
BASE_LIBRARIES = ("core", "process", "ipc", "device", "cap")
ALL_LIBRARIES = BASE_LIBRARIES + ("compute",)
BUILD_TYPE_ALIASES = {
    "debug": "Debug",
    "release": "Release",
    "relwithdebinfo": "RelWithDebInfo",
    "minsizerel": "MinSizeRel",
}
PROFILE_ALIASES = {
    "desktop": "DESKTOP",
    "server": "SERVER",
    "mobile": "MOBILE",
    "appliance": "APPLIANCE",
    "edge": "EDGE",
    "drone": "DRONE",
    "robot": "ROBOT",
    "rtos": "RTOS",
    "automobile": "AUTOMOBILE",
    "automotive_ecu": "AUTOMOTIVE_ECU",
    "automotive_infotainment": "AUTOMOTIVE_INFOTAINMENT",
    "ev_automobile": "EV_AUTOMOBILE",
    "medical": "MEDICAL",
    "laptop": "LAPTOP",
    "iot": "IOT",
    "micro": "MICRO",
    "small": "SMALL",
}

WINDOWS_DRIVE_RE = re.compile(r"^[A-Za-z]:")

# Same public include-path authority as interface/sdk/tests/check_public_headers.cmake.
PUBLIC_BUILD_INCLUDE_ROOTS = (
    "interface/sdk/include",
    "interface/uapi",
    "interface/include",
)
PUBLIC_HEADER_AUTHORITY = "interface/sdk/tests/check_public_headers.cmake"

NATIVE_IMPLEMENTATION_CLASSIFICATIONS = {
    "bharat/uapi/syscall/bh_syscall_numbers.h": (
        "valid_private_implementation_dependency",
        "native SDK consumes build-generated syscall numbers through a private include path; generated headers are not installed in the public SDK",
    ),
    "bharat/uapi/syscall/bh_syscall.h": (
        "valid_private_implementation_dependency",
        "native syscall bridge consumes the authoritative syscall declaration; generated numbers are wired by the NATIVE SDK build and not exported",
    ),
    "bharat/syscalls.h": (
        "valid_private_implementation_dependency",
        "in-tree syscall wrapper declarations; not installed in the public SDK",
    ),
    "bharat/uapi/init/bootstrap.h": (
        "valid_private_implementation_dependency",
        "native runtime implementation reads startup data through in-tree UAPI headers; public SDK headers do not expose it",
    ),
    "bharat/runtime/runtime.h": (
        "valid_private_implementation_dependency",
        "native thread backend links the in-tree bharat_libruntime and uses its private runtime header",
    ),
    "thread_user.h": (
        "valid_private_implementation_dependency",
        "native thread backend uses private core/lib thread helpers supplied by the in-tree native build",
    ),
}

SYSTEM_HEADERS = {
    "assert.h", "complex.h", "ctype.h", "errno.h", "fenv.h", "float.h",
    "inttypes.h", "iso646.h", "limits.h", "locale.h", "math.h", "setjmp.h",
    "signal.h", "stdalign.h", "stdarg.h", "stdatomic.h", "stdbool.h",
    "stddef.h", "stdint.h", "stdio.h", "stdlib.h", "stdnoreturn.h",
    "string.h", "tgmath.h", "threads.h", "time.h", "uchar.h", "wchar.h",
    "wctype.h", "unistd.h", "pthread.h", "string.h", "sys/types.h",
}

KERNEL_PRIVATE_ROOTS = (
    "core/kernel/",
    "core/arch/",
    "core/hal/",
    "platform/",
)


class SdkToolError(Exception):
    """Controlled CLI/tool error with a stable code."""

    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code
        self.message = message


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def to_posix_path(value: Any) -> str:
    """Return a forward-slash path string without resolving or touching it."""
    if isinstance(value, PureWindowsPath):
        return value.as_posix()
    if isinstance(value, Path):
        return value.as_posix()
    text = str(value).strip()
    if WINDOWS_DRIVE_RE.match(text):
        return PureWindowsPath(text).as_posix()
    return text.replace("\\", "/")


def normalize_manifest_relpath(raw: Any, field: str = "path") -> str:
    """Validate a manifest-relative POSIX path. Rejects traversal and absolutes."""
    if not isinstance(raw, str) or not raw.strip():
        raise SdkToolError("invalid_manifest_path", f"{field} is empty or not a string")
    cleaned = to_posix_path(raw)
    if cleaned.startswith("/") or cleaned.startswith("//") or WINDOWS_DRIVE_RE.match(cleaned):
        raise SdkToolError("invalid_manifest_path", f"{field} must be relative: {raw!r}")
    parts: List[str] = []
    for part in PurePosixPath(cleaned).parts:
        if part in ("", "."):
            continue
        if part == "..":
            raise SdkToolError("invalid_manifest_path", f"{field} has parent traversal: {raw!r}")
        parts.append(part)
    if not parts:
        raise SdkToolError("invalid_manifest_path", f"{field} is empty")
    return "/".join(parts)


def display_path(path: Path, repo_root: Path) -> str:
    """Deterministic POSIX path, repo-relative when inside the repository."""
    resolved_root = repo_root.resolve()
    try:
        resolved = path.resolve()
    except OSError:
        resolved = path
    try:
        rel = resolved.relative_to(resolved_root)
        return rel.as_posix()
    except ValueError:
        return to_posix_path(resolved)


def normalize_architecture(value: Optional[str]) -> Optional[str]:
    if value is None:
        return None
    text = str(value).strip().lower()
    aliases = {
        "x86_64": "x86_64", "amd64": "x86_64", "x64": "x86_64",
        "arm64": "arm64", "aarch64": "arm64",
        "riscv64": "riscv64", "rv64": "riscv64",
        "arm32": "arm32", "arm": "arm32", "armv7": "arm32", "armv7a": "arm32",
        "riscv32": "riscv32", "rv32": "riscv32",
    }
    return aliases.get(text)


def canonical_build_type(value: Optional[str]) -> Optional[str]:
    if value is None:
        return None
    return BUILD_TYPE_ALIASES.get(str(value).strip().lower())


def canonical_profile(value: Optional[str]) -> Optional[str]:
    if value is None:
        return None
    text = str(value).strip().upper()
    return PROFILE_ALIASES.get(text.lower(), text)


def validate_output_directory(raw: Optional[str], repo_root: Path) -> Path:
    """Validate a safe local output directory without creating it."""
    if raw is None or not str(raw).strip():
        raise SdkToolError("invalid_output_directory", "output directory is empty")
    text = str(raw).strip()
    if WINDOWS_DRIVE_RE.match(text) and os.name != "nt":
        # Keep deterministic syntax checks usable for Windows path inputs on Linux.
        pure = PureWindowsPath(text)
        parts = [part for part in pure.parts if part not in (pure.anchor,)]
        if not parts:
            raise SdkToolError("unsafe_output_directory", "output directory must not be a drive root")
        if any(part == ".." for part in pure.parts):
            raise SdkToolError("unsafe_output_directory", "output directory must not contain '..'")
        raise SdkToolError(
            "unsupported_platform_path",
            "a Windows drive path cannot be resolved on this host; pass a host-local path",
        )
    if any(part == ".." for part in re.split(r"[\\/]+", text) if part):
        raise SdkToolError("unsafe_output_directory", "output directory must not contain '..'")
    path = Path(text).expanduser()
    if not path.is_absolute():
        path = Path.cwd() / path
    try:
        resolved = path.resolve()
    except OSError as exc:
        raise SdkToolError("invalid_output_directory", f"cannot resolve output directory: {exc}") from exc
    anchor = Path(resolved.anchor)
    if resolved == anchor or resolved.parent == resolved:
        raise SdkToolError("unsafe_output_directory", "output directory must not be a filesystem root")
    if resolved == repo_root.resolve():
        raise SdkToolError("unsafe_output_directory", "output directory must not be the repository root")
    if resolved.exists() and not resolved.is_dir():
        raise SdkToolError("invalid_output_directory", f"output path is not a directory: {resolved}")
    return resolved


def validate_syntax_only_output_path(raw: str) -> Dict[str, Any]:
    """Deterministic output-path syntax check that also accepts Windows paths."""
    text = str(raw).strip()
    if not text:
        raise SdkToolError("invalid_output_directory", "output directory is empty")
    if text.startswith("//") or text.startswith("\\\\"):
        raise SdkToolError("unsafe_output_directory", "output directory must not be a UNC path")
    if WINDOWS_DRIVE_RE.match(text):
        pure = PureWindowsPath(text)
        if not pure.parts or len(pure.parts) <= 1:
            raise SdkToolError("unsafe_output_directory", "output directory must not be a drive root")
        if any(part == ".." for part in pure.parts):
            raise SdkToolError("unsafe_output_directory", "output directory must not contain '..'")
        return {"host": "windows", "path": pure.as_posix()}
    pure_posix = PurePosixPath(text)
    if text.startswith("/") and len(pure_posix.parts) <= 1:
        raise SdkToolError("unsafe_output_directory", "output directory must not be the filesystem root")
    if any(part == ".." for part in pure_posix.parts):
        raise SdkToolError("unsafe_output_directory", "output directory must not contain '..'")
    return {"host": "posix", "path": pure_posix.as_posix()}


def _load_json_object(path: Path, code: str, what: str) -> Dict[str, Any]:
    if not path.is_file():
        raise SdkToolError(code, f"{what} not found: {path}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise SdkToolError(code, f"cannot read {what} {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise SdkToolError(code, f"{what} must be a JSON object: {path}")
    return data


def _infer_preset_architecture(cache: Dict[str, Any], toolchain: Optional[str]) -> Optional[str]:
    for key in ("ARCH", "BHARAT_ARCH", "CMAKE_SYSTEM_PROCESSOR"):
        value = cache.get(key)
        if value:
            arch = normalize_architecture(str(value))
            if arch:
                return arch
    if not toolchain:
        return None
    base = PurePosixPath(str(toolchain).replace("\\", "/")).name.lower()
    if "riscv32" in base:
        return "riscv32"
    if "riscv64" in base:
        return "riscv64"
    if "x86_64" in base or "x86-64" in base:
        return "x86_64"
    if "aarch64" in base or "arm64" in base:
        return "arm64"
    if "arm32" in base or base.startswith("arm-") or "arm-eabi" in base:
        return "arm32"
    return None


def _infer_preset_backend(cache: Dict[str, Any], toolchain: Optional[str]) -> Optional[str]:
    value = cache.get("BHARAT_SDK_BACKEND")
    if value:
        text = str(value).strip().upper()
        return text if text in SUPPORTED_BACKENDS else text
    if toolchain:
        base = PurePosixPath(str(toolchain).replace("\\", "/")).name.lower()
        if "host" in base or "windows" in base:
            return "HOST"
        return "NATIVE"
    return None


def _merge_preset_fields(base: Dict[str, Any], own: Dict[str, Any]) -> Dict[str, Any]:
    result = dict(base)
    for key, value in own.items():
        if key in ("inherits", "cacheVariables"):
            continue
        result[key] = value
    cache = dict(base.get("cacheVariables", {}))
    own_cache = own.get("cacheVariables")
    if isinstance(own_cache, dict):
        cache.update(own_cache)
    if cache:
        result["cacheVariables"] = cache
    return result


def load_configure_presets(presets_path: Path) -> Dict[str, Dict[str, Any]]:
    """Load and resolve all configure presets with inheritance applied."""
    data = _load_json_object(presets_path, "invalid_presets_file", "CMakePresets.json")
    raw_list = data.get("configurePresets")
    if not isinstance(raw_list, list):
        raise SdkToolError("invalid_presets_file", "configurePresets must be a list")
    raw_map: Dict[str, Dict[str, Any]] = {}
    order: List[str] = []
    for entry in raw_list:
        if not isinstance(entry, dict) or not isinstance(entry.get("name"), str) or not entry["name"].strip():
            raise SdkToolError("invalid_presets_file", "each configure preset needs a string name")
        name = entry["name"]
        if name in raw_map:
            raise SdkToolError("invalid_presets_file", f"duplicate configure preset: {name}")
        raw_map[name] = entry
        order.append(name)

    resolved: Dict[str, Dict[str, Any]] = {}
    resolving: set = set()

    def resolve(name: str) -> Dict[str, Any]:
        if name in resolved:
            return resolved[name]
        if name not in raw_map:
            raise SdkToolError("invalid_presets_file", f"preset inherits missing preset: {name}")
        if name in resolving:
            raise SdkToolError("invalid_presets_file", f"preset inheritance cycle at {name}")
        resolving.add(name)
        raw = raw_map[name]
        inherit = raw.get("inherits", [])
        if isinstance(inherit, str):
            inherit = [inherit]
        if not isinstance(inherit, list):
            raise SdkToolError("invalid_presets_file", f"preset {name} inherits must be a string or list")
        merged: Dict[str, Any] = {}
        for parent in inherit:
            if not isinstance(parent, str):
                raise SdkToolError("invalid_presets_file", f"preset {name} inherits a non-string")
            merged = _merge_preset_fields(merged, resolve(parent))
        merged = _merge_preset_fields(merged, raw)
        merged["name"] = name
        merged["hidden"] = bool(raw.get("hidden", False))
        resolved[name] = merged
        resolving.remove(name)
        return merged

    for name in order:
        resolve(name)
    return resolved


def describe_configure_presets(presets_path: Path) -> List[Dict[str, Any]]:
    resolved = load_configure_presets(presets_path)
    descriptors: List[Dict[str, Any]] = []
    for name in sorted(resolved):
        item = resolved[name]
        cache = item.get("cacheVariables", {}) if isinstance(item.get("cacheVariables"), dict) else {}
        toolchain = item.get("toolchainFile")
        toolchain_posix = to_posix_path(toolchain) if toolchain else None
        if toolchain_posix and toolchain_posix.startswith("${sourceDir}/"):
            toolchain_posix = toolchain_posix[len("${sourceDir}/"):]
        architecture = _infer_preset_architecture(cache, toolchain_posix)
        profile_raw = cache.get("BHARAT_DEVICE_PROFILE")
        profile = canonical_profile(str(profile_raw)) if profile_raw else None
        build_type = canonical_build_type(str(cache.get("CMAKE_BUILD_TYPE"))) if cache.get("CMAKE_BUILD_TYPE") else None
        backend = _infer_preset_backend(cache, toolchain_posix)
        binary_dir = item.get("binaryDir")
        binary_dir_posix = to_posix_path(binary_dir) if binary_dir else None
        if binary_dir_posix and binary_dir_posix.startswith("${sourceDir}/"):
            binary_dir_posix = binary_dir_posix[len("${sourceDir}/"):]
        descriptors.append(
            {
                "name": name,
                "hidden": bool(item.get("hidden", False)),
                "architecture": architecture,
                "device_profile": profile,
                "build_type": build_type,
                "backend": backend,
                "generator": item.get("generator"),
                "toolchain_file": toolchain_posix,
                "binary_dir": binary_dir_posix,
                "cache_variables": {str(k): str(v) for k, v in sorted(cache.items())},
            }
        )
    return descriptors


def _preset_sort_key(descriptor: Dict[str, Any], arch: str, profile: str, build_type: str) -> Tuple[Any, ...]:
    name = descriptor["name"]
    legacy = f"{arch}-qemu-{profile.lower()}-{build_type.lower()}"
    exact = f"{arch}-{profile.lower()}-{build_type.lower()}"
    short = f"{arch}-{profile.lower()}"
    lowered = name.lower()
    return (
        0 if name == legacy else 1,
        0 if name == exact else 1,
        0 if name == short else 1,
        0 if "qemu" in lowered else 1,
        1 if "hmem" in lowered else 0,
        1 if "gui" in lowered else 0,
        1 if "experimental" in lowered else 0,
        lowered,
    )


def resolve_sysroot_plan(
    *,
    arch: Optional[str] = None,
    profile: Optional[str] = None,
    preset: Optional[str] = None,
    build_type: Optional[str] = None,
    backend: Optional[str] = None,
    out_dir: Optional[str] = None,
    repo_root: Optional[Path] = None,
    presets_file: Optional[Path] = None,
    sdk_project: bool = False,
    memory_model: Optional[str] = None,
    toolchain_file: Optional[str] = None,
) -> Dict[str, Any]:
    """Resolve and validate an existing CMake preset into a deterministic plan."""
    root = (repo_root or REPO_ROOT).resolve()
    presets_path = Path(presets_file) if presets_file else root / "CMakePresets.json"
    descriptors = describe_configure_presets(presets_path)
    visible = [d for d in descriptors if not d["hidden"]]

    requested_arch = normalize_architecture(arch) if arch else None
    if arch and not requested_arch:
        raise SdkToolError(
            "unsupported_architecture",
            f"unsupported architecture '{arch}'; supported: {', '.join(SUPPORTED_ARCHITECTURES)}",
        )
    requested_profile = canonical_profile(profile) if profile else None
    requested_type = canonical_build_type(build_type) if build_type else None
    if build_type and not requested_type:
        raise SdkToolError(
            "invalid_build_type",
            f"invalid build type '{build_type}'; supported: {', '.join(sorted(set(BUILD_TYPE_ALIASES.values())))}",
        )
    if not build_type:
        requested_type = "Release"
    requested_backend = str(backend).strip().upper() if backend else None
    if requested_backend and requested_backend not in SUPPORTED_BACKENDS:
        raise SdkToolError("invalid_backend", f"backend must be HOST or NATIVE, got '{backend}'")

    by_name = {d["name"]: d for d in descriptors}

    if preset:
        chosen = by_name.get(preset)
        if chosen is None:
            raise SdkToolError("preset_not_found", f"configure preset not found: {preset}")
        if chosen["hidden"]:
            raise SdkToolError("preset_hidden", f"configure preset is hidden: {preset}")
        if requested_arch and chosen["architecture"] and chosen["architecture"] != requested_arch:
            raise SdkToolError(
                "preset_architecture_mismatch",
                f"preset '{preset}' targets {chosen['architecture']}, not {requested_arch}",
            )
        if requested_profile and chosen["device_profile"] and chosen["device_profile"] != requested_profile:
            raise SdkToolError(
                "preset_profile_mismatch",
                f"preset '{preset}' uses profile {chosen['device_profile']}, not {requested_profile}",
            )
        if requested_type and chosen["build_type"] and chosen["build_type"] != requested_type:
            raise SdkToolError(
                "preset_build_type_mismatch",
                f"preset '{preset}' uses build type {chosen['build_type']}, not {requested_type}",
            )
        if requested_backend and chosen["backend"] and chosen["backend"] != requested_backend:
            raise SdkToolError(
                "backend_preset_mismatch",
                f"preset '{preset}' uses backend {chosen['backend']}, not {requested_backend}",
            )
        resolved_arch = requested_arch or chosen["architecture"]
        if not resolved_arch:
            raise SdkToolError("preset_architecture_unknown", f"preset '{preset}' does not declare an architecture")
        resolved_profile = requested_profile or chosen["device_profile"]
        if not resolved_profile:
            raise SdkToolError("preset_profile_unknown", f"preset '{preset}' does not declare a device profile")
        resolved_type = requested_type or chosen["build_type"]
        if not resolved_type:
            raise SdkToolError("preset_build_type_unknown", f"preset '{preset}' does not declare a build type")
        resolved_backend = requested_backend or chosen["backend"]
        if resolved_backend not in SUPPORTED_BACKENDS:
            raise SdkToolError("invalid_backend", f"preset '{preset}' declares invalid backend: {resolved_backend}")
    else:
        if not requested_arch:
            raise SdkToolError("missing_architecture", "architecture is required when --preset is not given")
        if not requested_profile:
            raise SdkToolError("missing_profile", "device profile is required when --preset is not given")
        known_profiles = sorted({d["device_profile"] for d in visible if d["device_profile"]})
        if requested_profile not in known_profiles:
            raise SdkToolError(
                "invalid_profile",
                f"unsupported device profile '{profile}'; presets support: {', '.join(known_profiles)}",
            )
        candidates = [
            d for d in visible
            if d["architecture"] == requested_arch
            and d["device_profile"] == requested_profile
            and d["build_type"] == requested_type
        ]
        if requested_backend:
            matching_backend = [d for d in candidates if d["backend"] == requested_backend]
            if not matching_backend and candidates:
                raise SdkToolError(
                    "backend_preset_mismatch",
                    f"no preset supports {requested_arch}/{requested_profile}/{requested_type} with backend {requested_backend}",
                )
            candidates = matching_backend
        if not candidates:
            raise SdkToolError(
                "preset_not_found",
                f"no configure preset supports architecture={requested_arch}, profile={requested_profile}, build_type={requested_type}",
            )
        candidates.sort(key=lambda d: _preset_sort_key(d, requested_arch, requested_profile, requested_type))
        chosen = candidates[0]
        resolved_arch = requested_arch
        resolved_profile = requested_profile
        resolved_type = requested_type
        resolved_backend = requested_backend or chosen["backend"]
        if resolved_backend not in SUPPORTED_BACKENDS:
            raise SdkToolError("invalid_backend", f"resolved preset declares invalid backend: {resolved_backend}")

    out_path = validate_output_directory(out_dir, root)
    requested_memory_model = memory_model.strip().upper() if memory_model else None
    if requested_memory_model and requested_memory_model not in ("MMU_FULL", "MMU_LITE", "MPU_ONLY"):
        raise SdkToolError(
            "invalid_memory_model",
            f"memory_model must be MMU_FULL, MMU_LITE or MPU_ONLY, got '{memory_model}'",
        )
    if requested_memory_model is None:
        if resolved_arch in ("arm32", "riscv32"):
            requested_memory_model = "MPU_ONLY" if resolved_profile in ("RTOS", "DRONE", "ROBOT") else "MMU_LITE"
        else:
            requested_memory_model = "MMU_FULL"
    if resolved_arch in ("arm32", "riscv32") and requested_memory_model == "MMU_FULL":
        raise SdkToolError("invalid_memory_model", f"architecture {resolved_arch} does not support MMU_FULL")

    selected_toolchain = chosen.get("toolchain_file")
    if toolchain_file and str(toolchain_file).strip():
        selected_toolchain = to_posix_path(str(toolchain_file).strip())
    build_dir = root / "build" / f"sdk-sysroot-{resolved_arch}-{resolved_profile.lower()}-{resolved_type.lower()}"
    build_dir_display = display_path(build_dir, root)
    out_display = display_path(out_path, root)
    if sdk_project:
        configure_cmd = [
            "cmake",
            "-S",
            "interface/sdk",
            "-B",
            build_dir_display,
            f"-DCMAKE_INSTALL_PREFIX={out_display}",
            f"-DBHARAT_SDK_BACKEND={resolved_backend}",
            f"-DBHARAT_SDK_ARCH={resolved_arch}",
            f"-DBHARAT_SDK_PROFILE={resolved_profile}",
            f"-DBHARAT_SDK_MEMORY_MODEL={requested_memory_model}",
            "-DBHARAT_SDK_BUILD_TESTS=OFF",
            "-DBHARAT_SDK_BUILD_EXAMPLES=OFF",
        ]
        if selected_toolchain:
            toolchain_arg = selected_toolchain
            if "${sourceDir}/" in toolchain_arg:
                toolchain_arg = toolchain_arg.replace("${sourceDir}/", "")
            if not toolchain_arg.startswith("/") and not re.match(r"^[A-Za-z]:", toolchain_arg):
                # CMake resolves CMAKE_TOOLCHAIN_FILE relative to interface/sdk.
                if toolchain_arg.startswith("./"):
                    toolchain_arg = toolchain_arg[2:]
                toolchain_arg = f"../../{toolchain_arg}"
            configure_cmd.append(f"-DCMAKE_TOOLCHAIN_FILE={toolchain_arg}")
    else:
        configure_cmd = [
            "cmake",
            "--preset",
            chosen["name"],
            "-S",
            ".",
            "-B",
            build_dir_display,
            f"-DCMAKE_INSTALL_PREFIX={out_display}",
            f"-DBHARAT_SDK_BACKEND={resolved_backend}",
        ]
    build_cmd = ["cmake", "--build", build_dir_display]
    install_cmd = ["cmake", "--install", build_dir_display]
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "tools/sdk/build_sysroot.py",
        "mode": "dry-run",
        "status": "PLANNED",
        "executed": False,
        "build_status": "NOT_RUN",
        "install_status": "NOT_RUN",
        "manifest_written": False,
        "architecture": resolved_arch,
        "profile": resolved_profile,
        "build_type": resolved_type,
        "backend": resolved_backend,
        "memory_model": requested_memory_model,
        "personality": "NATIVE" if resolved_backend == "NATIVE" else "HOST",
        "build_system": "interface/sdk" if sdk_project else "root-preset",
        "preset": {
            "name": chosen["name"],
            "generator": chosen["generator"],
            "toolchain_file": selected_toolchain,
            "binary_dir": chosen["binary_dir"],
            "cache_variables": chosen["cache_variables"],
        },
        "source_dir": ".",
        "build_dir": build_dir_display,
        "output_dir": out_display,
        "manifest_path": display_path(out_path / "manifest.json", root),
        "commands": {
            "configure": configure_cmd,
            "build": build_cmd,
            "install": install_cmd,
        },
        "notes": [
            "No compilation, installation or filesystem writes were performed.",
            "A planned preset build is not a built or installed sysroot.",
        ],
    }


def read_sdk_version(repo_root: Path) -> Optional[str]:
    cmake = repo_root / "interface" / "sdk" / "CMakeLists.txt"
    if not cmake.is_file():
        return None
    match = re.search(r"project\s*\(\s*BharatSDK\s+VERSION\s+([0-9][0-9A-Za-z._-]*)", cmake.read_text(encoding="utf-8", errors="replace"))
    return match.group(1) if match else None


def read_sdk_abi_version(repo_root: Path) -> Optional[str]:
    header = repo_root / "interface" / "sdk" / "include" / "bharat" / "types.h"
    if not header.is_file():
        return None
    match = re.search(r"#\s*define\s+BH_SDK_ABI_VERSION\s+([0-9]+)u?", header.read_text(encoding="utf-8", errors="replace"))
    return match.group(1) if match else None


def read_source_revision(repo_root: Path) -> Optional[str]:
    if not (repo_root / ".git").exists():
        return None
    try:
        proc = subprocess.run(
            ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
            capture_output=True,
            text=True,
            check=False,
            timeout=5,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    text = (proc.stdout or "").strip()
    if proc.returncode == 0 and re.fullmatch(r"[0-9a-fA-F]{40,64}", text):
        return text
    return None


def _artifact_entry(root: Path, path: Path) -> Dict[str, Any]:
    rel = normalize_manifest_relpath(path.relative_to(root).as_posix())
    data = path.read_bytes()
    return {"path": rel, "size": len(data), "sha256": _sha256_bytes(data)}


def _scan_installed_artifacts(root: Path) -> Tuple[List[Dict[str, Any]], List[Dict[str, Any]]]:
    headers: List[Dict[str, Any]] = []
    libraries: List[Dict[str, Any]] = []
    include_dir = root / "include"
    if include_dir.is_dir():
        for path in sorted(include_dir.rglob("*.h")):
            if path.is_file() and not path.is_symlink():
                headers.append(_artifact_entry(root, path))
    lib_roots = [root / "lib", root / "lib64"]
    for lib_root in lib_roots:
        if lib_root.is_dir():
            for path in sorted(lib_root.rglob("*.a")):
                if path.is_file() and not path.is_symlink():
                    libraries.append(_artifact_entry(root, path))
    # De-duplicate and sort deterministically.
    unique_headers = {entry["path"]: entry for entry in headers}
    unique_libraries = {entry["path"]: entry for entry in libraries}
    return ([unique_headers[k] for k in sorted(unique_headers)], [unique_libraries[k] for k in sorted(unique_libraries)])


def write_sysroot_manifest(out_dir: Path, plan: Dict[str, Any], repo_root: Optional[Path] = None) -> Dict[str, Any]:
    """Write a manifest from observed files. Never invents provenance values."""
    root = (repo_root or REPO_ROOT).resolve()
    headers, libraries = _scan_installed_artifacts(out_dir)
    sdk_version = read_sdk_version(root)
    abi_version = read_sdk_abi_version(root)
    revision = read_source_revision(root)
    manifest = {
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "sdk_version": sdk_version,
        "architecture": plan["architecture"],
        "profile": plan["profile"],
        "build_type": plan["build_type"],
        "backend": plan["backend"],
        "memory_model": plan.get("memory_model"),
        "personality": plan.get("personality", "NATIVE" if plan.get("backend") == "NATIVE" else "HOST"),
        "source_preset": plan["preset"]["name"],
        "preset": plan["preset"]["name"],
        "source_revision": revision,
        "source_revision_status": "RECORDED" if revision else "UNAVAILABLE",
        "build_configuration": {
            "generator": plan["preset"].get("generator"),
            "toolchain_file": plan["preset"].get("toolchain_file"),
            "cache_variables": plan["preset"].get("cache_variables", {}),
        },
        "public_headers": headers,
        "libraries": libraries,
        "abi_provenance": (
            {"sdk_abi_version": abi_version, "source": "interface/sdk/include/bharat/types.h"}
            if abi_version
            else None
        ),
        "generated_by": "tools/sdk/build_sysroot.py",
    }
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest_path = out_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return manifest


# ---------------------------------------------------------------------------
# Archive / ELF identity
# ---------------------------------------------------------------------------

def inspect_elf_identity_bytes(data: bytes) -> Dict[str, Any]:
    """Inspect one ELF object header using the existing ELF parser constants."""
    if len(data) < 52 or not data.startswith(b"\x7fELF"):
        return {"valid": False, "architecture": None, "error": "not an ELF object"}
    ei_class = data[4]
    ei_data = data[5]
    if ei_class not in (_elf_footprint.ELFCLASS32, _elf_footprint.ELFCLASS64):
        return {"valid": False, "architecture": None, "error": f"invalid ELF class {ei_class}"}
    if ei_data not in (_elf_footprint.ELFDATA2LSB, _elf_footprint.ELFDATA2MSB):
        return {"valid": False, "architecture": None, "error": f"invalid ELF data encoding {ei_data}"}
    endian = "<" if ei_data == _elf_footprint.ELFDATA2LSB else ">"
    if ei_class == _elf_footprint.ELFCLASS32:
        if len(data) < 52:
            return {"valid": False, "architecture": None, "error": "truncated ELF32 header"}
        fields = struct.unpack_from(endian + "HHIIIIIHHHHHH", data, 16)
    else:
        if len(data) < 64:
            return {"valid": False, "architecture": None, "error": "truncated ELF64 header"}
        fields = struct.unpack_from(endian + "HHIQQQIHHHHHH", data, 16)
    e_machine = fields[1]
    arch = _elf_footprint.ARCHITECTURE_BY_CLASS_MACHINE.get((ei_class, e_machine))
    if arch is None:
        return {"valid": False, "architecture": None, "error": f"unsupported ELF class/machine {ei_class}/{e_machine}"}
    return {"valid": True, "architecture": arch, "error": None}


def _archive_member_payloads(data: bytes) -> List[Tuple[str, bytes]]:
    members: List[Tuple[str, bytes]] = []
    pos = len(_archive_footprint.AR_MAGIC)
    longnames = b""
    while pos + 60 <= len(data):
        header = data[pos:pos + 60]
        if header[58:60] != b"`\n":
            raise SdkToolError("invalid_archive", f"corrupt ar member header at offset {pos}")
        raw_name = header[0:16].decode("ascii", errors="replace").rstrip(" ")
        size_text = header[48:58].decode("ascii", errors="replace").strip()
        try:
            member_size = int(size_text)
        except ValueError as exc:
            raise SdkToolError("invalid_archive", f"invalid ar member size at offset {pos}") from exc
        body_start = pos + 60
        body_end = body_start + member_size
        if body_end > len(data):
            raise SdkToolError("invalid_archive", "truncated ar member body")
        body = data[body_start:body_end]
        if raw_name == "//":
            longnames = body
        elif raw_name not in ("/", "/SYM64/"):
            if raw_name.startswith("/") and raw_name[1:].isdigit() and longnames:
                off = int(raw_name[1:])
                end = longnames.find(b"/\n", off)
                if end == -1:
                    end = longnames.find(b"\n", off)
                if end == -1:
                    end = len(longnames)
                name = longnames[off:end].decode("ascii", errors="replace").rstrip("/")
            else:
                name = raw_name.rstrip("/")
            members.append((name, body))
        pos = body_end + (member_size % 2)
    return members


def inspect_archive_identity(path: Path) -> Dict[str, Any]:
    """Validate an ar archive and inspect ELF member architecture independently."""
    result: Dict[str, Any] = {
        "path": to_posix_path(path),
        "valid": False,
        "architecture": None,
        "architectures": [],
        "member_count": 0,
        "elf_member_count": 0,
        "errors": [],
    }
    try:
        _archive_footprint.analyze_archive(path)
    except _archive_footprint.ArchiveFootprintError as exc:
        result["errors"].append(str(exc))
        return result
    except OSError as exc:
        result["errors"].append(f"cannot read archive: {exc}")
        return result
    data = path.read_bytes()
    try:
        members = _archive_member_payloads(data)
    except SdkToolError as exc:
        result["errors"].append(exc.message)
        return result
    architectures: set = set()
    for name, body in members:
        if not body.startswith(_elf_footprint.ELF_MAGIC):
            if name.startswith("__.SYMDEF"):
                continue
            result["errors"].append(f"archive member '{name}' is not an ELF object")
            continue
        identity = inspect_elf_identity_bytes(body)
        result["elf_member_count"] += 1
        if not identity["valid"]:
            result["errors"].append(f"archive member '{name}': {identity['error']}")
            continue
        architectures.add(identity["architecture"])
    result["member_count"] = len(members)
    result["architectures"] = sorted(a for a in architectures if a)
    if result["elf_member_count"] == 0:
        result["errors"].append("archive contains no ELF object members")
    if len(architectures) > 1:
        result["errors"].append(f"archive mixes ELF architectures: {', '.join(sorted(architectures))}")
    elif len(architectures) == 1:
        result["architecture"] = next(iter(architectures))
    result["valid"] = not result["errors"]
    return result


# ---------------------------------------------------------------------------
# Artifact / sysroot validation
# ---------------------------------------------------------------------------

def _finding(severity: str, code: str, message: str, **extra: Any) -> Dict[str, Any]:
    item = {"severity": severity, "code": code, "message": message}
    item.update({k: v for k, v in extra.items() if v is not None})
    return item


def _status_from_findings(findings: Sequence[Dict[str, Any]]) -> str:
    if any(f["severity"] == "ERROR" for f in findings):
        return "INVALID"
    if any(f["severity"] == "UNSUPPORTED" for f in findings):
        return "UNRESOLVED"
    return "VALID"


def validate_artifact_set(
    sdk_dir: Path,
    *,
    expected_arch: Optional[str] = None,
    expected_backend: Optional[str] = None,
    expected_version: Optional[str] = None,
    expected_profile: Optional[str] = None,
    expected_memory_model: Optional[str] = None,
    expected_build_type: Optional[str] = None,
    expected_preset: Optional[str] = None,
    required_libraries: Sequence[str] = ALL_LIBRARIES,
    manifest_path: Optional[Path] = None,
    repo_root: Optional[Path] = None,
    allow_missing_manifest: bool = False,
    require_provenance: bool = False,
) -> Dict[str, Any]:
    sdk_dir = Path(sdk_dir)
    root = (repo_root or REPO_ROOT).resolve()
    findings: List[Dict[str, Any]] = []
    manifest_info: Dict[str, Any] = {"present": False, "path": None, "schema_version": None}
    artifacts: List[Dict[str, Any]] = []
    manifest: Optional[Dict[str, Any]] = None

    if not sdk_dir.exists() or not sdk_dir.is_dir():
        findings.append(_finding("ERROR", "sdk_dir_missing", f"SDK directory not found: {sdk_dir}", path=to_posix_path(sdk_dir)))
        return _artifact_report(findings, manifest_info, artifacts, expected_arch, expected_backend)

    manifest_file = Path(manifest_path) if manifest_path else sdk_dir / "manifest.json"
    manifest_info["path"] = to_posix_path(manifest_file)
    if manifest_file.is_file():
        manifest_info["present"] = True
        try:
            data = json.loads(manifest_file.read_text(encoding="utf-8"))
            if not isinstance(data, dict):
                raise ValueError("manifest root must be a JSON object")
            manifest = data
        except (OSError, ValueError) as exc:
            findings.append(_finding("ERROR", "manifest_malformed", f"cannot parse manifest: {exc}", path=to_posix_path(manifest_file)))
    else:
        if expected_backend == "NATIVE":
            findings.append(_finding(
                "ERROR", "missing_manifest",
                "NATIVE SDK libraries need manifest provenance; do not guess backend or architecture",
                path=to_posix_path(manifest_file),
            ))
        elif require_provenance:
            findings.append(_finding(
                "ERROR", "missing_manifest",
                "manifest provenance is required for this check",
                path=to_posix_path(manifest_file),
            ))
        elif allow_missing_manifest:
            findings.append(_finding(
                "UNSUPPORTED", "manifest_missing",
                "manifest provenance is absent; derived architecture checks are limited",
                path=to_posix_path(manifest_file),
            ))
        else:
            findings.append(_finding(
                "UNSUPPORTED", "manifest_missing",
                "manifest provenance is absent; backend/profile/preset cannot be verified",
                path=to_posix_path(manifest_file),
            ))

    manifest_arch: Optional[str] = None
    manifest_backend: Optional[str] = None
    manifest_libraries: Dict[str, Dict[str, Any]] = {}
    manifest_headers: Dict[str, Dict[str, Any]] = {}

    if manifest is not None:
        schema = manifest.get("schema_version")
        manifest_info["schema_version"] = schema
        if schema not in (None, 1, MANIFEST_SCHEMA_VERSION):
            findings.append(_finding("ERROR", "manifest_schema_unsupported", f"unsupported manifest schema_version: {schema!r}"))
        elif schema is None:
            findings.append(_finding("UNSUPPORTED", "manifest_legacy", "manifest has no schema_version; treating it as legacy v1"))
        if schema == 1:
            findings.append(_finding("UNSUPPORTED", "manifest_legacy", "manifest schema_version 1 lacks artifact integrity fields"))

        raw_arch = manifest.get("architecture")
        manifest_arch = normalize_architecture(raw_arch) if isinstance(raw_arch, str) else None
        if not manifest_arch:
            findings.append(_finding("ERROR", "manifest_architecture_invalid", f"manifest architecture is missing or unsupported: {raw_arch!r}"))
        raw_backend = manifest.get("backend")
        if raw_backend is None:
            findings.append(_finding("UNSUPPORTED", "manifest_backend_unavailable", "manifest does not record HOST/NATIVE backend"))
        elif isinstance(raw_backend, str) and raw_backend.strip().upper() in SUPPORTED_BACKENDS:
            manifest_backend = raw_backend.strip().upper()
        else:
            findings.append(_finding("ERROR", "manifest_backend_invalid", f"manifest backend must be HOST or NATIVE, got {raw_backend!r}"))

        for field in ("profile", "build_type", "source_preset", "sdk_version", "source_revision", "build_configuration"):
            if manifest.get(field) is None:
                findings.append(_finding("UNSUPPORTED", "manifest_field_missing", f"manifest field '{field}' is absent", field=field))

        sdk_version = manifest.get("sdk_version")
        if sdk_version is not None and not isinstance(sdk_version, str):
            findings.append(_finding("ERROR", "manifest_field_malformed", "manifest sdk_version must be a string or null"))
        version_expected = expected_version or read_sdk_version(root)
        if isinstance(sdk_version, str) and sdk_version:
            if version_expected and sdk_version != version_expected:
                findings.append(_finding(
                    "ERROR", "sdk_version_mismatch",
                    f"manifest sdk_version {sdk_version!r} does not match expected {version_expected!r}",
                ))
        elif expected_version:
            findings.append(_finding("UNSUPPORTED", "sdk_version_unavailable", "manifest has no sdk_version to compare"))

        manifest_profile = canonical_profile(str(manifest.get("profile"))) if manifest.get("profile") else None
        if expected_profile:
            want = canonical_profile(expected_profile)
            if manifest_profile and manifest_profile != want:
                findings.append(_finding("ERROR", "profile_mismatch", f"manifest profile {manifest_profile} != expected {want}"))
        manifest_memory_model = str(manifest.get("memory_model")).strip().upper() if manifest.get("memory_model") else None
        if expected_memory_model and manifest_memory_model and manifest_memory_model != str(expected_memory_model).strip().upper():
            findings.append(_finding(
                "ERROR", "memory_model_mismatch",
                f"manifest memory_model {manifest_memory_model} != expected {str(expected_memory_model).upper()}",
            ))
        manifest_type = canonical_build_type(str(manifest.get("build_type"))) if manifest.get("build_type") else None
        if expected_build_type:
            want = canonical_build_type(expected_build_type)
            if manifest_type and manifest_type != want:
                findings.append(_finding("ERROR", "build_type_mismatch", f"manifest build_type {manifest_type} != expected {want}"))
        manifest_preset = manifest.get("source_preset") or manifest.get("preset")
        if expected_preset and isinstance(manifest_preset, str) and manifest_preset != expected_preset:
            findings.append(_finding("ERROR", "preset_mismatch", f"manifest preset {manifest_preset!r} != expected {expected_preset!r}"))

        if isinstance(manifest_preset, str) and manifest_preset:
            presets_path = root / "CMakePresets.json"
            if presets_path.is_file():
                try:
                    descriptors = {d["name"]: d for d in describe_configure_presets(presets_path)}
                    if manifest_preset not in descriptors or descriptors[manifest_preset]["hidden"]:
                        findings.append(_finding("ERROR", "manifest_preset_unknown", f"manifest preset is not an existing visible configure preset: {manifest_preset}"))
                    else:
                        desc = descriptors[manifest_preset]
                        if manifest_arch and desc["architecture"] and desc["architecture"] != manifest_arch:
                            findings.append(_finding("ERROR", "manifest_preset_inconsistency", f"manifest architecture {manifest_arch} disagrees with preset {manifest_preset} ({desc['architecture']})"))
                        if manifest_profile and desc["device_profile"] and desc["device_profile"] != manifest_profile:
                            findings.append(_finding("ERROR", "manifest_preset_inconsistency", f"manifest profile {manifest_profile} disagrees with preset {manifest_preset} ({desc['device_profile']})"))
                        if manifest_type and desc["build_type"] and desc["build_type"] != manifest_type:
                            findings.append(_finding("ERROR", "manifest_preset_inconsistency", f"manifest build_type {manifest_type} disagrees with preset {manifest_preset} ({desc['build_type']})"))
                except SdkToolError as exc:
                    findings.append(_finding("UNSUPPORTED", "manifest_preset_unverifiable", f"cannot verify preset consistency: {exc.message}"))
            else:
                findings.append(_finding("UNSUPPORTED", "manifest_preset_unverifiable", "CMakePresets.json is absent; preset identity cannot be checked"))

        revision = manifest.get("source_revision")
        if revision is None:
            findings.append(_finding("UNSUPPORTED", "source_revision_unavailable", "source revision was not recorded; build provenance is incomplete"))
        elif isinstance(revision, str):
            current = read_source_revision(root)
            if current and revision != current:
                findings.append(_finding("WARNING", "source_revision_differs", f"manifest source_revision {revision} differs from repository HEAD {current}"))
        else:
            findings.append(_finding("ERROR", "manifest_field_malformed", "manifest source_revision must be a string or null"))

        abi = manifest.get("abi_provenance")
        if abi is None:
            findings.append(_finding("UNSUPPORTED", "abi_provenance_unavailable", "ABI provenance is not recorded in the manifest"))
        elif not isinstance(abi, dict):
            findings.append(_finding("ERROR", "abi_provenance_malformed", "manifest abi_provenance must be an object or null"))
        else:
            abi_version = abi.get("sdk_abi_version")
            current_abi = read_sdk_abi_version(root)
            if abi_version is None:
                findings.append(_finding("UNSUPPORTED", "abi_provenance_unavailable", "abi_provenance has no sdk_abi_version"))
            elif not isinstance(abi_version, (str, int)):
                findings.append(_finding("ERROR", "abi_provenance_malformed", "sdk_abi_version must be a string or integer"))
            elif current_abi and str(abi_version) != str(current_abi):
                findings.append(_finding("ERROR", "abi_version_mismatch", f"manifest sdk_abi_version {abi_version!r} != source {current_abi!r}"))

        def parse_entries(field: str, bucket: Dict[str, Dict[str, Any]]) -> None:
            raw_entries = manifest.get(field)
            if raw_entries is None:
                if schema != 1:
                    findings.append(_finding("UNSUPPORTED", "manifest_field_missing", f"manifest field '{field}' is absent", field=field))
                return
            if not isinstance(raw_entries, list):
                findings.append(_finding("ERROR", "manifest_field_malformed", f"manifest {field} must be a list"))
                return
            for index, entry in enumerate(raw_entries):
                if not isinstance(entry, dict):
                    findings.append(_finding("ERROR", "manifest_artifact_entry_malformed", f"{field}[{index}] is not an object"))
                    continue
                try:
                    rel = normalize_manifest_relpath(entry.get("path"), f"{field}[{index}].path")
                except SdkToolError as exc:
                    findings.append(_finding("ERROR", exc.code, exc.message))
                    continue
                sha = entry.get("sha256")
                size = entry.get("size")
                if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha):
                    findings.append(_finding("ERROR", "manifest_artifact_entry_malformed", f"{field}[{index}].sha256 is not a 64-character hex digest", path=rel))
                    continue
                if isinstance(size, bool) or not isinstance(size, int) or size < 0:
                    findings.append(_finding("ERROR", "manifest_artifact_entry_malformed", f"{field}[{index}].size must be a non-negative integer", path=rel))
                    continue
                if rel in bucket:
                    findings.append(_finding("ERROR", "manifest_duplicate_artifact", f"duplicate manifest entry for {rel}", path=rel))
                    continue
                bucket[rel] = {"path": rel, "sha256": sha.lower(), "size": size}
        parse_entries("libraries", manifest_libraries)
        parse_entries("public_headers", manifest_headers)

        if expected_backend and manifest_backend and manifest_backend != expected_backend:
            findings.append(_finding("ERROR", "backend_mismatch", f"manifest backend {manifest_backend} != expected {expected_backend}"))
        if expected_backend == "NATIVE" and manifest_backend is None and manifest is not None:
            findings.append(_finding("ERROR", "missing_provenance", "NATIVE check requires recorded manifest backend"))
        if expected_arch and manifest_arch and manifest_arch != expected_arch:
            findings.append(_finding("ERROR", "architecture_mismatch", f"manifest architecture {manifest_arch} != expected {expected_arch}"))

    effective_arch = expected_arch or manifest_arch
    expected_backend_value = expected_backend
    if effective_arch and not normalize_architecture(effective_arch):
        findings.append(_finding("ERROR", "unsupported_architecture", f"unsupported expected architecture: {effective_arch}"))
        effective_arch = None

    # Check recorded artifacts.
    recorded_paths = set()
    for bucket_name, bucket in (("libraries", manifest_libraries), ("public_headers", manifest_headers)):
        for rel, entry in sorted(bucket.items()):
            recorded_paths.add(rel)
            path = sdk_dir.joinpath(*rel.split("/"))
            if not path.is_file():
                findings.append(_finding("ERROR", "missing_recorded_artifact", f"recorded {bucket_name} file is missing: {rel}", path=rel))
                artifacts.append({"path": rel, "kind": bucket_name[:-1], "recorded": True, "present": False, "status": "MISSING"})
                continue
            data = path.read_bytes()
            actual_size = len(data)
            actual_sha = _sha256_bytes(data)
            item: Dict[str, Any] = {
                "path": rel,
                "kind": "library" if bucket_name == "libraries" else "header",
                "recorded": True,
                "present": True,
                "recorded_size": entry["size"],
                "actual_size": actual_size,
                "recorded_sha256": entry["sha256"],
                "actual_sha256": actual_sha,
            }
            if actual_size != entry["size"]:
                findings.append(_finding("ERROR", "stale_artifact_size", f"{rel} size {actual_size} != recorded {entry['size']}", path=rel))
                item["status"] = "STALE"
            if actual_sha != entry["sha256"]:
                findings.append(_finding("ERROR", "stale_artifact_sha256", f"{rel} SHA-256 differs from manifest", path=rel))
                item["status"] = "STALE"
            if "status" not in item:
                item["status"] = "OK"
            if bucket_name == "libraries":
                identity = inspect_archive_identity(path)
                item["architecture"] = identity["architecture"]
                if not identity["valid"] or item["status"] == "STALE":
                    # Stale was already recorded; invalid archive is a separate finding.
                    if not identity["valid"]:
                        for error in identity["errors"]:
                            findings.append(_finding("ERROR", "invalid_archive", f"{rel}: {error}", path=rel))
                        item["status"] = "INVALID"
                if identity["architecture"]:
                    if effective_arch and identity["architecture"] != effective_arch:
                        findings.append(_finding(
                            "ERROR", "architecture_mismatch",
                            f"{rel} contains {identity['architecture']} ELF members, expected {effective_arch}",
                            path=rel, actual=identity["architecture"], expected=effective_arch,
                        ))
                        item["status"] = "WRONG_ARCH"
                    if manifest_arch and identity["architecture"] != manifest_arch:
                        findings.append(_finding(
                            "ERROR", "archive_architecture_mismatch",
                            f"{rel} contains {identity['architecture']} ELF members, manifest records {manifest_arch}",
                            path=rel,
                        ))
            artifacts.append(item)

    # Required libraries must exist as files; locate by recorded paths or conventional names.
    actual_archives: Dict[str, Path] = {}
    for candidate_root in (sdk_dir, sdk_dir / "lib", sdk_dir / "lib64", sdk_dir / "lib" / "bharat"):
        if candidate_root.is_dir():
            for path in sorted(candidate_root.glob("*.a")):
                if path.is_file():
                    actual_archives.setdefault(path.name, path)
    for path in sorted(sdk_dir.rglob("*.a")):
        if path.is_file():
            actual_archives.setdefault(path.name, path)
    for lib in required_libraries:
        filename = f"libbharat_{lib}.a"
        if filename not in actual_archives:
            # Check recorded entries as well, in case of unusual install layout.
            recorded = any(PurePosixPath(rel).name == filename for rel in manifest_libraries)
            if not recorded:
                findings.append(_finding("ERROR", "missing_required_library", f"required SDK library is missing: {filename}"))
    for filename, path in sorted(actual_archives.items()):
        rel = normalize_manifest_relpath(path.relative_to(sdk_dir).as_posix())
        if rel not in recorded_paths and not manifest_libraries:
            # No manifest library records: inspect actual archive directly.
            identity = inspect_archive_identity(path)
            artifacts.append({
                "path": rel,
                "kind": "library",
                "recorded": False,
                "present": True,
                "actual_size": path.stat().st_size,
                "actual_sha256": sha256_file(path),
                "architecture": identity["architecture"],
                "status": "OK" if identity["valid"] else "INVALID",
            })
            if not identity["valid"]:
                for error in identity["errors"]:
                    findings.append(_finding("ERROR", "invalid_archive", f"{rel}: {error}", path=rel))
            if effective_arch and identity["architecture"] and identity["architecture"] != effective_arch:
                findings.append(_finding("ERROR", "architecture_mismatch", f"{rel} contains {identity['architecture']} ELF members, expected {effective_arch}", path=rel))
        elif rel not in recorded_paths and manifest_libraries:
            identity = inspect_archive_identity(path)
            if effective_arch and identity["architecture"] and identity["architecture"] != effective_arch:
                findings.append(_finding("ERROR", "mixed_architecture_artifact", f"unlisted library {rel} contains {identity['architecture']} ELF members, expected {effective_arch}", path=rel))
            elif not identity["valid"]:
                findings.append(_finding("ERROR", "invalid_archive", f"unlisted library {rel} is invalid: {'; '.join(identity['errors'])}", path=rel))
            else:
                findings.append(_finding("WARNING", "unlisted_library", f"library exists in SDK directory but is not listed in manifest: {rel}", path=rel))

    # Unlisted installed headers (only when a list is present).
    if manifest_headers:
        include_dir = sdk_dir / "include"
        if include_dir.is_dir():
            for path in sorted(include_dir.rglob("*.h")):
                rel = normalize_manifest_relpath(path.relative_to(sdk_dir).as_posix())
                if rel not in recorded_paths:
                    findings.append(_finding("WARNING", "unlisted_header", f"header exists in SDK directory but is not listed in manifest: {rel}", path=rel))

    # If no manifest library list was supplied, still inspect all archives for provenance.
    if manifest is None or not manifest.get("libraries"):
        for filename, path in sorted(actual_archives.items()):
            rel = normalize_manifest_relpath(path.relative_to(sdk_dir).as_posix())
            if not any(a.get("path") == rel for a in artifacts):
                identity = inspect_archive_identity(path)
                artifacts.append({
                    "path": rel,
                    "kind": "library",
                    "recorded": False,
                    "present": True,
                    "actual_size": path.stat().st_size,
                    "actual_sha256": sha256_file(path),
                    "architecture": identity["architecture"],
                    "status": "OK" if identity["valid"] else "INVALID",
                })
                if not identity["valid"]:
                    for error in identity["errors"]:
                        findings.append(_finding("ERROR", "invalid_archive", f"{rel}: {error}", path=rel))
                if effective_arch and identity["architecture"] and identity["architecture"] != effective_arch:
                    findings.append(_finding("ERROR", "architecture_mismatch", f"{rel} contains {identity['architecture']} ELF members, expected {effective_arch}", path=rel))
    return _artifact_report(findings, manifest_info, artifacts, effective_arch, expected_backend_value, manifest_backend)


def _artifact_report(
    findings: List[Dict[str, Any]],
    manifest_info: Dict[str, Any],
    artifacts: List[Dict[str, Any]],
    expected_arch: Optional[str],
    expected_backend: Optional[str],
    manifest_backend: Optional[str] = None,
) -> Dict[str, Any]:
    dedup: Dict[Tuple[str, str, str], Dict[str, Any]] = {}
    for finding in findings:
        key = (finding["severity"], finding["code"], finding["message"])
        dedup.setdefault(key, finding)
    ordered = sorted(dedup.values(), key=lambda f: ({"ERROR": 0, "UNSUPPORTED": 1, "WARNING": 2}.get(f["severity"], 9), f["code"], f["message"]))
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "tools/sdk/check_sdk.py",
        "status": _status_from_findings(ordered),
        "expected": {"architecture": expected_arch, "backend": expected_backend, "manifest_backend": manifest_backend},
        "manifest": manifest_info,
        "summary": {
            "errors": sum(1 for f in ordered if f["severity"] == "ERROR"),
            "unsupported": sum(1 for f in ordered if f["severity"] == "UNSUPPORTED"),
            "warnings": sum(1 for f in ordered if f["severity"] == "WARNING"),
        },
        "findings": ordered,
        "artifacts": sorted(artifacts, key=lambda a: (a["kind"], a["path"])),
    }


# ---------------------------------------------------------------------------
# Public header boundary audit
# ---------------------------------------------------------------------------

INCLUDE_RE = re.compile(r"^\s*#\s*include\s*[<\"]([^>\"]+)[>\"]", re.MULTILINE)


def _installed_header_map(repo_root: Path) -> Dict[str, str]:
    """Map installed relative header paths to source paths from install rules."""
    cmake_path = repo_root / "interface" / "sdk" / "CMakeLists.txt"
    mapping: Dict[str, str] = {}
    if not cmake_path.is_file():
        return mapping
    text = cmake_path.read_text(encoding="utf-8", errors="replace")
    sdk_include = repo_root / "interface" / "sdk" / "include"
    for match in re.finditer(r"install\s*\(\s*DIRECTORY\s+([^\s]+)\s+DESTINATION\s+([^\s)]+)", text):
        source, destination = match.group(1), match.group(2)
        if destination.endswith("CMAKE_INSTALL_INCLUDEDIR}"):
            source_dir = (repo_root / "interface" / "sdk" / source).resolve()
            if source_dir.is_dir():
                for path in sorted(source_dir.rglob("*.h")):
                    rel = path.relative_to(source_dir).as_posix()
                    mapping[rel] = path.relative_to(repo_root).as_posix()
    for match in re.finditer(r"install\s*\(\s*FILES\s+([^)]*?)\s+DESTINATION\s+([^\s)]+)", text, re.S):
        sources = match.group(1).split()
        destination = match.group(2).strip()
        if "CMAKE_INSTALL_INCLUDEDIR}" not in destination:
            continue
        suffix = destination.split("CMAKE_INSTALL_INCLUDEDIR}", 1)[1].strip("/")
        for source in sources:
            source_path = (repo_root / "interface" / "sdk" / source).resolve()
            if source_path.is_file():
                installed_rel = f"{suffix}/{source_path.name}" if suffix else source_path.name
                mapping[installed_rel] = source_path.relative_to(repo_root).as_posix()
    return mapping


def _resolve_include_from_roots(include: str, roots: Sequence[Path]) -> Optional[Path]:
    rel = normalize_manifest_relpath(include, "include")
    for root in roots:
        candidate = root.joinpath(*rel.split("/"))
        if candidate.is_file():
            return candidate
    return None


def _find_in_repo(repo_root: Path, include: str) -> Optional[Path]:
    rel = normalize_manifest_relpath(include, "include")
    # Prefer paths under interface and core; deterministic sorted order.
    for candidate_root in (
        repo_root / "interface" / "include",
        repo_root / "interface" / "uapi",
        repo_root / "interface" / "sdk" / "include",
        repo_root / "interface" / "sdk" / "lib" / "internal",
    ):
        candidate = candidate_root.joinpath(*rel.split("/"))
        if candidate.is_file():
            return candidate
    for path in sorted(repo_root.rglob(PurePosixPath(rel).name)):
        if path.is_file() and "third_party" not in path.parts and ".git" not in path.parts:
            posix = path.relative_to(repo_root).as_posix()
            if posix == rel or posix.endswith("/" + rel):
                return path
    return None


def _classify_include(
    include: str,
    *,
    repo_root: Path,
    build_roots: Sequence[Path],
    installed_map: Dict[str, str],
    sysroot: Optional[Path] = None,
    source_context: bool = True,
) -> Dict[str, Any]:
    """Resolve one include and classify public-boundary problems."""
    if include in SYSTEM_HEADERS:
        return {"kind": "system", "resolved": None, "installed": False}
    if any(ch in include for ch in ("<", ">")) or include.strip() == "":
        return {"kind": "malformed", "resolved": None, "installed": False, "reason": "malformed include directive"}
    raw_include = include.replace("\\", "/")
    raw_parts = [part for part in raw_include.split("/") if part]
    if (raw_include.startswith("/") or WINDOWS_DRIVE_RE.match(raw_include) or ".." in raw_parts
            or raw_include.startswith(("interface/", "delivery/", "build/"))):
        return {"kind": "source_tree_include_path", "resolved": None, "installed": False,
                "reason": f"include {include} leaks a source-tree or absolute path"}
    try:
        normalize_manifest_relpath(include, "include")
    except SdkToolError as exc:
        return {"kind": "malformed", "resolved": None, "installed": False, "reason": exc.message}
    if sysroot is not None:
        inc_root = sysroot / "include"
        resolved = _resolve_include_from_roots(include, [inc_root])
        if resolved is not None:
            return {"kind": "ok", "resolved": resolved, "installed": True}
        if source_context:
            repo_path = _find_in_repo(repo_root, include)
            if repo_path is not None:
                posix = repo_path.relative_to(repo_root).as_posix()
                if any(posix.startswith(prefix) for prefix in KERNEL_PRIVATE_ROOTS):
                    return {"kind": "kernel_private", "resolved": repo_path, "installed": False,
                            "reason": f"resolves only to kernel-private source {posix}"}
                if include in installed_map and installed_map[include] == posix:
                    return {"kind": "missing_export", "resolved": repo_path, "installed": False,
                            "reason": f"header {include} is known but was not installed in this sysroot"}
                if posix.startswith(("interface/", "core/lib/")):
                    return {"kind": "missing_export", "resolved": repo_path, "installed": False,
                            "reason": f"header {include} exists at {posix} but is not installed in this sysroot"}
                return {"kind": "unresolved", "resolved": repo_path, "installed": False,
                        "reason": f"header {include} exists at {posix} outside public include paths"}
        template = None
        if repo_root.is_dir():
            for path in sorted(repo_root.rglob(PurePosixPath(include).name + ".in")):
                if path.is_file() and "third_party" not in path.parts:
                    template = path.relative_to(repo_root).as_posix()
                    break
        if template:
            return {"kind": "unresolved_generated", "resolved": None, "installed": False,
                    "reason": f"include {include} matches generated template {template}"}
        if include.lower().endswith(".h") and "/" not in include:
            return {"kind": "unresolved", "resolved": None, "installed": False,
                    "reason": f"header {include} is not available"}
        if include.startswith("bharat/"):
            return {"kind": "missing_export", "resolved": None, "installed": False,
                    "reason": f"header {include} is not installed in the sysroot"}
        return {"kind": "unresolved", "resolved": None, "installed": False,
                "reason": f"header {include} cannot be resolved"}

    resolved = _resolve_include_from_roots(include, build_roots)
    if resolved is not None:
        posix = resolved.relative_to(repo_root).as_posix()
        if any(posix.startswith(prefix) for prefix in KERNEL_PRIVATE_ROOTS):
            return {"kind": "kernel_private", "resolved": resolved, "installed": False,
                    "reason": f"resolves to kernel-private header {posix}"}
        is_installed = include in installed_map and installed_map[include] == posix
        if is_installed:
            return {"kind": "ok", "resolved": resolved, "installed": True}
        if posix.startswith(("interface/include/", "interface/uapi/")) or posix.startswith("interface/sdk/include/"):
            return {"kind": "missing_export", "resolved": resolved, "installed": False,
                    "reason": f"header {include} resolves to {posix}, which the SDK install rules do not export"}
        return {"kind": "private_path", "resolved": resolved, "installed": False,
                "reason": f"header {include} resolves to private path {posix}"}
    repo_path = _find_in_repo(repo_root, include)
    if repo_path is not None:
        posix = repo_path.relative_to(repo_root).as_posix()
        if any(posix.startswith(prefix) for prefix in KERNEL_PRIVATE_ROOTS):
            return {"kind": "kernel_private", "resolved": repo_path, "installed": False,
                    "reason": f"resolves only to kernel-private source {posix}"}
        if posix.startswith("core/lib/"):
            return {"kind": "private_path", "resolved": repo_path, "installed": False,
                    "reason": f"header {include} resolves to private core/lib path {posix}"}
        return {"kind": "unresolved", "resolved": repo_path, "installed": False,
                "reason": f"header {include} exists at {posix} outside public include paths"}
    template = None
    if repo_root.is_dir():
        for path in sorted(repo_root.rglob(PurePosixPath(include).name + ".in")):
            if path.is_file() and "third_party" not in path.parts:
                template = path.relative_to(repo_root).as_posix()
                break
    if template:
        return {"kind": "unresolved_generated", "resolved": None, "installed": False,
                "reason": f"include {include} matches generated template {template}"}
    if include.startswith("bharat/"):
        return {"kind": "missing_export", "resolved": None, "installed": False,
                "reason": f"header {include} is not present in any public include path"}
    return {"kind": "unresolved", "resolved": None, "installed": False,
            "reason": f"header {include} cannot be resolved"}


def audit_public_headers(
    *,
    repo_root: Optional[Path] = None,
    sysroot: Optional[Path] = None,
) -> Dict[str, Any]:
    """Audit public header dependencies statically (no compile step)."""
    root = (repo_root or REPO_ROOT).resolve()
    findings: List[Dict[str, Any]] = []
    headers_scanned: List[Dict[str, Any]] = []
    installed_map = _installed_header_map(root)
    build_roots = [root / rel for rel in PUBLIC_BUILD_INCLUDE_ROOTS]

    mode = "sysroot" if sysroot is not None else "source"
    if sysroot is not None:
        sysroot = Path(sysroot)
        headers = sorted((sysroot / "include").rglob("*.h")) if (sysroot / "include").is_dir() else []
        if not headers:
            findings.append(_finding("ERROR", "no_public_headers", f"no installed public headers found under {to_posix_path(sysroot)}/include"))
    else:
        public_root = root / "interface" / "sdk" / "include"
        headers = sorted(public_root.rglob("*.h")) if public_root.is_dir() else []
        if not headers:
            findings.append(_finding("ERROR", "no_public_headers", "no public SDK headers found under interface/sdk/include"))
        if not installed_map:
            findings.append(_finding("ERROR", "install_rules_unparseable", "cannot determine installed public header set from interface/sdk/CMakeLists.txt"))

    queue: List[Tuple[Path, str]] = []
    for header in headers:
        if sysroot is not None:
            rel = header.relative_to(sysroot / "include").as_posix()
        else:
            rel = header.relative_to(root / "interface" / "sdk" / "include").as_posix()
        queue.append((header, rel))
    seen_headers = set()
    while queue:
        header, rel = queue.pop(0)
        header_key = str(header.resolve())
        if header_key in seen_headers:
            continue
        seen_headers.add(header_key)
        text = header.read_text(encoding="utf-8", errors="replace")
        includes = INCLUDE_RE.findall(text)
        headers_scanned.append({"header": rel, "includes": includes})
        for include in includes:
            classification = _classify_include(
                include,
                repo_root=root,
                build_roots=build_roots,
                installed_map=installed_map,
                sysroot=sysroot,
                source_context=sysroot is None,
            )
            kind = classification["kind"]
            if kind in ("system", "ok"):
                if kind == "ok" and classification.get("resolved"):
                    resolved_next = Path(classification["resolved"])
                    next_rel = None
                    if sysroot is not None:
                        try:
                            next_rel = resolved_next.resolve().relative_to((sysroot / "include").resolve()).as_posix()
                        except (OSError, ValueError):
                            next_rel = None
                    else:
                        for root_dir in build_roots:
                            try:
                                next_rel = resolved_next.resolve().relative_to(root_dir.resolve()).as_posix()
                                break
                            except (OSError, ValueError):
                                continue
                    if next_rel:
                        queue.append((resolved_next, next_rel))
                continue
            extra = {
                "header": rel,
                "include": include,
            }
            if kind == "source_tree_include_path":
                findings.append(_finding(
                    "ERROR", "source_tree_include_path",
                    f"public header {rel} includes a source-tree or absolute path {include}: {classification['reason']}",
                    **extra,
                ))
            elif kind == "kernel_private":
                findings.append(_finding(
                    "ERROR", "kernel_private_header_dependency",
                    f"public header {rel} includes kernel-private header {include}: {classification['reason']}",
                    **extra,
                ))
            elif kind == "missing_export":
                findings.append(_finding(
                    "ERROR", "missing_exported_uapi_header",
                    f"public header {rel} includes {include}, which is not exported by SDK install rules: {classification['reason']}",
                    **extra,
                ))
            elif kind == "unresolved_generated":
                findings.append(_finding(
                    "ERROR", "unresolved_generated_header",
                    f"public header {rel} includes generated header {include}: {classification['reason']}",
                    **extra,
                ))
            elif kind == "private_path":
                findings.append(_finding(
                    "ERROR", "private_include_path_dependency",
                    f"public header {rel} includes private header {include}: {classification['reason']}",
                    **extra,
                ))
            elif kind == "malformed":
                findings.append(_finding(
                    "ERROR", "malformed_include_directive",
                    f"public header {rel} has a malformed include {include!r}: {classification.get('reason')}",
                    **extra,
                ))
            else:
                findings.append(_finding(
                    "ERROR", "unresolved_header",
                    f"public header {rel} includes unresolved header {include}: {classification['reason']}",
                    **extra,
                ))

    # Native/host implementation header consistency (does not change public headers).
    implementation_findings: List[Dict[str, Any]] = []
    native_files = [
        root / "interface" / "sdk" / "lib" / "runtime" / "native_backend.c",
        root / "interface" / "sdk" / "lib" / "memory" / "hmem_native.c",
        root / "interface" / "sdk" / "lib" / "process" / "thread_native.c",
    ]
    host_files = [
        root / "interface" / "sdk" / "lib" / "runtime" / "host_backend.c",
        root / "interface" / "sdk" / "lib" / "memory" / "hmem_host.c",
        root / "interface" / "sdk" / "lib" / "process" / "thread_host.c",
    ]
    for source in native_files + host_files:
        if not source.is_file():
            continue
        rel_source = source.relative_to(root).as_posix()
        is_native = source in native_files
        for include in INCLUDE_RE.findall(source.read_text(encoding="utf-8", errors="replace")):
            classification = _classify_include(
                include,
                repo_root=root,
                build_roots=build_roots,
                installed_map=installed_map,
                sysroot=None,
                source_context=True,
            )
            kind = classification["kind"]
            if kind in ("system", "ok"):
                continue
            resolved_path = classification.get("resolved")
            if resolved_path is not None:
                try:
                    rel_resolved = Path(resolved_path).resolve().relative_to(root.resolve()).as_posix()
                    if rel_resolved.startswith("interface/sdk/lib/internal/"):
                        continue
                except (OSError, ValueError):
                    pass
            if kind == "missing_export" or kind == "private_path" or kind == "unresolved" or kind == "kernel_private":
                if is_native:
                    finding = _finding(
                        "WARNING", "native_backend_header_not_public",
                        f"native backend source {rel_source} depends on {include} outside installed public headers: {classification['reason']}",
                        source=rel_source, include=include,
                    )
                    classified = NATIVE_IMPLEMENTATION_CLASSIFICATIONS.get(include)
                    if classified:
                        finding["classification"] = classified[0]
                        finding["classification_reason"] = classified[1]
                    implementation_findings.append(finding)
                else:
                    implementation_findings.append(_finding(
                        "WARNING", "host_backend_header_dependency",
                        f"host backend source {rel_source} depends on {include}: {classification['reason']}",
                        source=rel_source, include=include,
                    ))

    all_findings = findings + implementation_findings
    status = _status_from_findings(all_findings)
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "tools/sdk/check_sdk.py",
        "scope": mode,
        "authority": PUBLIC_HEADER_AUTHORITY,
        "include_paths": list(PUBLIC_BUILD_INCLUDE_ROOTS),
        "installed_public_headers": sorted(installed_map),
        "status": status,
        "summary": {
            "headers_scanned": len(headers_scanned),
            "errors": sum(1 for f in all_findings if f["severity"] == "ERROR"),
            "unsupported": sum(1 for f in all_findings if f["severity"] == "UNSUPPORTED"),
            "warnings": sum(1 for f in all_findings if f["severity"] == "WARNING"),
        },
        "findings": sorted(
            { (f["severity"], f["code"], f["message"]): f for f in all_findings }.values(),
            key=lambda f: ({"ERROR": 0, "UNSUPPORTED": 1, "WARNING": 2}.get(f["severity"], 9), f["code"], f["message"]),
        ),
        "headers_scanned": sorted(headers_scanned, key=lambda h: h["header"]),
        "limits": [
            "Static dependency audit only; it is not proof that all headers compile.",
            "The compile-based installed-header checker is interface/sdk/tests/check_public_headers.cmake.",
            "Native implementation include warnings are classified separately and are not installed public headers.",
            "Native implementation build/link verification requires a native toolchain and was not run.",
        ],
    }
