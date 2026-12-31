import json
from pathlib import Path
from types import SimpleNamespace

from tools.build import footprint_comparison as comparison
from tools.build.models import (
    BootConfig,
    BuildConfig,
    DtbConfig,
    KernelConfig,
    PackageConfig,
    ResolvedTarget,
    UserspaceConfig,
)


def _target():
    return ResolvedTarget(
        name="qemu-test",
        kind="qemu_target",
        arch="x86_64",
        board="qemu-virt",
        device_profile="DESKTOP",
        personality_profile="NATIVE",
        execution_profile="GP",
        userspace=UserspaceConfig(),
        build=BuildConfig(cmake_preset="test"),
        kernel=KernelConfig(canonical_elf="kernel.elf"),
        boot=BootConfig(
            protocol="raw",
            artifact_format="elf",
            dtb=DtbConfig(mode="qemu_generated"),
        ),
        package=PackageConfig(),
    )


def _write_build_metadata(build_dir: Path, tool_root: Path):
    build_dir.mkdir(parents=True)
    (tool_root / "bin").mkdir(parents=True)
    (tool_root / "x86_64-elf-clang.cmake").write_text(
        "set(CMAKE_SYSTEM_NAME Generic)\n", encoding="utf-8"
    )
    (tool_root / "bin" / "ld.lld").write_text("fixture linker\n", encoding="utf-8")
    (build_dir / "CMakeCache.txt").write_text(
        "\n".join(
            [
                f"CMAKE_TOOLCHAIN_FILE:FILEPATH={tool_root}/x86_64-elf-clang.cmake",
                f"CMAKE_LINKER:FILEPATH={tool_root}/bin/ld.lld",
                "CMAKE_BUILD_TYPE:STRING=Release",
                "CMAKE_C_FLAGS_RELEASE:STRING=-O3 -DNDEBUG",
                "BHARAT_TARGET_BOARD:STRING=qemu-virt",
                "BHARAT_PERSONALITY_PROFILE:STRING=NATIVE",
                "BHARAT_PROFILE_MMU_FULL:BOOL=ON",
                "BHARAT_PROFILE_MMU_LITE:BOOL=OFF",
                "BHARAT_PROFILE_MPU_ONLY:BOOL=OFF",
                "BHARAT_LOGICAL_CPU_COUNT:STRING=4",
                "BHARAT_ENABLE_MMU:BOOL=ON",
                "BHARAT_PLATFORM_FIRMWARE:FILEPATH=/temporary/build/output.bin",
            ]
        )
        + "\n",
        encoding="utf-8",
    )
    cmake_dir = build_dir / "CMakeFiles" / "3.28.3"
    cmake_dir.mkdir(parents=True)
    for language, compiler in (("C", "clang"), ("CXX", "clang++")):
        (cmake_dir / f"CMake{language}Compiler.cmake").write_text(
            "\n".join(
                [
                    f'set(CMAKE_{language}_COMPILER "/usr/bin/{compiler}")',
                    f'set(CMAKE_{language}_COMPILER_ID "Clang")',
                    f'set(CMAKE_{language}_COMPILER_VERSION "18.1.3")',
                    f'set(CMAKE_{language}_COMPILER_TARGET "x86_64-unknown-none-elf")',
                ]
            )
            + "\n",
            encoding="utf-8",
        )
    generated = build_dir / "generated" / "include"
    generated.mkdir(parents=True)
    (generated / "bharat_config.h").write_text(
        "#define BHARAT_ENABLE_MMU 1\n", encoding="utf-8"
    )


def _measurement(**updates):
    measurement = {
        "architecture": "x86_64",
        "packaged_file_bytes": 100,
        "flash_storage_bytes": 100,
        "physically_occupied_ram_bytes": 32,
        "static_lower_bound_ram_bytes": 48,
        "sections_breakdown": {
            "text_bytes": 30,
            "rodata_bytes": 10,
            "data_bytes": 5,
            "bss_bytes": 7,
        },
        "configured_reservations": {"per_cpu_storage_bytes": 4},
        "configuration": {
            "board": "qemu-virt",
            "target": "qemu-test",
            "memory_profile": "MMU_FULL",
            "personality_profile": "NATIVE",
            "cpu_count": 4,
            "compiler": "Clang 18.1.3",
            "toolchain": "x86_64-elf-clang.cmake",
            "build_options": {"CMAKE_BUILD_TYPE": "Release"},
        },
    }
    measurement.update(updates)
    return measurement


def _write_report(path: Path, measurement: dict, revision: str):
    path.write_text(
        json.dumps(
            {
                "arch": "x86_64",
                "elf_measurement": measurement,
                "provenance": {"revision": revision},
            }
        ),
        encoding="utf-8",
    )


def test_build_configuration_is_stable_across_build_directories(tmp_path, monkeypatch):
    monkeypatch.setattr(comparison, "_tool_version", lambda _executable: "tool version 1")
    first = tmp_path / "first-build"
    second = tmp_path / "second-build"
    _write_build_metadata(first, tmp_path / "toolchain-one")
    _write_build_metadata(second, tmp_path / "toolchain-two")

    first_config = comparison.build_configuration(_target(), first)
    second_config = comparison.build_configuration(_target(), second)

    assert first_config == second_config
    assert first_config["memory_profile"] == "MMU_FULL"
    assert first_config["cpu_count"] == 4
    assert first_config["build_options"]["CMAKE_C_FLAGS_RELEASE"] == "-O3 -DNDEBUG"
    assert "BHARAT_PLATFORM_FIRMWARE" not in first_config["build_options"]
    assert str(tmp_path) not in json.dumps(first_config)

    (tmp_path / "toolchain-two" / "x86_64-elf-clang.cmake").write_text(
        "set(CMAKE_SYSTEM_NAME Other)\n", encoding="utf-8"
    )
    changed_toolchain = comparison.build_configuration(_target(), second)
    assert changed_toolchain["toolchain"] != first_config["toolchain"]


def test_memory_profile_metadata_blocks_conflicting_generated_header(tmp_path):
    build_dir = tmp_path / "build"
    _write_build_metadata(build_dir, tmp_path / "toolchain")
    header = build_dir / "generated" / "include" / "bharat_config.h"
    header.write_text("#define BHARAT_ENABLE_MPU 1\n", encoding="utf-8")

    try:
        comparison.build_configuration(_target(), build_dir)
    except comparison.FootprintReportError as exc:
        assert "inconsistent" in str(exc)
    else:
        raise AssertionError("Conflicting generated memory profile was accepted")


def test_linker_resolution_uses_generated_build_selection(tmp_path, monkeypatch):
    build_dir = tmp_path / "build"
    build_dir.mkdir()
    (build_dir / "build.ninja").write_text(
        "  LINK_FLAGS = -nostdlib -fuse-ld=lld\n", encoding="utf-8"
    )
    linker = tmp_path / "ld.lld"
    linker.write_text("fixture linker\n", encoding="utf-8")
    observed = {}

    def fake_run(command, **_kwargs):
        observed["command"] = command
        return SimpleNamespace(returncode=0, stdout=f"{linker}\n", stderr="")

    monkeypatch.setattr(comparison.subprocess, "run", fake_run)
    resolved = comparison._resolve_linker(
        build_dir,
        {},
        {"path": "/usr/bin/clang"},
    )

    assert resolved == str(linker.resolve())
    assert observed["command"] == ["/usr/bin/clang", "-print-prog-name=ld.lld"]


def test_cli_report_only_is_deterministic_and_preserves_revision_provenance(tmp_path, capsys):
    baseline = tmp_path / "baseline.json"
    candidate = tmp_path / "candidate.json"
    _write_report(baseline, _measurement(), "base-revision")
    _write_report(candidate, _measurement(), "candidate-revision")
    args = ["--baseline", str(baseline), "--candidate", str(candidate), "--format", "json"]

    assert comparison.main(args) == 0
    first = capsys.readouterr().out
    assert comparison.main(args) == 0
    second = capsys.readouterr().out

    assert first == second
    result = json.loads(first)
    assert result["status"] == "REPORT_ONLY"
    assert result["comparison_status"] == "PASS"
    assert result["baseline_provenance"]["revision"] == "base-revision"
    assert result["candidate_provenance"]["revision"] == "candidate-revision"


def test_cli_threshold_exit_status_and_equality_boundary(tmp_path, capsys):
    baseline = tmp_path / "baseline.json"
    candidate = tmp_path / "candidate.json"
    _write_report(baseline, _measurement(), "base")
    candidate_measurement = _measurement()
    candidate_measurement["sections_breakdown"]["text_bytes"] = 35
    _write_report(candidate, candidate_measurement, "candidate")
    common = ["--baseline", str(baseline), "--candidate", str(candidate), "--format", "json"]

    assert comparison.main([*common, "--max-text-growth", "5"]) == 0
    assert json.loads(capsys.readouterr().out)["status"] == "PASS"
    assert comparison.main([*common, "--max-text-growth", "4"]) == 1
    assert json.loads(capsys.readouterr().out)["status"] == "FAIL"


def test_cli_missing_configuration_returns_blocked_exit_status(tmp_path, capsys):
    baseline = tmp_path / "baseline.json"
    candidate = tmp_path / "candidate.json"
    measurement = _measurement()
    measurement.pop("configuration")
    _write_report(baseline, measurement, "base")
    _write_report(candidate, _measurement(), "candidate")

    assert comparison.main(["--baseline", str(baseline), "--candidate", str(candidate)]) == 2
    assert "BLOCKED" in capsys.readouterr().out


def test_comparison_blocks_different_product_targets():
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _measurement()
    candidate = _measurement()
    candidate["configuration"]["target"] = "other-target"

    result = compare_footprint_measurements(baseline, candidate, max_text_growth=0)

    assert result["status"] == STATUS_BLOCKED
    assert any("configuration.target mismatch" in reason for reason in result["blocked"])
