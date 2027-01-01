"""Host-only tests for BH-SDK-006A SDK tooling isolation and validation."""

from __future__ import annotations

import hashlib
import json
import os
import stat
import struct
import subprocess
import sys
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[3]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.sdk import build_sysroot  # noqa: E402
from tools.sdk import check_sdk  # noqa: E402
from tools.sdk import sdk_checks as sdk  # noqa: E402


ARCH_ELF = {
    "x86_64": (2, 62),
    "arm64": (2, 183),
    "arm32": (1, 40),
    "riscv64": (2, 243),
    "riscv32": (1, 243),
}


def elf_header(arch: str) -> bytes:
    class_bits, machine = ARCH_ELF[arch]
    ident = bytearray(16)
    ident[:4] = b"\x7fELF"
    ident[4] = class_bits
    ident[5] = 1
    ident[6] = 1
    if class_bits == 2:
        header = struct.pack("<HHIQQQIHHHHHH", 1, machine, 1, 0, 0, 0, 0, 64, 0, 0, 64, 0, 0)
    else:
        header = struct.pack("<HHIIIIIHHHHHH", 1, machine, 1, 0, 0, 0, 0, 52, 0, 0, 40, 0, 0)
    return bytes(ident) + header


def make_archive_bytes(arch: str) -> bytes:
    payload = elf_header(arch)
    member_header = (
        b"obj.o".ljust(16, b" ")
        + b"0".ljust(12, b" ")
        + b"0".ljust(6, b" ")
        + b"0".ljust(6, b" ")
        + b"100644".ljust(8, b" ")
        + str(len(payload)).encode().ljust(10, b" ")
        + b"`\n"
    )
    return b"!<arch>\n" + member_header + payload + (b"\n" if len(payload) % 2 else b"")


def write_archive(path: Path, arch: str) -> bytes:
    data = make_archive_bytes(arch)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return data


def artifact_entry(root: Path, path: Path) -> dict:
    data = path.read_bytes()
    return {
        "path": path.relative_to(root).as_posix(),
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def make_manifest(
    sdk_dir: Path,
    *,
    arch: str = "x86_64",
    backend: str = "NATIVE",
    version: str | None = "0.1.0",
    profile: str = "DESKTOP",
    build_type: str = "Release",
    preset: str = "x86_64-qemu-desktop-release",
    include_headers: bool = True,
    libraries: tuple[str, ...] = sdk.ALL_LIBRARIES,
    repo_root: Path = REPO_ROOT,
    flat_libs: bool = False,
) -> dict:
    lib_entries = []
    for name in libraries:
        lib_path = (sdk_dir / f"libbharat_{name}.a") if flat_libs else (sdk_dir / "lib" / f"libbharat_{name}.a")
        path = lib_path
        if not path.exists():
            write_archive(path, arch)
        lib_entries.append(artifact_entry(sdk_dir, path))
    headers = []
    if include_headers:
        header = sdk_dir / "include" / "bharat" / "os.h"
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text("#ifndef BHARAT_SDK_OS_H\n#define BHARAT_SDK_OS_H\n#endif\n", encoding="utf-8")
        headers.append(artifact_entry(sdk_dir, header))
    manifest = {
        "schema_version": sdk.MANIFEST_SCHEMA_VERSION,
        "sdk_version": version,
        "architecture": arch,
        "profile": profile,
        "build_type": build_type,
        "backend": backend,
        "source_preset": preset,
        "preset": preset,
        "source_revision": sdk.read_source_revision(repo_root),
        "source_revision_status": "RECORDED" if sdk.read_source_revision(repo_root) else "UNAVAILABLE",
        "build_configuration": {"generator": "Ninja", "toolchain_file": "delivery/cmake/toolchains/x86_64-elf-clang.cmake", "cache_variables": {}},
        "public_headers": headers,
        "libraries": sorted(lib_entries, key=lambda x: x["path"]),
        "abi_provenance": {"sdk_abi_version": sdk.read_sdk_abi_version(repo_root), "source": "interface/sdk/include/bharat/types.h"}
        if sdk.read_sdk_abi_version(repo_root)
        else None,
        "generated_by": "quality/tests/tools/test_sdk_tooling.py",
    }
    sdk_dir.mkdir(parents=True, exist_ok=True)
    (sdk_dir / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True), encoding="utf-8")
    return manifest


def make_sdk_dir(sdk_dir: Path, **kwargs) -> Path:
    make_manifest(sdk_dir, **kwargs)
    return sdk_dir


def write_mock_compiler(path: Path, triple: str) -> Path:
    script = f"""#!/usr/bin/env bash
if [ "${{1:-}}" = "-dumpmachine" ] || [ "${{1:-}}" = "-print-target-triple" ]; then
    echo "{triple}"
    exit 0
fi
case "${{1:-}}" in
    --target=*)
        if [ "${{2:-}}" = "-dumpmachine" ] || [ "${{2:-}}" = "-print-target-triple" ]; then
            echo "${{1#--target=}}"
            exit 0
        fi
        ;;
esac
printf '%s\\n' "$@"
"""
    path.write_text(script, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return path


def load_presets() -> dict:
    return sdk.load_configure_presets(REPO_ROOT / "CMakePresets.json")


# ---------------------------------------------------------------------------
# WP2: sysroot build planning
# ---------------------------------------------------------------------------

def test_valid_existing_preset_selection_x86_64():
    plan = sdk.resolve_sysroot_plan(
        arch="x86_64", profile="desktop", build_type="Release",
        out_dir="build/plan-test", repo_root=REPO_ROOT,
    )
    assert plan["preset"]["name"] == "x86_64-qemu-desktop-release"
    assert plan["status"] == "PLANNED"
    assert plan["executed"] is False
    assert plan["build_status"] == "NOT_RUN"
    assert plan["install_status"] == "NOT_RUN"


def test_valid_existing_preset_selection_arm64_edge():
    plan = sdk.resolve_sysroot_plan(
        arch="arm64", profile="edge", build_type="Release",
        out_dir="build/plan-test", repo_root=REPO_ROOT,
    )
    assert plan["preset"]["name"] == "arm64-edge"
    assert plan["architecture"] == "arm64"
    assert plan["profile"] == "EDGE"


def test_explicit_valid_preset_resolution():
    plan = sdk.resolve_sysroot_plan(
        preset="arm64-edge", arch="arm64", profile="edge", build_type="Release",
        out_dir="build/plan-test", repo_root=REPO_ROOT,
    )
    assert plan["preset"]["name"] == "arm64-edge"
    assert plan["build_dir"] == "build/sdk-sysroot-arm64-edge-release"


def test_nonexistent_preset_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(preset="does-not-exist", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "preset_not_found"


def test_hidden_preset_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(preset="x86_64-qemu-desktop-base", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "preset_hidden"


def test_unsupported_architecture_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(arch="mips64", profile="desktop", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "unsupported_architecture"


def test_invalid_device_profile_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(arch="x86_64", profile="not_a_profile", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "invalid_profile"


def test_invalid_build_type_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(arch="x86_64", profile="desktop", build_type="Turbo", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "invalid_build_type"


def test_preset_architecture_mismatch_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(preset="arm64-edge", arch="x86_64", out_dir="build/x", repo_root=REPO_ROOT)
    assert err.value.code == "preset_architecture_mismatch"


def test_backend_preset_mismatch_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(
            arch="arm64", profile="edge", build_type="Release", backend="HOST",
            out_dir="build/x", repo_root=REPO_ROOT,
        )
    assert err.value.code == "backend_preset_mismatch"


def test_output_directory_root_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(arch="x86_64", profile="desktop", out_dir="/", repo_root=REPO_ROOT)
    assert err.value.code == "unsafe_output_directory"


def test_output_directory_existing_file_rejected(tmp_path):
    target = tmp_path / "a-file"
    target.write_text("x", encoding="utf-8")
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.validate_output_directory(str(target), REPO_ROOT)
    assert err.value.code == "invalid_output_directory"


def test_output_directory_empty_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.validate_output_directory("   ", REPO_ROOT)
    assert err.value.code == "invalid_output_directory"


def test_output_directory_repo_root_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.validate_output_directory(str(REPO_ROOT), REPO_ROOT)
    assert err.value.code == "unsafe_output_directory"


def test_output_directory_traversal_rejected():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.validate_output_directory("build/../outside", REPO_ROOT)
    assert err.value.code == "unsafe_output_directory"


def test_dry_run_cli_does_not_run_subprocess_or_write(monkeypatch, tmp_path, capsys):
    out_dir = tmp_path / "never-created"
    def fail(*args, **kwargs):  # pragma: no cover - must not be called
        raise AssertionError("dry-run executed a subprocess")
    monkeypatch.setattr(subprocess, "run", fail)
    rc = build_sysroot.main([
        "--arch", "x86_64", "--profile", "desktop", "--build-type", "Release",
        "--out-dir", str(out_dir), "--dry-run",
    ])
    assert rc == 0
    payload = json.loads(capsys.readouterr().out)
    assert payload["status"] == "PLANNED"
    assert payload["build_status"] == "NOT_RUN"
    assert payload["install_status"] == "NOT_RUN"
    assert payload["executed"] is False
    assert not out_dir.exists()


def test_build_plan_is_deterministic():
    kwargs = dict(arch="riscv64", profile="edge", build_type="Release", out_dir="build/x", repo_root=REPO_ROOT)
    assert sdk.resolve_sysroot_plan(**kwargs) == sdk.resolve_sysroot_plan(**kwargs)


def test_build_plan_uses_real_preset_and_relative_paths():
    plan = sdk.resolve_sysroot_plan(
        arch="x86_64", profile="desktop", build_type="Release",
        out_dir="build/sysroot", repo_root=REPO_ROOT,
    )
    configure = plan["commands"]["configure"]
    assert configure[1:3] == ["--preset", "x86_64-qemu-desktop-release"]
    assert "-S" in configure and configure[configure.index("-S") + 1] == "."
    assert plan["build_dir"].startswith("build/")
    assert plan["output_dir"] == "build/sysroot"
    assert plan["preset"]["toolchain_file"].startswith("${sourceDir}/") is False


def test_execute_plan_runs_commands_in_order_and_writes_manifest(monkeypatch, tmp_path):
    calls = []
    repo = tmp_path / "repo"
    repo.mkdir()
    out = repo / "sysroot"
    def fake_run(cmd, **kwargs):
        calls.append(cmd)
        if cmd[:2] == ["cmake", "--install"]:
            write_archive(out / "lib" / "libbharat_core.a", "x86_64")
            header = out / "include" / "bharat" / "os.h"
            header.parent.mkdir(parents=True, exist_ok=True)
            header.write_text("#define X 1\n", encoding="utf-8")
        result = subprocess.CompletedProcess(cmd, 0)
        result.stdout = ""
        result.stderr = ""
        return result
    monkeypatch.setattr(subprocess, "run", fake_run)
    plan = sdk.resolve_sysroot_plan(
        arch="x86_64", profile="desktop", build_type="Release",
        out_dir=str(out), repo_root=REPO_ROOT,
    )
    result = build_sysroot.execute_plan(plan, REPO_ROOT)
    cmake_calls = [call for call in calls if call[0] == "cmake"]
    assert len(cmake_calls) == 3
    assert cmake_calls[0][:2] == ["cmake", "--preset"]
    assert cmake_calls[1][:2] == ["cmake", "--build"]
    assert cmake_calls[2][:2] == ["cmake", "--install"]
    assert result["status"] == "INSTALLED"
    assert result["build_status"] == "BUILT"
    assert result["executed"] is True
    assert (out / "manifest.json").is_file()


# ---------------------------------------------------------------------------
# WP5: manifest helpers
# ---------------------------------------------------------------------------

def test_manifest_retains_legacy_fields_and_adds_new_fields(tmp_path):
    out = tmp_path / "sysroot"
    (out / "include" / "bharat").mkdir(parents=True)
    (out / "include" / "bharat" / "os.h").write_text("#define A 1\n", encoding="utf-8")
    write_archive(out / "lib" / "libbharat_core.a", "x86_64")
    plan = sdk.resolve_sysroot_plan(arch="x86_64", profile="desktop", build_type="Release", out_dir="build/x", repo_root=REPO_ROOT)
    manifest = sdk.write_sysroot_manifest(out, plan, REPO_ROOT)
    for legacy_key in ("architecture", "profile", "build_type", "source_preset"):
        assert legacy_key in manifest
    assert manifest["architecture"] == "x86_64"
    assert manifest["backend"] == "NATIVE"
    assert manifest["sdk_version"] == sdk.read_sdk_version(REPO_ROOT)
    assert manifest["preset"] == "x86_64-qemu-desktop-release"
    assert manifest["source_revision"] == sdk.read_source_revision(REPO_ROOT)
    assert manifest["abi_provenance"]["sdk_abi_version"] == sdk.read_sdk_abi_version(REPO_ROOT)
    assert manifest["libraries"][0]["path"] == "lib/libbharat_core.a"
    assert len(manifest["libraries"][0]["sha256"]) == 64
    assert manifest["libraries"][0]["size"] > 0
    assert manifest["public_headers"][0]["path"] == "include/bharat/os.h"


def test_manifest_never_invents_missing_provenance(tmp_path):
    repo = tmp_path / "repo"
    repo.mkdir()
    out = tmp_path / "sysroot"
    out.mkdir()
    plan = {
        "architecture": "x86_64", "profile": "DESKTOP", "build_type": "Release",
        "backend": "NATIVE", "preset": {"name": "synthetic", "generator": None, "toolchain_file": None, "cache_variables": {}},
    }
    manifest = sdk.write_sysroot_manifest(out, plan, repo)
    assert manifest["sdk_version"] is None
    assert manifest["source_revision"] is None
    assert manifest["source_revision_status"] == "UNAVAILABLE"
    assert manifest["abi_provenance"] is None
    assert manifest["libraries"] == []
    assert manifest["public_headers"] == []


def test_manifest_paths_are_posix_relative_and_hashed(tmp_path):
    out = make_sdk_dir(tmp_path / "sdk", include_headers=True)
    manifest = json.loads((out / "manifest.json").read_text(encoding="utf-8"))
    for entry in manifest["libraries"] + manifest["public_headers"]:
        assert "\\" not in entry["path"]
        assert not entry["path"].startswith("/")
        actual = out / entry["path"]
        assert actual.stat().st_size == entry["size"]
        assert hashlib.sha256(actual.read_bytes()).hexdigest() == entry["sha256"]


def test_manifest_scans_nested_lib_and_include_directories(tmp_path):
    out = tmp_path / "sysroot"
    write_archive(out / "lib" / "bharat" / "libbharat_core.a", "x86_64")
    (out / "include" / "bharat" / "compute").mkdir(parents=True)
    (out / "include" / "bharat" / "compute" / "tensor.h").write_text("#define T 1\n", encoding="utf-8")
    plan = sdk.resolve_sysroot_plan(arch="x86_64", profile="desktop", build_type="Release", out_dir="build/x", repo_root=REPO_ROOT)
    manifest = sdk.write_sysroot_manifest(out, plan, REPO_ROOT)
    assert [e["path"] for e in manifest["libraries"]] == ["lib/bharat/libbharat_core.a"]
    assert [e["path"] for e in manifest["public_headers"]] == ["include/bharat/compute/tensor.h"]




def test_sdk_project_plan_uses_interface_sdk_and_identity():
    plan = sdk.resolve_sysroot_plan(
        preset="x86_64-qemu-desktop-debug", build_type="Debug", backend="NATIVE",
        sdk_project=True, toolchain_file="delivery/cmake/toolchains/x86_64-gcc.cmake",
        out_dir="build/x", repo_root=REPO_ROOT,
    )
    assert plan["build_system"] == "interface/sdk"
    assert plan["memory_model"] == "MMU_FULL"
    configure = plan["commands"]["configure"]
    assert configure[1:3] == ["-S", "interface/sdk"]
    assert "-DCMAKE_TOOLCHAIN_FILE=../../delivery/cmake/toolchains/x86_64-gcc.cmake" in configure
    assert "-DBHARAT_SDK_ARCH=x86_64" in configure
    assert "-DBHARAT_SDK_PROFILE=DESKTOP" in configure


def test_sdk_project_plan_rejects_32bit_mmu_full():
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.resolve_sysroot_plan(
            arch="arm32", profile="edge", build_type="Release", backend="NATIVE",
            sdk_project=True, memory_model="MMU_FULL",
            out_dir="build/x", repo_root=REPO_ROOT,
        )
    assert err.value.code == "invalid_memory_model"


# ---------------------------------------------------------------------------
# Path handling (Linux/Windows syntax)
# ---------------------------------------------------------------------------

def test_manifest_path_accepts_windows_separators():
    assert sdk.normalize_manifest_relpath("include\\bharat\\os.h") == "include/bharat/os.h"


def test_manifest_path_rejects_windows_traversal_and_drive():
    with pytest.raises(sdk.SdkToolError):
        sdk.normalize_manifest_relpath("..\\evil.h")
    with pytest.raises(sdk.SdkToolError):
        sdk.normalize_manifest_relpath("C:\\sdk\\evil.h")


def test_windows_output_path_syntax_validation():
    assert sdk.validate_syntax_only_output_path("C:\\sdk\\sysroot")["path"] == "C:/sdk/sysroot"
    with pytest.raises(sdk.SdkToolError):
        sdk.validate_syntax_only_output_path("C:\\")
    with pytest.raises(sdk.SdkToolError):
        sdk.validate_syntax_only_output_path("C:\\sdk\\..\\other")


def test_windows_output_path_rejected_on_linux_host():
    if os.name == "nt":
        pytest.skip("POSIX host path assumption")
    with pytest.raises(sdk.SdkToolError) as err:
        sdk.validate_output_directory("C:\\sdk\\sysroot", REPO_ROOT)
    assert err.value.code == "unsupported_platform_path"


def test_display_path_relative_and_external(tmp_path):
    assert sdk.display_path(REPO_ROOT / "build" / "x", REPO_ROOT) == "build/x"
    outside = tmp_path / "external"
    assert sdk.display_path(outside, REPO_ROOT) == outside.resolve().as_posix()


# ---------------------------------------------------------------------------
# WP4: artifact validation
# ---------------------------------------------------------------------------

def test_valid_artifact_set_passes(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert report["status"] == "VALID", report["findings"]
    assert report["summary"]["errors"] == 0


def test_wrong_architecture_archive_fails(tmp_path):
    sdk_dir = tmp_path / "sdk"
    for name in sdk.ALL_LIBRARIES:
        write_archive(sdk_dir / "lib" / f"libbharat_{name}.a", "x86_64")
    manifest = make_manifest(sdk_dir, arch="x86_64", libraries=())
    # Replace core archive with arm64 while keeping manifest hashes valid.
    write_archive(sdk_dir / "lib" / "libbharat_core.a", "arm64")
    manifest["libraries"] = [artifact_entry(sdk_dir, sdk_dir / "lib" / "libbharat_core.a")]
    (sdk_dir / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT, required_libraries=["core"])
    assert report["status"] == "INVALID"
    assert {f["code"] for f in report["findings"]} & {"architecture_mismatch", "archive_architecture_mismatch"}


def test_archive_filename_is_not_architecture_proof(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", arch="arm64", libraries=("core",), preset="arm64-edge", profile="EDGE")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT, required_libraries=["core"])
    assert report["status"] == "INVALID"
    assert any(f["code"] == "architecture_mismatch" for f in report["findings"])


def test_missing_required_library_fails(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", libraries=("core",))
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", required_libraries=["core", "process"])
    assert any(f["code"] == "missing_required_library" for f in report["findings"])


def test_missing_manifest_host_quickstart_is_unresolved(tmp_path):
    sdk_dir = tmp_path / "host"
    for name in sdk.BASE_LIBRARIES:
        write_archive(sdk_dir / f"libbharat_{name}.a", "x86_64")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="HOST", allow_missing_manifest=True, required_libraries=list(sdk.BASE_LIBRARIES))
    assert report["status"] == "UNRESOLVED"
    assert any(f["code"] == "manifest_missing" for f in report["findings"])


def test_missing_manifest_native_is_error(tmp_path):
    sdk_dir = tmp_path / "native"
    for name in sdk.ALL_LIBRARIES:
        write_archive(sdk_dir / f"libbharat_{name}.a", "x86_64")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE", expected_arch="x86_64")
    assert report["status"] == "INVALID"
    assert any(f["code"] == "missing_manifest" for f in report["findings"])


def test_missing_manifest_require_provenance_error(tmp_path):
    sdk_dir = tmp_path / "sdk"
    for name in sdk.ALL_LIBRARIES:
        write_archive(sdk_dir / "lib" / f"libbharat_{name}.a", "x86_64")
    report = sdk.validate_artifact_set(sdk_dir, require_provenance=True)
    assert report["status"] == "INVALID"


def test_manifest_backend_mismatch_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", backend="HOST")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE", expected_arch="x86_64")
    assert report["status"] == "INVALID"
    assert any(f["code"] == "backend_mismatch" for f in report["findings"])


def test_manifest_stale_sha_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    target = sdk_dir / "lib" / "libbharat_core.a"
    target.write_bytes(target.read_bytes() + b"changed")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE", expected_arch="x86_64")
    assert any(f["code"] == "stale_artifact_sha256" for f in report["findings"])


def test_manifest_stale_size_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    manifest_path = sdk_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["libraries"][0]["size"] += 1
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE", expected_arch="x86_64")
    assert any(f["code"] == "stale_artifact_size" for f in report["findings"])


def test_missing_recorded_artifact_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    (sdk_dir / "lib" / "libbharat_core.a").unlink()
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE", expected_arch="x86_64")
    assert report["status"] == "INVALID"
    assert any(f["code"] == "missing_recorded_artifact" for f in report["findings"])


def test_malformed_manifest_json_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    (sdk_dir / "manifest.json").write_text("{not json", encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_backend="NATIVE")
    assert any(f["code"] == "manifest_malformed" for f in report["findings"])


def test_legacy_manifest_reports_missing_fields(tmp_path):
    sdk_dir = tmp_path / "legacy"
    for name in sdk.ALL_LIBRARIES:
        write_archive(sdk_dir / f"libbharat_{name}.a", "x86_64")
    (sdk_dir / "manifest.json").write_text(json.dumps({
        "architecture": "x86_64", "profile": "DESKTOP", "build_type": "Release",
        "source_preset": "x86_64-qemu-desktop-release",
    }), encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64")
    codes = {f["code"] for f in report["findings"]}
    assert "manifest_backend_unavailable" in codes
    assert "source_revision_unavailable" in codes
    assert report["status"] == "UNRESOLVED"


def test_manifest_preset_inconsistency_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", arch="x86_64", preset="arm64-edge", profile="EDGE")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "manifest_preset_inconsistency" for f in report["findings"])


def test_unknown_manifest_preset_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", preset="made-up-preset")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "manifest_preset_unknown" for f in report["findings"])


def test_sdk_version_mismatch_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk", version="9.9.9")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "sdk_version_mismatch" for f in report["findings"])


def test_abi_provenance_unavailable_reported(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    manifest_path = sdk_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["abi_provenance"] = None
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "abi_provenance_unavailable" for f in report["findings"])


def test_abi_provenance_present_is_not_unavailable(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert not any(f["code"] == "abi_provenance_unavailable" for f in report["findings"])


def test_mixed_unlisted_wrong_arch_artifact_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    write_archive(sdk_dir / "lib" / "libextra.a", "arm64")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "mixed_architecture_artifact" for f in report["findings"])


def test_unlisted_same_arch_library_warning(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    write_archive(sdk_dir / "lib" / "libextra.a", "x86_64")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "unlisted_library" and f["severity"] == "WARNING" for f in report["findings"])
    assert report["status"] == "VALID"


def test_malformed_archive_error(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    (sdk_dir / "lib" / "libbharat_core.a").write_bytes(b"not an archive")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "invalid_archive" for f in report["findings"])


def test_manifest_unsafe_path_rejected(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    manifest_path = sdk_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest["libraries"][0]["path"] = "../outside.a"
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
    report = sdk.validate_artifact_set(sdk_dir, expected_arch="x86_64", expected_backend="NATIVE", repo_root=REPO_ROOT)
    assert any(f["code"] == "invalid_manifest_path" for f in report["findings"])


def test_archive_identity_rejects_thin_archive(tmp_path):
    thin = tmp_path / "thin.a"
    thin.write_bytes(b"!<thin>\n")
    result = sdk.inspect_archive_identity(thin)
    assert result["valid"] is False
    assert result["errors"]


def test_check_artifacts_cli_json_exit_codes(tmp_path):
    sdk_dir = make_sdk_dir(tmp_path / "sdk")
    rc = check_sdk.main([
        "check-artifacts", "--sdk-dir", str(sdk_dir), "--repo-root", str(REPO_ROOT),
        "--expected-arch", "x86_64", "--expected-backend", "NATIVE", "--json",
    ])
    assert rc == 0
    bad = sdk_dir / "lib" / "libbharat_core.a"
    bad.write_bytes(b"broken")
    rc = check_sdk.main(["check-artifacts", "--sdk-dir", str(sdk_dir), "--repo-root", str(REPO_ROOT), "--quiet"])
    assert rc == 1


# ---------------------------------------------------------------------------
# WP6: public header boundary audit
# ---------------------------------------------------------------------------

@pytest.fixture(scope="module")
def repo_header_audit():
    return sdk.audit_public_headers(repo_root=REPO_ROOT)


def test_repo_audit_exports_approved_uapi_headers(repo_header_audit):
    findings = repo_header_audit["findings"]
    missing = {(f.get("header"), f.get("include")) for f in findings if f["code"] == "missing_exported_uapi_header"}
    assert ("bharat/sensor.h", "bharat/uapi/device/sensor.h") not in missing
    assert ("bharat/actuator.h", "bharat/uapi/device/actuator.h") not in missing
    installed = set(repo_header_audit["installed_public_headers"])
    assert "bharat/uapi/device/sensor.h" in installed
    assert "bharat/uapi/device/actuator.h" in installed
    assert "bharat/memory/hmem.h" in installed
    assert not any(f["severity"] == "ERROR" for f in findings)
    assert repo_header_audit["status"] == "VALID"


def test_repo_public_headers_have_no_kernel_private_dependency(repo_header_audit):
    assert not any(f["code"] == "kernel_private_header_dependency" for f in repo_header_audit["findings"])


def test_repo_native_backend_private_header_dependencies_classified(repo_header_audit):
    native_findings = [f for f in repo_header_audit["findings"] if f["code"] == "native_backend_header_not_public"]
    native = {f.get("include"): f for f in native_findings}
    # The three stale includes were corrected and must no longer be reported.
    assert not ({"bharat/system.h", "bharat/core/status.h", "bharat/syscall.h"} & set(native))
    assert {"bharat/runtime/runtime.h", "thread_user.h"}.issubset(native)
    for include in ("bharat/runtime/runtime.h", "thread_user.h", "bharat/uapi/init/bootstrap.h", "bharat/uapi/syscall/bh_syscall_numbers.h"):
        assert include in native
        assert native[include].get("classification")
    # Resolved native closure defects: the old includes must not come back.
    assert "bharat/uapi/syscall/bh_syscall.h" not in native
    assert "bharat/syscalls.h" not in native
    assert native["bharat/uapi/syscall/bh_syscall_numbers.h"]["classification"] == "valid_private_implementation_dependency"


def test_repo_header_audit_records_authority_and_limits(repo_header_audit):
    assert repo_header_audit["authority"] == "interface/sdk/tests/check_public_headers.cmake"
    assert any("not proof" in item for item in repo_header_audit["limits"])


def test_synthetic_public_header_kernel_private_dependency(tmp_path):
    repo = tmp_path / "repo"
    (repo / "interface" / "sdk" / "include" / "bharat").mkdir(parents=True)
    (repo / "interface" / "sdk" / "CMakeLists.txt").write_text(
        "project(BharatSDK VERSION 0.1.0 LANGUAGES C)\n"
        "install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})\n",
        encoding="utf-8",
    )
    (repo / "core" / "kernel" / "include").mkdir(parents=True)
    (repo / "core" / "kernel" / "include" / "secret.h").write_text("#define S 1\n", encoding="utf-8")
    (repo / "interface" / "sdk" / "include" / "bharat" / "bad.h").write_text(
        "#include <core/kernel/include/secret.h>\n", encoding="utf-8",
    )
    report = sdk.audit_public_headers(repo_root=repo)
    assert any(f["code"] == "kernel_private_header_dependency" for f in report["findings"])


def test_synthetic_unresolved_generated_header(tmp_path):
    repo = tmp_path / "repo"
    (repo / "interface" / "sdk" / "include" / "bharat").mkdir(parents=True)
    (repo / "interface" / "sdk" / "CMakeLists.txt").write_text(
        "project(BharatSDK VERSION 0.1.0 LANGUAGES C)\n"
        "install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})\n",
        encoding="utf-8",
    )
    (repo / "core" / "generated").mkdir(parents=True)
    (repo / "core" / "generated" / "bh_gen.h.in").write_text("#define G 1\n", encoding="utf-8")
    (repo / "interface" / "sdk" / "include" / "bharat" / "gen.h").write_text(
        "#include <bharat/bh_gen.h>\n", encoding="utf-8",
    )
    report = sdk.audit_public_headers(repo_root=repo)
    # bh_gen.h is not in public include paths; its generated template is present.
    assert any(f["code"] == "unresolved_generated_header" for f in report["findings"])


def test_sysroot_header_audit_detects_missing_installed_header(tmp_path):
    sysroot = tmp_path / "sysroot"
    (sysroot / "include" / "bharat").mkdir(parents=True)
    (sysroot / "include" / "bharat" / "sensor.h").write_text(
        "#include <bharat/uapi/device/sensor.h>\n", encoding="utf-8",
    )
    report = sdk.audit_public_headers(repo_root=REPO_ROOT, sysroot=sysroot)
    assert report["scope"] == "sysroot"
    assert any(f["code"] == "missing_exported_uapi_header" and f["include"] == "bharat/uapi/device/sensor.h" for f in report["findings"])


def test_public_header_audit_cli_json_deterministic():
    first = sdk.audit_public_headers(repo_root=REPO_ROOT)
    second = sdk.audit_public_headers(repo_root=REPO_ROOT)
    assert first == second


# ---------------------------------------------------------------------------
# WP3: bh-clang wrapper with mocked compiler
# ---------------------------------------------------------------------------

def wrapper_env(build_dir: Path, compiler: Path, triple: str | None = None) -> dict:
    env = dict(os.environ)
    for key in ("BHARAT_SDK_BACKEND", "BHARAT_SDK_ARCH", "BHARAT_SDK_TARGET", "BHARAT_SDK_TOOLCHAIN"):
        env.pop(key, None)
    env["BHARAT_SDK_CC"] = str(compiler)
    env["BHARAT_SDK_BUILD_DIR"] = str(build_dir)
    if triple:
        env["MOCK_TRIPLE"] = triple
    return env


def test_wrapper_host_compile_only_preserves_arguments(tmp_path):
    compiler = tmp_path / "mockcc"
    # The wrapper calls the compiler directly, so make the mock ignore MOCK_TRIPLE here.
    write_mock_compiler(compiler, "x86_64-unknown-linux-gnu")
    source = tmp_path / "main.c"
    source.write_text("int main(void){return 0;}\n", encoding="utf-8")
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), "-c", str(source)],
        env=wrapper_env(tmp_path / "missing", compiler),
        capture_output=True, text=True,
    )
    assert proc.returncode == 0
    assert "-c" in proc.stdout
    assert "libbharat" not in proc.stdout
    assert not (tmp_path / "missing").exists()


def test_wrapper_native_missing_compiler_fails(tmp_path):
    env = wrapper_env(tmp_path / "libs", tmp_path / "missing-cc")
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), "--bh-backend=NATIVE", "--bh-arch=x86_64", "-c", str(tmp_path / "main.c")],
        env=env, capture_output=True, text=True,
    )
    assert proc.returncode != 0
    assert "not found" in proc.stderr.lower()


def test_wrapper_native_incompatible_compiler_target_fails(tmp_path):
    compiler = write_mock_compiler(tmp_path / "mockcc", "aarch64-unknown-none-elf")
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), "--bh-backend=NATIVE", "--bh-arch=x86_64", "-c", str(tmp_path / "main.c")],
        env=wrapper_env(tmp_path / "libs", compiler, "aarch64-unknown-none-elf"),
        capture_output=True, text=True,
    )
    assert proc.returncode != 0
    assert "not compatible" in proc.stderr


def test_wrapper_native_compile_only_without_libraries(tmp_path):
    compiler = write_mock_compiler(tmp_path / "mockcc", "x86_64-unknown-none-elf")
    source = tmp_path / "main.c"
    source.write_text("int main(void){return 0;}\n", encoding="utf-8")
    missing = tmp_path / "no-libs"
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), "--bh-backend=NATIVE", "--bh-arch=x86_64", "-c", str(source)],
        env=wrapper_env(missing, compiler, "x86_64-unknown-none-elf"),
        capture_output=True, text=True,
    )
    assert proc.returncode == 0
    assert not missing.exists()


def test_wrapper_native_link_requires_and_uses_manifest(tmp_path):
    compiler = write_mock_compiler(tmp_path / "mockcc", "x86_64-unknown-none-elf")
    libs = make_sdk_dir(tmp_path / "native-libs", backend="NATIVE", arch="x86_64", flat_libs=True)
    source = tmp_path / "main.c"
    source.write_text("int main(void){return 0;}\n", encoding="utf-8")
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), "--bh-backend=NATIVE", "--bh-arch=x86_64", str(source)],
        env=wrapper_env(libs, compiler, "x86_64-unknown-none-elf"),
        capture_output=True, text=True,
    )
    assert proc.returncode == 0, proc.stderr
    assert "libbharat_core.a" in proc.stdout
    assert "-pthread" not in proc.stdout


def test_wrapper_host_rejects_native_manifest(tmp_path):
    compiler = write_mock_compiler(tmp_path / "mockcc", "x86_64-unknown-linux-gnu")
    libs = make_sdk_dir(tmp_path / "native-libs", backend="NATIVE", arch="x86_64", flat_libs=True)
    source = tmp_path / "main.c"
    source.write_text("int main(void){return 0;}\n", encoding="utf-8")
    proc = subprocess.run(
        [str(REPO_ROOT / "interface" / "sdk" / "bin" / "bh-clang"), str(source)],
        env=wrapper_env(libs, compiler, "x86_64-unknown-linux-gnu"),
        capture_output=True, text=True,
    )
    assert proc.returncode != 0
    assert "backend_mismatch" in proc.stderr
