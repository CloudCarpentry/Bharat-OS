import csv
from pathlib import Path
from typing import Optional

from tools.build.models import ResolvedTarget

FOOTPRINT_MATRIX = Path("delivery/configs/footprint/footprint_matrix.csv")


def _parse_memory_to_kb(memory: Optional[str]) -> Optional[int]:
    if not memory or not memory.strip():
        return None

    value = memory.strip().upper()
    try:
        if value.endswith("G"):
            num = int(value[:-1])
            kb_val = num * 1024 * 1024
        elif value.endswith("M"):
            num = int(value[:-1])
            kb_val = num * 1024
        elif value.endswith("K"):
            num = int(value[:-1])
            kb_val = num
        else:
            num = int(value)
            kb_val = num // 1024
    except ValueError:
        raise ValueError(f"Malformed memory value or unsupported unit: '{memory}'")

    if num <= 0:
        raise ValueError(f"Memory allocation must be positive, got: '{memory}'")

    if kb_val <= 0:
        raise ValueError(f"Memory allocation must be at least 1 KB, got: '{memory}'")

    return kb_val


def validate_footprint_contract(target: ResolvedTarget, repo_root: Path) -> None:
    if not target.footprint_profile:
        return

    matrix_path = repo_root / FOOTPRINT_MATRIX
    if not matrix_path.exists():
        raise ValueError(
            f"Target '{target.name}' has the footprint_profile '{target.footprint_profile}', "
            f"but {FOOTPRINT_MATRIX.as_posix()} is missing."
        )

    selected = None
    with open(matrix_path, "r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for row in reader:
            if row.get("profile_id") == target.footprint_profile:
                selected = row
                break

    if not selected:
        raise ValueError(
            f"Unknown footprint_profile '{target.footprint_profile}' for target '{target.name}'."
        )

    if selected.get("arch") != target.arch:
        raise ValueError(
            f"Footprint profile arch mismatch for target '{target.name}': "
            f"profile arch={selected.get('arch')} target arch={target.arch}."
        )

    run_memory_kb = _parse_memory_to_kb(target.run.memory if target.run else None)
    boot_min_ram_kb_str = selected.get("boot_min_ram_kb")
    required_boot_kb = int(boot_min_ram_kb_str) if boot_min_ram_kb_str else 0
    if run_memory_kb is not None and run_memory_kb < required_boot_kb:
        raise ValueError(
            f"Target '{target.name}' memory ({run_memory_kb} KB) is below boot minimum "
            f"({required_boot_kb} KB) for profile '{target.footprint_profile}'."
        )


def evaluate_target_footprint(
    target: ResolvedTarget,
    repo_root: Path,
    elf_path: Optional[Path] = None,
    map_path: Optional[Path] = None,
    board_regions: Optional[list[dict]] = None,
    mmio_regions: Optional[list[dict]] = None,
    strict: bool = False,
) -> dict:
    """Measure ELF/map footprint and validate against board regions & footprint matrix."""
    from tools.build.elf_measurement import (
        STATUS_BLOCKED,
        STATUS_NOT_VERIFIED,
        STATUS_REPORT_ONLY,
        attribute_kernel_memory,
        measure_elf_regions,
        validate_board_memory_regions,
    )

    if elf_path is None or not Path(elf_path).is_file():
        return {
            "status": STATUS_BLOCKED,
            "reason": f"Kernel ELF artifact missing: {elf_path}",
            "elf_measurement": None,
            "attribution": None,
            "region_validation": None,
        }

    measurement = measure_elf_regions(
        Path(elf_path),
        board_regions=board_regions,
        mmio_regions=mmio_regions,
    )
    attribution = attribute_kernel_memory(Path(elf_path), map_path=map_path)

    if board_regions:
        region_validation = validate_board_memory_regions(
            measurement,
            board_regions=board_regions,
            mmio_regions=mmio_regions,
            strict=strict,
        )
        status = region_validation["status"]
    else:
        ram_budget = (
            _parse_memory_to_kb(target.run.memory) * 1024
            if (target.run and target.run.memory and _parse_memory_to_kb(target.run.memory))
            else None
        )
        region_validation = {
            "status": STATUS_REPORT_ONLY if not strict else STATUS_NOT_VERIFIED,
            "strict": strict,
            "violations": [],
            "flash_budget_bytes": None,
            "ram_budget_bytes": ram_budget,
            "flash_used_bytes": measurement["flash_storage_bytes"],
            "ram_used_bytes": measurement["physically_occupied_ram_bytes"],
            "remaining_flash_bytes": None,
            "remaining_ram_bytes": (
                ram_budget - measurement["physically_occupied_ram_bytes"]
                if ram_budget is not None
                else None
            ),
        }
        status = region_validation["status"]

    return {
        "status": status,
        "elf_measurement": measurement,
        "attribution": attribution,
        "region_validation": region_validation,
    }
