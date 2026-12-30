import pytest
from pathlib import Path
from tools.build.footprint import FOOTPRINT_MATRIX, _parse_memory_to_kb, validate_footprint_contract
from tools.build.models import ResolvedTarget, RunConfig, UserspaceConfig, BuildConfig, KernelConfig, BootConfig, DtbConfig, PackageConfig

def test_parse_memory_to_kb():
    assert _parse_memory_to_kb(None) is None
    assert _parse_memory_to_kb("") is None
    assert _parse_memory_to_kb("   ") is None
    assert _parse_memory_to_kb("1G") == 1048576
    assert _parse_memory_to_kb("2g") == 2097152
    assert _parse_memory_to_kb("512M") == 524288
    assert _parse_memory_to_kb("1024m") == 1048576
    assert _parse_memory_to_kb("1024K") == 1024
    assert _parse_memory_to_kb("2048k") == 2048
    assert _parse_memory_to_kb("1048576") == 1024

    # Unrecognized formats and malformed
    with pytest.raises(ValueError, match="Malformed memory value or unsupported unit"):
        _parse_memory_to_kb("invalid")
    with pytest.raises(ValueError, match="Malformed memory value or unsupported unit"):
        _parse_memory_to_kb("10X")
    with pytest.raises(ValueError, match="Malformed memory value or unsupported unit"):
        _parse_memory_to_kb("1.5G")
    with pytest.raises(ValueError, match="Malformed memory value or unsupported unit"):
        _parse_memory_to_kb("1.5")

    # Negative values
    with pytest.raises(ValueError, match="Memory allocation must be positive"):
        _parse_memory_to_kb("-10G")
    with pytest.raises(ValueError, match="Memory allocation must be positive"):
        _parse_memory_to_kb("-512M")

    # Zero values
    with pytest.raises(ValueError, match="Memory allocation must be positive"):
        _parse_memory_to_kb("0")
    with pytest.raises(ValueError, match="Memory allocation must be positive"):
        _parse_memory_to_kb("0G")

    # Less than 1 KB
    with pytest.raises(ValueError, match="Memory allocation must be at least 1 KB"):
        _parse_memory_to_kb("512")

def create_mock_target(arch="arm64", memory="512M", footprint_profile="test_profile"):
    return ResolvedTarget(
        name="test_target",
        kind="qemu_target",
        arch=arch,
        board="test_board",
        device_profile="test_device",
        personality_profile="test_personality",
        execution_profile=None,
        userspace=UserspaceConfig(),
        build=BuildConfig(cmake_preset="test"),
        kernel=KernelConfig(canonical_elf="test.elf"),
        boot=BootConfig(protocol="raw", artifact_format="bin", dtb=DtbConfig(mode="qemu_generated")),
        package=PackageConfig(),
        run=RunConfig(backend="qemu", memory=memory),
        footprint_profile=footprint_profile
    )

def test_validate_footprint_contract(tmp_path):
    repo_root = tmp_path
    matrix_path = repo_root / FOOTPRINT_MATRIX
    matrix_path.parent.mkdir(parents=True)

    with open(matrix_path, "w") as f:
        f.write("profile_id,arch,boot_min_ram_kb\n")
        f.write("test_profile,arm64,262144\n") # 256M
        f.write("small_profile,arm64,65536\n") # 64M
        f.write("missing_boot_profile,arm64,\n")

    # Happy path
    target = create_mock_target(arch="arm64", memory="512M", footprint_profile="test_profile")
    validate_footprint_contract(target, repo_root)

    # Unknown profile
    target_unknown = create_mock_target(footprint_profile="unknown_profile")
    with pytest.raises(ValueError, match="Unknown footprint_profile 'unknown_profile'"):
        validate_footprint_contract(target_unknown, repo_root)

    # Arch mismatch
    target_arch = create_mock_target(arch="x86_64", footprint_profile="test_profile")
    with pytest.raises(ValueError, match="Footprint profile arch mismatch"):
        validate_footprint_contract(target_arch, repo_root)

    # Memory below boot minimum
    target_mem = create_mock_target(memory="128M", footprint_profile="test_profile")
    with pytest.raises(ValueError, match="is below boot minimum"):
        validate_footprint_contract(target_mem, repo_root)

    # A missing matrix must not look like a passed check
    with pytest.raises(ValueError, match="footprint_matrix.csv is missing"):
        validate_footprint_contract(target, tmp_path / "nonexistent")

    # No footprint profile on target
    target_no_profile = create_mock_target(footprint_profile=None)
    validate_footprint_contract(target_no_profile, repo_root)

    # Missing run config
    target_no_run = create_mock_target(footprint_profile="test_profile")
    target_no_run.run = None
    # No exception should be raised as run_memory_kb will be None
    validate_footprint_contract(target_no_run, repo_root)

    # Missing boot_min_ram_kb in matrix (defaults to 0)
    target_missing_boot = create_mock_target(footprint_profile="missing_boot_profile")
    validate_footprint_contract(target_missing_boot, repo_root)

    # Non-numeric boot_min_ram_kb raises ValueError
    with open(matrix_path, "a") as f:
        f.write("invalid_boot_profile,arm64,invalid_value\n")
    target_invalid_boot = create_mock_target(footprint_profile="invalid_boot_profile")
    with pytest.raises(ValueError):
        validate_footprint_contract(target_invalid_boot, repo_root)


def test_the_matrix_of_the_repository_is_found_and_enforced():
    repo_root = Path(__file__).resolve().parents[3]
    small = create_mock_target(arch="arm32", memory="1M", footprint_profile="micro_arm32")
    validate_footprint_contract(small, repo_root)
    small.run.memory = "128K"
    with pytest.raises(ValueError, match="is below boot minimum"):
        validate_footprint_contract(small, repo_root)


def _build_synthetic_elf(
    *,
    elf_class: int = 1,  # 1=ELF32, 2=ELF64
    machine: int = 243,  # EM_RISCV
    segments: list[tuple[int, int, int, int, int, int]] | None = None,  # (vaddr, paddr, filesz, memsz, flags, align)
    sections: list[tuple[str, int, int, int, int, int]] | None = None,  # (name, sh_type, sh_flags, addr, size, align)
) -> bytes:
    import struct

    segments = segments or []
    sections = sections or []

    # Build .shstrtab
    shstrtab = bytearray(b"\x00")
    name_offsets = {}
    for name, *_ in sections:
        if name not in name_offsets:
            name_offsets[name] = len(shstrtab)
            shstrtab.extend(name.encode("ascii") + b"\x00")
    shstr_name_off = len(shstrtab)
    shstrtab.extend(b".shstrtab\x00")

    ehdr_size = 52 if elf_class == 1 else 64
    phdr_size = 32 if elf_class == 1 else 56
    shdr_size = 40 if elf_class == 1 else 64

    phoff = ehdr_size if segments else 0
    data_start = ehdr_size + len(segments) * phdr_size

    # Reserve file payload for segments
    payload = bytearray()
    seg_offsets = []
    for _, _, filesz, _, _, _ in segments:
        seg_offsets.append(data_start + len(payload))
        payload.extend(b"\x00" * filesz)

    shstr_offset = data_start + len(payload)
    payload.extend(shstrtab)

    shnum = 1 + len(sections) + 1  # NULL + sections + .shstrtab
    shoff = data_start + len(payload)
    shstrndx = shnum - 1

    e_ident = bytearray(16)
    e_ident[0:4] = b"\x7fELF"
    e_ident[4] = elf_class
    e_ident[5] = 1  # ELFDATA2LSB
    e_ident[6] = 1  # EV_CURRENT

    if elf_class == 1:
        ehdr = struct.pack(
            "<16sHHIIIIIHHHHHH",
            bytes(e_ident),
            2,  # ET_EXEC
            machine,
            1,  # EV_CURRENT
            segments[0][0] if segments else 0,
            phoff,
            shoff,
            0,
            ehdr_size,
            phdr_size,
            len(segments),
            shdr_size,
            shnum,
            shstrndx,
        )
    else:
        ehdr = struct.pack(
            "<16sHHIQQQIHHHHHH",
            bytes(e_ident),
            2,
            machine,
            1,
            segments[0][0] if segments else 0,
            phoff,
            shoff,
            0,
            ehdr_size,
            phdr_size,
            len(segments),
            shdr_size,
            shnum,
            shstrndx,
        )

    phdrs = bytearray()
    for (vaddr, paddr, filesz, memsz, flags, align), f_off in zip(segments, seg_offsets):
        if elf_class == 1:
            phdrs.extend(struct.pack("<IIIIIIII", 1, f_off, vaddr, paddr, filesz, memsz, flags, align))
        else:
            phdrs.extend(struct.pack("<IIQQQQQQ", 1, flags, f_off, vaddr, paddr, filesz, memsz, align))

    shdrs = bytearray()
    # SHT_NULL
    shdrs.extend(b"\x00" * shdr_size)
    for name, sh_type, sh_flags, addr, size, align in sections:
        off = data_start if sh_type != 8 else 0
        if elf_class == 1:
            shdrs.extend(struct.pack("<IIIIIIIIII", name_offsets[name], sh_type, sh_flags, addr, off, size, 0, 0, align, 0))
        else:
            shdrs.extend(struct.pack("<IIQQQQIIQQ", name_offsets[name], sh_type, sh_flags, addr, off, size, 0, 0, align, 0))
    # .shstrtab
    if elf_class == 1:
        shdrs.extend(struct.pack("<IIIIIIIIII", shstr_name_off, 3, 0, 0, shstr_offset, len(shstrtab), 0, 0, 1, 0))
    else:
        shdrs.extend(struct.pack("<IIQQQQIIQQ", shstr_name_off, 3, 0, 0, shstr_offset, len(shstrtab), 0, 0, 1, 0))

    return bytes(ehdr) + bytes(phdrs) + bytes(payload) + bytes(shdrs)


def test_elf32_xip_and_bss_noload_measurement(tmp_path):
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        SHF_ALLOC,
        SHF_EXECINSTR,
        SHF_WRITE,
        SHT_NOBITS,
        STATUS_FAIL,
        STATUS_PASS,
        measure_elf_regions,
        validate_board_memory_regions,
    )

    # XIP flash [0x08000000, +128K], SRAM [0x20000000, +64K]
    # Segment 0: .text (4096B) + .rodata (1024B) in flash XIP, with 256B linker padding
    # Segment 1: .data (512B) LMA in flash, VMA in SRAM; .bss (2048B) + .noload_stack (4096B) in SRAM
    elf_bytes = _build_synthetic_elf(
        elf_class=1,
        machine=40,  # EM_ARM
        segments=[
            (0x08000000, 0x08000000, 5376, 5376, PF_R | PF_X, 4096),
            (0x20000000, 0x08001500, 512, 6656, PF_R | PF_W, 16),
        ],
        sections=[
            (".text", 1, SHF_ALLOC | SHF_EXECINSTR, 0x08000000, 4096, 4),
            (".rodata", 1, SHF_ALLOC, 0x08001000, 1024, 4),
            (".data", 1, SHF_ALLOC | SHF_WRITE, 0x20000000, 512, 4),
            (".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 0x20000200, 2048, 4),
            (".kstack", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 0x20000A00, 4096, 16),
        ],
    )
    elf_path = tmp_path / "kernel_xip.elf"
    elf_path.write_bytes(elf_bytes)

    regions = [
        {"name": "flash", "origin": 0x08000000, "length": 128 * 1024, "type": "flash"},
        {"name": "sram", "origin": 0x20000000, "length": 64 * 1024, "type": "sram"},
    ]
    mmio = [{"name": "uart", "origin": 0x40000000, "length": 0x1000}]

    m = measure_elf_regions(elf_path, board_regions=regions, mmio_regions=mmio)
    assert m["elf_class"] == "ELF32"
    assert m["xip_detected"] is True
    assert m["flash_storage_bytes"] == 5376 + 512
    assert m["physically_occupied_ram_bytes"] == 6656
    assert m["linker_padding_bytes"] == 256
    assert m["sections_breakdown"]["bss_bytes"] == 2048
    assert m["sections_breakdown"]["noload_other_bytes"] == 4096
    assert "observed_runtime_allocations" in m["unknown_requirements"]

    val = validate_board_memory_regions(m, board_regions=regions, mmio_regions=mmio, strict=True)
    assert val["status"] == STATUS_PASS
    assert val["remaining_flash_bytes"] == 128 * 1024 - (5376 + 512)
    assert val["remaining_ram_bytes"] == 64 * 1024 - 6656

    # Shrunk SRAM fails strictly
    tiny_regions = [
        {"name": "flash", "origin": 0x08000000, "length": 128 * 1024, "type": "flash"},
        {"name": "sram", "origin": 0x20000000, "length": 4096, "type": "sram"},
    ]
    val_fail = validate_board_memory_regions(m, board_regions=tiny_regions, mmio_regions=mmio, strict=True)
    assert val_fail["status"] == STATUS_FAIL
    assert any("exceeds board RAM budget" in v or "outside declared RAM" in v for v in val_fail["violations"])


def test_elf64_negative_and_overlap_cases(tmp_path):
    from tools.bench.elf_footprint import FootprintError
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        STATUS_BLOCKED,
        STATUS_FAIL,
        measure_elf_regions,
        validate_board_memory_regions,
    )
    from tools.build.footprint import evaluate_target_footprint

    # 1. Missing / truncated ELF
    missing = tmp_path / "missing.elf"
    with pytest.raises(FootprintError):
        measure_elf_regions(missing)

    target = create_mock_target(arch="x86_64", memory="64M", footprint_profile=None)
    blocked = evaluate_target_footprint(target, tmp_path, elf_path=missing)
    assert blocked["status"] == STATUS_BLOCKED

    trunc = tmp_path / "trunc.elf"
    trunc.write_bytes(b"\x7fELF\x02\x01\x01")
    with pytest.raises(FootprintError):
        measure_elf_regions(trunc)

    # 2. Overlapping PT_LOAD segments & MMIO overlap on ELF64
    overlap_elf = _build_synthetic_elf(
        elf_class=2,
        machine=62,  # EM_X86_64
        segments=[
            (0x100000, 0x100000, 4096, 4096, PF_R | PF_X, 4096),
            (0x100800, 0x100800, 4096, 4096, PF_R | PF_W, 4096),
        ],
    )
    overlap_path = tmp_path / "overlap.elf"
    overlap_path.write_bytes(overlap_elf)
    m = measure_elf_regions(overlap_path)
    assert len(m["overlapping_vaddr_segments"]) == 1
    regions = [{"name": "ram", "origin": 0x100000, "length": 0x10000, "type": "ram"}]
    mmio = [{"name": "lapic", "origin": 0x101000, "length": 0x1000}]
    val = validate_board_memory_regions(m, board_regions=regions, mmio_regions=mmio, strict=True)
    assert val["status"] == STATUS_FAIL
    assert any("overlapping virtual" in v for v in val["violations"])
    assert any("overlaps forbidden/MMIO" in v for v in val["violations"])


def test_footprint_regression_thresholds():
    from tools.build.elf_measurement import (
        STATUS_FAIL,
        STATUS_PASS,
        compare_footprint_measurements,
    )

    base = {
        "architecture": "riscv64",
        "packaged_file_bytes": 10000,
        "flash_storage_bytes": 8000,
        "physically_occupied_ram_bytes": 12000,
        "static_lower_bound_ram_bytes": 12000,
        "sections_breakdown": {
            "text_bytes": 6000,
            "rodata_bytes": 1000,
            "data_bytes": 2000,
            "bss_bytes": 4000,
        },
        "configured_reservations": {"per_cpu_storage_bytes": 4096},
        "configuration": {
            "board": "virt",
            "target": "riscv64-test",
            "memory_profile": "MMU_FULL",
            "personality_profile": "NATIVE",
            "cpu_count": 4,
            "compiler": "clang 18.1",
            "toolchain": "riscv64-elf-clang",
            "build_options": {"CMAKE_BUILD_TYPE": "Release"},
        },
        "revision": "baseline-sha",
    }
    cand_ok = {
        "architecture": "riscv64",
        "packaged_file_bytes": 10100,
        "flash_storage_bytes": 8050,
        "physically_occupied_ram_bytes": 12064,
        "static_lower_bound_ram_bytes": 12064,
        "sections_breakdown": {
            "text_bytes": 6064,
            "rodata_bytes": 1000,
            "data_bytes": 2000,
            "bss_bytes": 4000,
        },
        "configured_reservations": {"per_cpu_storage_bytes": 4096},
        "configuration": base["configuration"].copy(),
        "revision": "candidate-sha",
    }
    res_ok = compare_footprint_measurements(base, cand_ok, max_text_growth=128, max_bss_growth=0, max_per_cpu_growth=0)
    assert res_ok["status"] == STATUS_PASS
    assert res_ok["deltas"]["rodata_bytes"] == 0
    assert res_ok["deltas"]["data_bytes"] == 0
    assert res_ok["deltas"]["flash_storage_bytes"] == 50
    assert res_ok["deltas"]["physically_occupied_ram_bytes"] == 64
    assert res_ok["deltas"]["packaged_file_bytes"] == 100

    cand_bad = {
        "architecture": "riscv64",
        "packaged_file_bytes": 12000,
        "flash_storage_bytes": 9000,
        "physically_occupied_ram_bytes": 16000,
        "static_lower_bound_ram_bytes": 16000,
        "sections_breakdown": {
            "text_bytes": 7000,
            "rodata_bytes": 1000,
            "data_bytes": 2000,
            "bss_bytes": 6000,
        },
        "configured_reservations": {"per_cpu_storage_bytes": 8192},
        "configuration": base["configuration"].copy(),
    }
    res_bad = compare_footprint_measurements(base, cand_bad, max_text_growth=128, max_bss_growth=512, max_per_cpu_growth=0)
    assert res_bad["status"] == STATUS_FAIL
    assert len(res_bad["exceeded"]) == 3


def _comparison_measurement(**updates):
    measurement = {
        "architecture": "riscv64",
        "packaged_file_bytes": 10000,
        "flash_storage_bytes": 8000,
        "physically_occupied_ram_bytes": 12000,
        "static_lower_bound_ram_bytes": 13000,
        "sections_breakdown": {
            "text_bytes": 6000,
            "rodata_bytes": 1000,
            "data_bytes": 2000,
            "bss_bytes": 4000,
        },
        "configured_reservations": {"per_cpu_storage_bytes": 4096},
        "configuration": {
            "board": "virt",
            "target": "riscv64-test",
            "memory_profile": "MMU_FULL",
            "personality_profile": "NATIVE",
            "cpu_count": 4,
            "compiler": "clang 18.1",
            "toolchain": "riscv64-elf-clang",
            "build_options": {"CMAKE_BUILD_TYPE": "Release"},
        },
    }
    measurement.update(updates)
    return measurement


def test_footprint_comparison_identical_and_reduced_measurements():
    from tools.build.elf_measurement import STATUS_PASS, compare_footprint_measurements

    baseline = _comparison_measurement(revision="old-revision")
    identical = _comparison_measurement(revision="new-revision")
    same = compare_footprint_measurements(baseline, identical)
    assert same["status"] == STATUS_PASS
    assert all(value == 0 for value in same["deltas"].values())

    reduced = _comparison_measurement(
        packaged_file_bytes=9900,
        flash_storage_bytes=7900,
        physically_occupied_ram_bytes=11900,
        static_lower_bound_ram_bytes=12900,
        sections_breakdown={
            "text_bytes": 5900,
            "rodata_bytes": 900,
            "data_bytes": 1900,
            "bss_bytes": 3900,
        },
        configured_reservations={"per_cpu_storage_bytes": 4000},
    )
    result = compare_footprint_measurements(baseline, reduced)
    assert result["status"] == STATUS_PASS
    assert all(value < 0 for value in result["deltas"].values())


def test_footprint_comparison_blocks_missing_compatibility_metadata():
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _comparison_measurement()
    candidate = _comparison_measurement()
    baseline.pop("configuration")
    candidate.pop("configuration")
    result = compare_footprint_measurements(baseline, candidate, max_text_growth=0)
    assert result["status"] == STATUS_BLOCKED
    assert any("configuration metadata" in reason for reason in result["blocked"])


@pytest.mark.parametrize(
    ("side", "mutation"),
    [
        ("baseline", lambda report: report.pop("packaged_file_bytes")),
        ("candidate", lambda report: report["sections_breakdown"].pop("rodata_bytes")),
        ("baseline", lambda report: report.pop("sections_breakdown")),
        ("candidate", lambda report: report.pop("flash_storage_bytes")),
    ],
)
def test_footprint_comparison_blocks_missing_measurements(side, mutation):
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _comparison_measurement()
    candidate = _comparison_measurement()
    mutation(baseline if side == "baseline" else candidate)
    result = compare_footprint_measurements(
        baseline, candidate, max_text_growth=0
    )
    assert result["status"] == STATUS_BLOCKED
    assert result["deltas"]["text_bytes"] is None
    assert result["blocked"]


@pytest.mark.parametrize("value", [True, -1, 1.5, "12", None])
def test_footprint_comparison_blocks_malformed_or_negative_measurements(value):
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _comparison_measurement()
    candidate = _comparison_measurement()
    candidate["sections_breakdown"]["data_bytes"] = value
    result = compare_footprint_measurements(baseline, candidate, max_text_growth=0)
    assert result["status"] == STATUS_BLOCKED
    assert any("data_bytes" in reason for reason in result["blocked"])


def test_footprint_comparison_accepts_measured_zero():
    from tools.build.elf_measurement import STATUS_PASS, compare_footprint_measurements

    zero = _comparison_measurement(
        packaged_file_bytes=0,
        flash_storage_bytes=0,
        physically_occupied_ram_bytes=0,
        static_lower_bound_ram_bytes=0,
        sections_breakdown={
            "text_bytes": 0,
            "rodata_bytes": 0,
            "data_bytes": 0,
            "bss_bytes": 0,
        },
        configured_reservations={"per_cpu_storage_bytes": 0},
    )
    result = compare_footprint_measurements(zero, zero, max_per_cpu_growth=0)
    assert result["status"] == STATUS_PASS
    assert all(value == 0 for value in result["deltas"].values())


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("architecture", "arm64"),
        ("board", "other-board"),
        ("memory_profile", "MPU_ONLY"),
        ("personality_profile", "LINUX"),
        ("cpu_count", 8),
        ("compiler", "gcc 14"),
        ("toolchain", "other-toolchain"),
        ("build_options", {"CMAKE_BUILD_TYPE": "Debug"}),
    ],
)
def test_footprint_comparison_blocks_incompatible_configurations(field, value):
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _comparison_measurement()
    candidate = _comparison_measurement()
    if field == "architecture":
        candidate[field] = value
    else:
        candidate["configuration"][field] = value
    result = compare_footprint_measurements(baseline, candidate, max_text_growth=0)
    assert result["status"] == STATUS_BLOCKED
    assert result["blocked"]


def test_footprint_comparison_blocks_partial_config_and_missing_per_cpu_limit():
    from tools.build.elf_measurement import STATUS_BLOCKED, compare_footprint_measurements

    baseline = _comparison_measurement()
    candidate = _comparison_measurement()
    candidate.pop("configuration")
    incompatible = compare_footprint_measurements(baseline, candidate)
    assert incompatible["status"] == STATUS_BLOCKED
    assert any("configuration metadata" in reason for reason in incompatible["blocked"])

    baseline = _comparison_measurement(configuration={"board": "virt"})
    candidate = _comparison_measurement(configuration={"board": "virt"})
    incomplete = compare_footprint_measurements(baseline, candidate, max_text_growth=0)
    assert incomplete["status"] == STATUS_BLOCKED
    assert any("configuration.target" in reason for reason in incomplete["blocked"])

    baseline = _comparison_measurement(
        configured_reservations={"per_cpu_storage_bytes": None}
    )
    candidate = _comparison_measurement(
        configured_reservations={"per_cpu_storage_bytes": None}
    )
    unavailable = compare_footprint_measurements(
        baseline, candidate, max_per_cpu_growth=0
    )
    assert unavailable["status"] == STATUS_BLOCKED
    assert any("per_cpu_storage_bytes" in reason for reason in unavailable["blocked"])


def test_boot_memory_layout_3m_valid_and_negative_cases():
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        STATUS_FAIL,
        STATUS_PASS,
        measure_elf_regions,
        validate_board_memory_regions,
        validate_boot_memory_layout,
    )

    # 1. Valid 3 MiB RV32 MPU layout (riscv32_rtos_mpu_3m_headless)
    ok = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=3072 * 1024,
        kernel_start=0x80000000,
        kernel_size=1338404,
        init_module_start=0x80180000,
        init_module_size=124864,
        user_base=0x801C0000,
        user_size=0x100000,
        dtb_start=0x802FE000,
        dtb_size=0x2000,
        min_user_size=0x100000,
        min_stack_bytes=16384,
        available_stack_bytes=32768,
    )
    assert ok["status"] == STATUS_PASS
    assert ok["violations"] == []

    # 2. Overlapping kernel and DTB
    k_dtb = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=2048 * 1024,
        kernel_start=0x80000000,
        kernel_size=0x80000,
        user_base=0x80100000,
        user_size=0x80000,
        dtb_start=0x80000000,
        dtb_size=0x2000,
    )
    assert k_dtb["status"] == STATUS_FAIL
    assert any("kernel overlaps dtb" in v or "dtb overlaps kernel" in v for v in k_dtb["violations"])

    # 3. Overlapping application (MPU user window) and boot-module
    app_mod = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=3072 * 1024,
        kernel_start=0x80000000,
        kernel_size=0x140000,
        init_module_start=0x80180000,
        init_module_size=0x20000,
        user_base=0x80190000,
        user_size=0x100000,
    )
    assert app_mod["status"] == STATUS_FAIL
    assert any("init_module" in v and "mpu_user_window" in v for v in app_mod["violations"])

    # 4. User memory outside configured RAM (e.g. 0x80280000 + 1M in 3M RAM)
    oob = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=3072 * 1024,
        kernel_start=0x80000000,
        kernel_size=0x140000,
        user_base=0x80280000,
        user_size=0x100000,
    )
    assert oob["status"] == STATUS_FAIL
    assert any("outside RAM" in v for v in oob["violations"])

    # 5. Invalid MPU/PMP alignment
    align_bad = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=3072 * 1024,
        kernel_start=0x80000000,
        kernel_size=0x140000,
        user_base=0x801C1000,
        user_size=0x80000,
    )
    assert align_bad["status"] == STATUS_FAIL
    assert any("not aligned to granule" in v for v in align_bad["violations"])

    # 6. Reserved-memory violation + insufficient stack & app memory
    res_bad_layout = validate_boot_memory_layout(
        ram_origin=0x80000000,
        ram_size=3072 * 1024,
        kernel_start=0x80000000,
        kernel_size=0x140000,
        user_base=0x801C0000,
        user_size=0x40000,
        min_user_size=0x100000,
        min_stack_bytes=16384,
        available_stack_bytes=4096,
        reserved_regions=[{"name": "opensbi_fw", "origin": 0x80000000, "length": 0x20000}],
    )
    assert res_bad_layout["status"] == STATUS_FAIL
    assert any("reserved region" in v for v in res_bad_layout["violations"])
    assert any("below required minimum" in v for v in res_bad_layout["violations"])
    assert any("Available stack" in v for v in res_bad_layout["violations"])


def test_elf_segment_outside_executable_or_writable_board_region(tmp_path):
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        STATUS_FAIL,
        measure_elf_regions,
        validate_board_memory_regions,
    )

    # Writable segment placed inside read-only flash [0x08000000, +64K]
    elf_bytes = _build_synthetic_elf(
        elf_class=1,
        machine=40,
        segments=[(0x08000000, 0x08000000, 1024, 1024, PF_R | PF_W, 4)],
    )
    elf_path = tmp_path / "writable_in_flash.elf"
    elf_path.write_bytes(elf_bytes)
    m = measure_elf_regions(elf_path)
    regions = [
        {"name": "flash", "origin": 0x08000000, "length": 64 * 1024, "type": "flash"},
        {"name": "sram", "origin": 0x20000000, "length": 64 * 1024, "type": "sram"},
    ]
    val = validate_board_memory_regions(m, board_regions=regions, strict=True)
    assert val["status"] == STATUS_FAIL
    assert any("outside declared RAM" in v or "read-only flash" in v for v in val["violations"])


def test_complete_physical_memory_accounting_and_negative_cases(tmp_path):
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        STATUS_FAIL,
        STATUS_PASS,
        account_physical_memory,
        format_physical_memory_report,
        measure_elf_regions,
    )

    elf_bytes = _build_synthetic_elf(
        elf_class=1,
        machine=243,
        segments=[
            (0x80000000, 0x80000000, 0x70000, 0x70000, PF_R | PF_X, 0x1000),
            (0x80070000, 0x80070000, 0x1000, 0x60000, PF_R | PF_W, 0x1000),
        ],
    )
    elf_path = tmp_path / "rv32_kernel.elf"
    elf_path.write_bytes(elf_bytes)
    m = measure_elf_regions(elf_path)

    # Valid 2.5 MiB layout
    ok = account_physical_memory(
        ram_origin=0x80000000,
        ram_size=2560 * 1024,
        elf_report=m,
        boot_stack_bytes=16384,
        pmm_metadata_bytes=16384,
        kernel_heap_bytes=65536,
        user_base=0x80160000,
        user_size=0xE0000,
        user_granule=0x4000,
        dtb_start=0x8027E000,
        dtb_size=0x1200,
        dtb_reclaimable=True,
        init_module_start=0x80140000,
        init_module_size=0x1F000,
        boot_module_reclaimable=False,
        min_free_headroom_bytes=64 * 1024,
    )
    assert ok["status"] == STATUS_PASS
    assert ok["summary"]["reclaimable_boot_bytes"] == 0x1200
    assert ok["summary"]["free_ram_after_boot_bytes"] > ok["summary"]["free_ram_peak_bytes"]
    text = format_physical_memory_report(ok)
    assert "Physical RAM:" in text and "Status      : PASS" in text

    # Negative: 2 MiB overlap + insufficient headroom
    bad = account_physical_memory(
        ram_origin=0x80000000,
        ram_size=2048 * 1024,
        elf_report=m,
        user_base=0x80120000,
        user_size=0xE0000,
        user_granule=0x4000,
        dtb_start=0x80000000,
        dtb_size=0x1200,
        min_free_headroom_bytes=512 * 1024,
    )
    assert bad["status"] == STATUS_FAIL
    assert any("overlaps" in v for v in bad["violations"])
    assert any("below required headroom" in v for v in bad["violations"])

    # Negative: integer overflow
    from tools.bench.elf_footprint import FootprintError
    try:
        account_physical_memory(
            ram_origin=(1 << 64) - 0x1000,
            ram_size=0x2000,
            elf_report=m,
        )
        assert False, "Expected FootprintError on u64 overflow"
    except FootprintError as exc:
        assert "overflow" in str(exc)


def test_xip_application_image_validation_and_negative_cases(tmp_path):
    from tools.build.elf_measurement import (
        PF_R,
        PF_W,
        PF_X,
        STATUS_FAIL,
        STATUS_PASS,
        measure_elf_regions,
        validate_xip_application_image,
    )

    # Valid XIP app: .text/.rodata in Flash (0x20000000), .data/.bss in SRAM (0x80000000) with Flash LMA
    ok_elf = _build_synthetic_elf(
        elf_class=1,
        machine=243,
        segments=[
            (0x20000000, 0x20000000, 0x2000, 0x2000, PF_R | PF_X, 4),
            (0x20002000, 0x20002000, 0x400, 0x400, PF_R, 4),
            (0x80000000, 0x20002400, 0x100, 0x800, PF_R | PF_W, 4),
        ],
    )
    ok_path = tmp_path / "xip_app_ok.elf"
    ok_path.write_bytes(ok_elf)
    m_ok = measure_elf_regions(ok_path)
    m_ok["entry_point"] = 0x20000000
    res_ok = validate_xip_application_image(
        m_ok,
        flash_origin=0x20000000,
        flash_size=0x400000,
        sram_origin=0x80000000,
        sram_size=0x4000,
        max_mpu_regions=8,
        stack_bytes=4096,
    )
    assert res_ok["status"] == STATUS_PASS
    assert res_ok["copy_bytes"] == 0x100
    assert res_ok["sram_total_bytes"] == 0x800 + 4096
    assert res_ok["mpu_regions_required"] == 4

    # Negative: W^X violation + entry outside Flash + SRAM overflow + MPU region limit exceeded
    bad_elf = _build_synthetic_elf(
        elf_class=1,
        machine=243,
        segments=[
            (0x20000000, 0x20000000, 0x1000, 0x1000, PF_R | PF_W | PF_X, 0x1000),
            (0x80000000, 0x20001000, 0x2000, 0x8000, PF_R | PF_W, 0x1000),
        ],
    )
    bad_path = tmp_path / "xip_app_bad.elf"
    bad_path.write_bytes(bad_elf)
    m_bad = measure_elf_regions(bad_path)
    m_bad["entry_point"] = 0x80000000
    res_bad = validate_xip_application_image(
        m_bad,
        flash_origin=0x20000000,
        flash_size=0x400000,
        sram_origin=0x80000000,
        sram_size=0x4000,
        max_mpu_regions=2,
        stack_bytes=4096,
    )
    assert res_bad["status"] == STATUS_FAIL
    assert any("W^X" in v for v in res_bad["violations"])
    assert any("Entry point" in v for v in res_bad["violations"])
    assert any("SRAM demand" in v for v in res_bad["violations"])
    assert any("MPU/PMP regions" in v for v in res_bad["violations"])




