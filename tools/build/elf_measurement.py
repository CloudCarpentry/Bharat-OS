#!/usr/bin/env python3
"""Accurate ELF, linker-map, and board-region footprint measurement (BH-KDS-001C).

Reuses ``tools/bench/elf_footprint.py`` for ELF32/ELF64 parsing and
``tools/pack_resolver/artifacts.py`` for LLD linker-map parsing. Never creates
a competing ELF parser or silently estimates unknown runtime allocations.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.bench.elf_footprint import (  # noqa: E402
    FootprintError,
    SHF_ALLOC,
    SHF_EXECINSTR,
    SHF_WRITE,
    SHT_NOBITS,
    analyze_artifact,
)
from tools.pack_resolver.artifacts import ImageProblem, read_elf, read_map_sizes  # noqa: E402

# Explicit qualification & budget status constants
STATUS_PASS = "PASS"
STATUS_FAIL = "FAIL"
STATUS_BLOCKED = "BLOCKED"
STATUS_NOT_RUN = "NOT_RUN"
STATUS_NOT_VERIFIED = "NOT_VERIFIED"
STATUS_REPORT_ONLY = "REPORT_ONLY"

VALID_STATUSES = (
    STATUS_PASS,
    STATUS_FAIL,
    STATUS_BLOCKED,
    STATUS_NOT_RUN,
    STATUS_NOT_VERIFIED,
    STATUS_REPORT_ONLY,
)

PF_X = 0x1
PF_W = 0x2
PF_R = 0x4

UINT64_MAX = (1 << 64) - 1

# Ordered attribution rules for kernel memory-consumer inventory.
# Each tuple: (category_id, path_substrings, symbol_prefixes)
_CONSUMER_RULES: List[Tuple[str, Tuple[str, ...], Tuple[str, ...]]] = [
    ("per_cpu_storage", ("cpu_local.c",), ("g_cpu_locals",)),
    ("capability_metadata", ("core/kernel/src/cap/", "/cap/"), ("cap_", "cspace_")),
    ("process_tables", ("core/kernel/src/process/", "/process/"), ("proc_", "process_")),
    ("thread_tables", ("core/kernel/src/sched/thread", "thread.c"), ("thread_", "kthread_")),
    ("scheduler_structures", ("core/kernel/src/sched/", "/sched/"), ("sched_", "runqueue", "bh_sched")),
    ("interrupt_descriptors", ("/irq", "hal_interrupt", "gic", "plic", "apic", "nvic"), ("irq_", "intr_", "bh_irq")),
    ("kernel_stacks", ("multicore.c",), ("cpu_stacks", "kstack", "boot_stack", "irq_stack", "_stack", "g_per_core_stacks")),
    ("ipc_endpoints", ("core/kernel/src/ipc/", "/ipc/", "/urpc/"), ("ipc_", "urpc_", "endpoint_")),
    ("console_buffers", ("core/kernel/src/console/", "/console/"), ("console_", "klog_", "g_console")),
    ("trace_buffers", ("core/kernel/src/trace/", "/trace/"), ("trace_", "bh_fast_trace", "g_trace")),
    ("pmm_vmm_metadata", ("core/kernel/src/mm/", "/mm/", "slab", "mon_vm_state"), ("pmm_", "vmm_", "aspace_", "slab_", "mmu_", "g_mon_vm")),
    ("heap_reservations", (), ("kheap", "heap_")),
    ("personality_structures", ("core/personalities/", "/personalities/"), ("linux_", "android_", "posix_", "win_")),
    ("dma_hmem_structures", ("/dma", "/hmem", "iommu", "device_dma"), ("dma_", "hmem_", "iommu_")),
    ("drivers_and_services", ("core/drivers/", "core/services/", "/drivers/", "/services/"), ("drv_", "svc_", "devmgr_")),
    ("boot_and_fdt", ("boot.s", "boot_mode", "boot_events", "boot_psci", "bootstrap_launch", "fdt_parser", "discovery.c"), ("boot_", "fdt_")),
    ("test_support", ("k_test_support", "ktest_"), ("ktest_",)),
]


def _check_u64_add(base: int, size: int, label: str) -> int:
    if base < 0 or size < 0:
        raise FootprintError(f"{label}: negative address or size ({base}, {size})")
    total = base + size
    if total > UINT64_MAX:
        raise FootprintError(f"{label}: integer overflow ({base} + {size})")
    return total


def _merge_intervals(intervals: List[Tuple[int, int]]) -> int:
    """Return total unique bytes covered by non-negative [start, end) intervals."""
    non_empty = sorted((s, e) for s, e in intervals if e > s)
    if not non_empty:
        return 0
    total = 0
    cur_start, cur_end = non_empty[0]
    for start, end in non_empty[1:]:
        if start <= cur_end:
            if end > cur_end:
                cur_end = end
        else:
            total += cur_end - cur_start
            cur_start, cur_end = start, end
    total += cur_end - cur_start
    return total


def _find_overlapping_intervals(
    items: List[Tuple[int, int, str]],
) -> List[Dict[str, Any]]:
    """Detect overlapping [start, end) intervals and return diagnostic entries."""
    overlaps: List[Dict[str, Any]] = []
    ordered = sorted((s, e, label) for s, e, label in items if e > s)
    for idx in range(len(ordered) - 1):
        s1, e1, l1 = ordered[idx]
        for jdx in range(idx + 1, len(ordered)):
            s2, e2, l2 = ordered[jdx]
            if s2 >= e1:
                break
            overlaps.append(
                {
                    "first": l1,
                    "second": l2,
                    "overlap_start": s2,
                    "overlap_end": min(e1, e2),
                    "overlap_bytes": min(e1, e2) - s2,
                }
            )
    return overlaps


def _classify_region_for_addr(
    addr: int,
    size: int,
    regions: List[Dict[str, Any]],
) -> Optional[Dict[str, Any]]:
    if size <= 0:
        return None
    end = addr + size
    for reg in regions:
        r_start = int(reg["origin"])
        r_end = r_start + int(reg["length"])
        if addr >= r_start and end <= r_end:
            return reg
    return None


def measure_elf_regions(
    elf_path: Path,
    board_regions: Optional[List[Dict[str, Any]]] = None,
    mmio_regions: Optional[List[Dict[str, Any]]] = None,
    per_cpu_bytes: Optional[int] = None,
    kernel_stack_bytes: Optional[int] = None,
    heap_reservation_bytes: Optional[int] = None,
    boot_modules_bytes: Optional[int] = None,
    dma_reserved_bytes: Optional[int] = None,
    firmware_reserved_bytes: Optional[int] = None,
) -> Dict[str, Any]:
    """Measure ELF sections, PT_LOAD segments, XIP vs RAM, and padding.

    Distinguishes:
      1. packaged_file_bytes (actual ELF file size)
      2. flash_storage_bytes (non-volatile load image bytes)
      3. physically_occupied_ram_bytes (unique RAM bytes occupied by PT_LOAD)
      4. static_lower_bound_ram_bytes (RAM + boot modules if known)
      5. configured_reservations (explicitly measured/configured reservations)
      6. observed_runtime_allocations (always None in static measurement)
      7. unknown_requirements (list of unmeasured runtime categories)
    """
    elf_path = Path(elf_path)
    if not elf_path.exists():
        raise FootprintError(f"ELF artifact not found: {elf_path}")

    analysis = analyze_artifact(elf_path)
    load_segments = analysis["load_segments"]
    sections = analysis["sections"]
    metrics = analysis["metrics"]

    vaddr_items: List[Tuple[int, int, str]] = []
    paddr_items: List[Tuple[int, int, str]] = []
    for seg in load_segments:
        idx = seg["index"]
        _check_u64_add(seg["vaddr"], seg["memory_bytes"], f"PT_LOAD[{idx}].vaddr")
        _check_u64_add(seg["paddr"], seg["memory_bytes"], f"PT_LOAD[{idx}].paddr")
        if seg["memory_bytes"] > 0:
            vaddr_items.append((seg["vaddr"], seg["vaddr"] + seg["memory_bytes"], f"PT_LOAD[{idx}]"))
            paddr_items.append((seg["paddr"], seg["paddr"] + seg["memory_bytes"], f"PT_LOAD[{idx}]"))

    vaddr_overlaps = _find_overlapping_intervals(vaddr_items)
    paddr_overlaps = _find_overlapping_intervals(paddr_items)

    # Compute section totals without double-counting, including non-.bss NOBITS
    noload_other_bytes = 0
    rodata_all_bytes = 0
    text_all_bytes = 0
    data_all_bytes = 0
    bss_all_bytes = 0
    for sec in sections:
        if not sec["alloc"]:
            continue
        name = sec["name"]
        _check_u64_add(sec["addr"], sec["memory_bytes"], f"section {name}")
        if sec["nobits"]:
            if name == ".bss":
                bss_all_bytes += sec["memory_bytes"]
            else:
                noload_other_bytes += sec["memory_bytes"]
        elif sec["executable"]:
            text_all_bytes += sec["memory_bytes"]
        elif not sec["writable"]:
            rodata_all_bytes += sec["memory_bytes"]
        else:
            data_all_bytes += sec["memory_bytes"]

    # Unique deduplicated PT_LOAD memory & file spans
    dedup_vaddr_mem_bytes = _merge_intervals([(s, e) for s, e, _ in vaddr_items])
    dedup_paddr_file_bytes = _merge_intervals(
        [(seg["paddr"], seg["paddr"] + seg["file_bytes"]) for seg in load_segments if seg["file_bytes"] > 0]
    )

    # Linker padding inside PT_LOAD segments = unique PT_LOAD memory - alloc sections memory
    # (clamped at 0 if overlapping segments exist)
    alloc_mem = metrics["alloc_section_memory_bytes"]
    linker_padding_bytes = max(0, dedup_vaddr_mem_bytes - alloc_mem)

    # XIP vs RAM-loaded accounting
    flash_intervals: List[Tuple[int, int]] = []
    ram_intervals: List[Tuple[int, int]] = []
    xip_detected = False

    if board_regions:
        flash_regs = [r for r in board_regions if str(r.get("type", "")).lower() in ("flash", "rom", "xip")]
        ram_regs = [r for r in board_regions if str(r.get("type", "")).lower() in ("sram", "ram", "dram", "ocram")]
        for seg in load_segments:
            if seg["file_bytes"] > 0:
                f_reg = _classify_region_for_addr(seg["paddr"], seg["file_bytes"], flash_regs)
                if f_reg is not None:
                    flash_intervals.append((seg["paddr"], seg["paddr"] + seg["file_bytes"]))
            if seg["memory_bytes"] > 0:
                v_in_flash = _classify_region_for_addr(seg["vaddr"], seg["memory_bytes"], flash_regs)
                v_in_ram = _classify_region_for_addr(seg["vaddr"], seg["memory_bytes"], ram_regs)
                if v_in_flash is not None and not (seg["flags"] & PF_W):
                    xip_detected = True
                elif v_in_ram is not None or v_in_flash is None:
                    ram_intervals.append((seg["vaddr"], seg["vaddr"] + seg["memory_bytes"]))
        flash_storage_bytes = _merge_intervals(flash_intervals) if flash_intervals else dedup_paddr_file_bytes
        physically_occupied_ram_bytes = _merge_intervals(ram_intervals)
    else:
        flash_storage_bytes = dedup_paddr_file_bytes
        physically_occupied_ram_bytes = dedup_vaddr_mem_bytes

    static_lower_bound_ram_bytes = physically_occupied_ram_bytes + (boot_modules_bytes or 0)

    configured_reservations = {
        "per_cpu_storage_bytes": per_cpu_bytes,
        "kernel_stack_bytes": kernel_stack_bytes,
        "heap_reservation_bytes": heap_reservation_bytes,
        "boot_modules_bytes": boot_modules_bytes,
        "dma_reserved_bytes": dma_reserved_bytes,
        "firmware_reserved_bytes": firmware_reserved_bytes,
    }
    unknown_requirements = [
        k for k, v in configured_reservations.items() if v is None
    ]
    unknown_requirements.append("observed_runtime_allocations")

    return {
        "artifact": str(elf_path),
        "sha256": analysis["sha256"],
        "architecture": analysis["architecture"],
        "elf_class": analysis["elf_class_name"],
        "entry_point": analysis["entry_point"],
        "xip_detected": xip_detected,
        "packaged_file_bytes": analysis["file_size_bytes"],
        "flash_storage_bytes": flash_storage_bytes,
        "physically_occupied_ram_bytes": physically_occupied_ram_bytes,
        "static_lower_bound_ram_bytes": static_lower_bound_ram_bytes,
        "linker_padding_bytes": linker_padding_bytes,
        "sections_breakdown": {
            "text_bytes": text_all_bytes,
            "rodata_bytes": rodata_all_bytes,
            "data_bytes": data_all_bytes,
            "bss_bytes": bss_all_bytes,
            "noload_other_bytes": noload_other_bytes,
            "alloc_section_file_bytes": metrics["alloc_section_file_bytes"],
            "alloc_section_memory_bytes": alloc_mem,
        },
        "load_segments": load_segments,
        "overlapping_vaddr_segments": vaddr_overlaps,
        "overlapping_paddr_segments": paddr_overlaps,
        "configured_reservations": configured_reservations,
        "observed_runtime_allocations": None,
        "unknown_requirements": unknown_requirements,
        "warnings": analysis["warnings"],
    }


def _classify_consumer(object_label: str, symbol_name: Optional[str] = None) -> str:
    low_obj = object_label.lower()
    low_sym = (symbol_name or "").lower()
    for category, path_hints, sym_prefixes in _CONSUMER_RULES:
        if any(hint in low_obj for hint in path_hints):
            return category
        if low_sym and any(low_sym.startswith(pref) or pref in low_sym for pref in sym_prefixes):
            return category
    return "unattributed"


def attribute_kernel_memory(
    elf_path: Path,
    map_path: Optional[Path] = None,
    top_n: int = 10,
) -> Dict[str, Any]:
    """Attribute kernel static file and RAM consumption to kernel subsystems.

    Uses ``tools/pack_resolver/artifacts.py`` ELF & LLD map parsers.
    """
    elf_path = Path(elf_path)
    if not elf_path.exists():
        raise FootprintError(f"ELF artifact not found: {elf_path}")

    try:
        elf = read_elf(elf_path.read_bytes(), str(elf_path))
    except ImageProblem as exc:
        raise FootprintError(str(exc)) from exc

    total_file = sum(stored for stored, _ in elf.sections.values())
    total_ram = sum(stored + cleared for stored, cleared in elf.sections.values())

    categories: Dict[str, Dict[str, int]] = {
        cat: {"file_bytes": 0, "ram_bytes": 0}
        for cat, _, _ in _CONSUMER_RULES
    }
    categories["unattributed"] = {"file_bytes": 0, "ram_bytes": 0}

    map_used = False
    symbol_count = 0
    if map_path is not None and Path(map_path).exists():
        map_text = Path(map_path).read_text(encoding="utf-8", errors="replace")
        objects, symbols = read_map_sizes(map_text, elf.sections)
        map_used = True
        symbol_count = len(symbols)
        attributed_file = 0
        attributed_ram = 0
        for obj_label, (in_file, in_ram) in objects.items():
            cat = _classify_consumer(obj_label)
            categories[cat]["file_bytes"] += in_file
            categories[cat]["ram_bytes"] += in_ram
            attributed_file += in_file
            attributed_ram += in_ram
        # Remainder (linker-generated sections/padding) goes to unattributed
        rem_file = max(0, total_file - attributed_file)
        rem_ram = max(0, total_ram - attributed_ram)
        categories["unattributed"]["file_bytes"] += rem_file
        categories["unattributed"]["ram_bytes"] += rem_ram
    else:
        categories["unattributed"]["file_bytes"] = total_file
        categories["unattributed"]["ram_bytes"] = total_ram

    ranked = []
    for cat, vals in categories.items():
        ram_b = vals["ram_bytes"]
        file_b = vals["file_bytes"]
        if ram_b == 0 and file_b == 0:
            continue
        ranked.append(
            {
                "category": cat,
                "ram_bytes": ram_b,
                "file_bytes": file_b,
                "ram_percent": round(ram_b * 100.0 / total_ram, 2) if total_ram > 0 else 0.0,
                "file_percent": round(file_b * 100.0 / total_file, 2) if total_file > 0 else 0.0,
            }
        )
    ranked.sort(key=lambda item: (-item["ram_bytes"], -item["file_bytes"], item["category"]))

    return {
        "map_path": str(map_path) if map_used else None,
        "map_used": map_used,
        "symbol_count": symbol_count,
        "total_section_file_bytes": total_file,
        "total_section_ram_bytes": total_ram,
        "top_consumers": ranked[:top_n],
        "all_consumers": ranked,
    }


def validate_board_memory_regions(
    measurement: Dict[str, Any],
    board_regions: List[Dict[str, Any]],
    mmio_regions: Optional[List[Dict[str, Any]]] = None,
    strict: bool = True,
) -> Dict[str, Any]:
    """Validate measured ELF PT_LOAD segments against physical board memory regions."""
    if not board_regions:
        return {
            "status": STATUS_NOT_VERIFIED,
            "strict": strict,
            "violations": ["No board memory regions provided for validation."],
            "flash_budget_bytes": None,
            "ram_budget_bytes": None,
            "flash_used_bytes": measurement["flash_storage_bytes"],
            "ram_used_bytes": measurement["physically_occupied_ram_bytes"],
            "remaining_flash_bytes": None,
            "remaining_ram_bytes": None,
        }

    violations: List[str] = []
    if measurement.get("overlapping_vaddr_segments"):
        violations.append("ELF contains overlapping virtual PT_LOAD segments.")
    if measurement.get("overlapping_paddr_segments"):
        violations.append("ELF contains overlapping physical PT_LOAD segments.")

    flash_regs = [r for r in board_regions if str(r.get("type", "")).lower() in ("flash", "rom", "xip")]
    ram_regs = [r for r in board_regions if str(r.get("type", "")).lower() in ("sram", "ram", "dram", "ocram")]
    reserved_regs = [r for r in board_regions if str(r.get("type", "")).lower() in ("reserved", "forbidden")]

    flash_budget = sum(int(r["length"]) for r in flash_regs) if flash_regs else None
    ram_budget = sum(int(r["length"]) for r in ram_regs) if ram_regs else None

    forbidden = list(reserved_regs)
    if mmio_regions:
        forbidden.extend(mmio_regions)

    for seg in measurement["load_segments"]:
        idx = seg["index"]
        if seg["memory_bytes"] <= 0:
            continue
        v_start = seg["vaddr"]
        v_end = v_start + seg["memory_bytes"]
        p_start = seg["paddr"]
        p_end = p_start + seg["file_bytes"]

        # Check MMIO / forbidden overlaps
        for forb in forbidden:
            f_start = int(forb["origin"])
            f_end = f_start + int(forb["length"])
            if v_start < f_end and v_end > f_start:
                violations.append(
                    f"PT_LOAD[{idx}] vaddr [0x{v_start:x}, 0x{v_end:x}) overlaps forbidden/MMIO region "
                    f"'{forb.get('name', 'unknown')}' [0x{f_start:x}, 0x{f_end:x})"
                )
            if seg["file_bytes"] > 0 and p_start < f_end and p_end > f_start:
                violations.append(
                    f"PT_LOAD[{idx}] paddr [0x{p_start:x}, 0x{p_end:x}) overlaps forbidden/MMIO region "
                    f"'{forb.get('name', 'unknown')}' [0x{f_start:x}, 0x{f_end:x})"
                )

        # Check segment containment in declared RAM or Flash regions
        v_in_ram = _classify_region_for_addr(v_start, seg["memory_bytes"], ram_regs)
        v_in_flash = _classify_region_for_addr(v_start, seg["memory_bytes"], flash_regs)
        if v_in_ram is None and (v_in_flash is None or (seg["flags"] & PF_W)):
            violations.append(
                f"PT_LOAD[{idx}] vaddr [0x{v_start:x}, 0x{v_end:x}) is outside declared RAM regions "
                f"(or writable segment in read-only flash)."
            )

        if seg["file_bytes"] > 0 and flash_regs:
            p_in_flash = _classify_region_for_addr(p_start, seg["file_bytes"], flash_regs)
            p_in_ram = _classify_region_for_addr(p_start, seg["file_bytes"], ram_regs)
            if p_in_flash is None and p_in_ram is None:
                violations.append(
                    f"PT_LOAD[{idx}] paddr [0x{p_start:x}, 0x{p_end:x}) is outside declared flash/RAM regions."
                )

    flash_used = measurement["flash_storage_bytes"]
    ram_used = measurement["physically_occupied_ram_bytes"]

    if flash_budget is not None and flash_used > flash_budget:
        violations.append(
            f"Flash usage {flash_used} bytes exceeds board flash budget {flash_budget} bytes."
        )
    if ram_budget is not None and ram_used > ram_budget:
        violations.append(
            f"Static RAM usage {ram_used} bytes exceeds board RAM budget {ram_budget} bytes."
        )

    if violations:
        status = STATUS_FAIL if strict else STATUS_REPORT_ONLY
    else:
        status = STATUS_PASS if strict else STATUS_REPORT_ONLY

    return {
        "status": status,
        "strict": strict,
        "violations": violations,
        "flash_budget_bytes": flash_budget,
        "ram_budget_bytes": ram_budget,
        "flash_used_bytes": flash_used,
        "ram_used_bytes": ram_used,
        "remaining_flash_bytes": (flash_budget - flash_used) if flash_budget is not None else None,
        "remaining_ram_bytes": (ram_budget - ram_used) if ram_budget is not None else None,
    }


def compare_footprint_measurements(
    baseline: Dict[str, Any],
    candidate: Dict[str, Any],
    max_text_growth: Optional[int] = None,
    max_bss_growth: Optional[int] = None,
    max_per_cpu_growth: Optional[int] = None,
    max_packaged_growth: Optional[int] = None,
    max_ram_growth: Optional[int] = None,
) -> Dict[str, Any]:
    """Compare measured footprints; incomplete or incomparable evidence is BLOCKED."""
    metric_fields = {
        "text_bytes": ("sections_breakdown", "text_bytes"),
        "rodata_bytes": ("sections_breakdown", "rodata_bytes"),
        "data_bytes": ("sections_breakdown", "data_bytes"),
        "bss_bytes": ("sections_breakdown", "bss_bytes"),
        "packaged_file_bytes": (None, "packaged_file_bytes"),
        "flash_storage_bytes": (None, "flash_storage_bytes"),
        "physically_occupied_ram_bytes": (None, "physically_occupied_ram_bytes"),
        "static_lower_bound_ram_bytes": (None, "static_lower_bound_ram_bytes"),
    }
    blocked: List[str] = []
    measurements = {"baseline": baseline, "candidate": candidate}

    def read_size(report_name: str, report: Dict[str, Any], section: Optional[str], field: str):
        source = report
        if section is not None:
            source = report.get(section)
            if not isinstance(source, dict):
                blocked.append(f"{report_name}.{section} is missing or malformed")
                return None
        if field not in source:
            blocked.append(f"{report_name}.{section + '.' if section else ''}{field} is missing")
            return None
        value = source[field]
        if isinstance(value, bool) or not isinstance(value, int) or value < 0:
            blocked.append(
                f"{report_name}.{section + '.' if section else ''}{field} "
                "must be a non-negative integer"
            )
            return None
        return value

    for report_name, report in measurements.items():
        if not isinstance(report, dict):
            blocked.append(f"{report_name} measurement must be an object")
            continue
        architecture = report.get("architecture")
        if not isinstance(architecture, str) or not architecture.strip():
            blocked.append(f"{report_name}.architecture is missing or malformed")
        for section, field in metric_fields.values():
            read_size(report_name, report, section, field)

        reservations = report.get("configured_reservations")
        if not isinstance(reservations, dict):
            blocked.append(f"{report_name}.configured_reservations is missing or malformed")
        elif "per_cpu_storage_bytes" in reservations:
            cpu_bytes = reservations["per_cpu_storage_bytes"]
            if cpu_bytes is not None and (
                isinstance(cpu_bytes, bool) or not isinstance(cpu_bytes, int) or cpu_bytes < 0
            ):
                blocked.append(
                    f"{report_name}.configured_reservations.per_cpu_storage_bytes "
                    "must be null or a non-negative integer"
                )

    if isinstance(baseline, dict) and isinstance(candidate, dict):
        baseline_arch = baseline.get("architecture")
        candidate_arch = candidate.get("architecture")
        if (
            isinstance(baseline_arch, str)
            and isinstance(candidate_arch, str)
            and baseline_arch.strip().casefold() != candidate_arch.strip().casefold()
        ):
            blocked.append(
                f"architecture mismatch: {baseline_arch!r} != {candidate_arch!r}"
            )

        baseline_config = baseline.get("configuration")
        candidate_config = candidate.get("configuration")
        if not isinstance(baseline_config, dict) or not isinstance(candidate_config, dict):
            blocked.append("configuration metadata must be present as an object in both reports")
        else:
            compatible_fields = (
                "board",
                "target",
                "memory_profile",
                "personality_profile",
                "cpu_count",
                "compiler",
                "toolchain",
                "build_options",
            )
            for field in compatible_fields:
                baseline_has = field in baseline_config
                candidate_has = field in candidate_config
                if not baseline_has or not candidate_has:
                    blocked.append(f"configuration.{field} is missing from one or both reports")
                    continue
                baseline_value = baseline_config[field]
                candidate_value = candidate_config[field]
                if baseline_value is None or candidate_value is None:
                    blocked.append(f"configuration.{field} is unavailable")
                elif field in (
                    "board",
                    "target",
                    "memory_profile",
                    "personality_profile",
                    "compiler",
                    "toolchain",
                ) and any(
                    not isinstance(value, str) or not value.strip()
                    for value in (baseline_value, candidate_value)
                ):
                    blocked.append(f"configuration.{field} is unavailable")
                elif field == "cpu_count" and any(
                    isinstance(value, bool) or not isinstance(value, int) or value < 1
                    for value in (baseline_value, candidate_value)
                ):
                    blocked.append("configuration.cpu_count must be a positive integer")
                elif field == "build_options" and (
                    not isinstance(baseline_value, dict)
                    or not isinstance(candidate_value, dict)
                ):
                    blocked.append("configuration.build_options must be an object")
                elif baseline_value != candidate_value:
                    blocked.append(
                        f"configuration.{field} mismatch: "
                        f"{baseline_value!r} != {candidate_value!r}"
                    )

    thresholds = {
        "max_text_growth": max_text_growth,
        "max_bss_growth": max_bss_growth,
        "max_per_cpu_growth": max_per_cpu_growth,
        "max_packaged_growth": max_packaged_growth,
        "max_ram_growth": max_ram_growth,
    }
    for name, value in thresholds.items():
        if value is not None and (
            isinstance(value, bool) or not isinstance(value, int) or value < 0
        ):
            blocked.append(f"{name} must be a non-negative integer")

    per_cpu_values = []
    for report_name, report in measurements.items():
        reservations = report.get("configured_reservations") if isinstance(report, dict) else None
        value = reservations.get("per_cpu_storage_bytes") if isinstance(reservations, dict) else None
        per_cpu_values.append(value)
    if max_per_cpu_growth is not None and any(value is None for value in per_cpu_values):
        blocked.append("per_cpu_storage_bytes is unavailable with a configured growth limit")

    if blocked:
        return {
            "status": STATUS_BLOCKED,
            "deltas": {
                "text_bytes": None,
                "rodata_bytes": None,
                "data_bytes": None,
                "bss_bytes": None,
                "per_cpu_storage_bytes": None,
                "flash_storage_bytes": None,
                "physically_occupied_ram_bytes": None,
                "static_lower_bound_ram_bytes": None,
                "packaged_file_bytes": None,
            },
            "exceeded": [],
            "blocked": blocked,
        }

    base_values = {}
    candidate_values = {}
    for metric, (section, field) in metric_fields.items():
        base_values[metric] = (
            baseline[section][field] if section is not None else baseline[field]
        )
        candidate_values[metric] = (
            candidate[section][field] if section is not None else candidate[field]
        )
    base_values["per_cpu_storage_bytes"], candidate_values["per_cpu_storage_bytes"] = per_cpu_values

    deltas = {
        metric: candidate_values[metric] - base_values[metric]
        for metric in metric_fields
    }
    deltas["per_cpu_storage_bytes"] = (
        candidate_values["per_cpu_storage_bytes"] - base_values["per_cpu_storage_bytes"]
        if candidate_values["per_cpu_storage_bytes"] is not None
        else None
    )

    exceeded: List[str] = []
    if max_text_growth is not None and deltas["text_bytes"] > max_text_growth:
        exceeded.append(f"text_bytes growth {deltas['text_bytes']} > {max_text_growth}")
    if max_bss_growth is not None and deltas["bss_bytes"] > max_bss_growth:
        exceeded.append(f"bss_bytes growth {deltas['bss_bytes']} > {max_bss_growth}")
    if max_packaged_growth is not None and deltas["packaged_file_bytes"] > max_packaged_growth:
        exceeded.append(f"packaged_file_bytes growth {deltas['packaged_file_bytes']} > {max_packaged_growth}")
    if max_ram_growth is not None and deltas["static_lower_bound_ram_bytes"] > max_ram_growth:
        exceeded.append(f"static_lower_bound_ram_bytes growth {deltas['static_lower_bound_ram_bytes']} > {max_ram_growth}")
    if max_per_cpu_growth is not None:
        if deltas["per_cpu_storage_bytes"] is None:
            exceeded.append("per_cpu_storage_bytes not measured")
        elif deltas["per_cpu_storage_bytes"] > max_per_cpu_growth:
            exceeded.append(f"per_cpu_storage_bytes growth {deltas['per_cpu_storage_bytes']} > {max_per_cpu_growth}")

    return {
        "status": STATUS_FAIL if exceeded else STATUS_PASS,
        "deltas": deltas,
        "exceeded": exceeded,
        "blocked": [],
    }


def validate_boot_memory_layout(
    *,
    ram_origin: int,
    ram_size: int,
    kernel_start: int,
    kernel_size: int,
    user_base: int,
    user_size: int,
    user_granule: int = 0x10000,
    min_user_size: int = 0,
    dtb_start: Optional[int] = None,
    dtb_size: int = 0,
    init_module_start: Optional[int] = None,
    init_module_size: int = 0,
    reserved_regions: Optional[List[Dict[str, Any]]] = None,
    min_stack_bytes: int = 0,
    available_stack_bytes: Optional[int] = None,
) -> Dict[str, Any]:
    """Validate physical boot-memory layout for compact embedded/MPU targets."""
    violations: List[str] = []
    ram_end = _check_u64_add(ram_origin, ram_size, "ram")

    if user_granule <= 0 or (user_granule & (user_granule - 1)) != 0:
        violations.append(f"Invalid MPU granule size: {user_granule}")
    else:
        if user_base % user_granule != 0:
            violations.append(
                f"MPU user_base 0x{user_base:x} is not aligned to granule 0x{user_granule:x}"
            )
        if user_size % user_granule != 0:
            violations.append(
                f"MPU user_size 0x{user_size:x} is not a multiple of granule 0x{user_granule:x}"
            )

    if user_size < min_user_size:
        violations.append(
            f"MPU user_size {user_size} bytes is below required minimum {min_user_size} bytes"
        )
    if available_stack_bytes is not None and available_stack_bytes < min_stack_bytes:
        violations.append(
            f"Available stack {available_stack_bytes} bytes is below required {min_stack_bytes} bytes"
        )

    named_regions: List[Tuple[int, int, str]] = [
        (kernel_start, _check_u64_add(kernel_start, kernel_size, "kernel"), "kernel"),
        (user_base, _check_u64_add(user_base, user_size, "mpu_user_window"), "mpu_user_window"),
    ]
    if dtb_start is not None and dtb_size > 0:
        named_regions.append((dtb_start, _check_u64_add(dtb_start, dtb_size, "dtb"), "dtb"))
    if init_module_start is not None and init_module_size > 0:
        named_regions.append(
            (init_module_start, _check_u64_add(init_module_start, init_module_size, "init_module"), "init_module")
        )

    for start, end, label in named_regions:
        if start < ram_origin or end > ram_end:
            violations.append(
                f"{label} [0x{start:x}, 0x{end:x}) lies outside RAM [0x{ram_origin:x}, 0x{ram_end:x})"
            )

    for ov in _find_overlapping_intervals(named_regions):
        violations.append(
            f"{ov['first']} overlaps {ov['second']} at [0x{ov['overlap_start']:x}, 0x{ov['overlap_end']:x})"
        )

    for res in reserved_regions or []:
        r_start = int(res["origin"])
        r_end = _check_u64_add(r_start, int(res["length"]), f"reserved:{res.get('name', 'unknown')}")
        for start, end, label in named_regions:
            if start < r_end and end > r_start:
                violations.append(
                    f"{label} [0x{start:x}, 0x{end:x}) overlaps reserved region '{res.get('name', 'unknown')}' [0x{r_start:x}, 0x{r_end:x})"
                )

    return {
        "status": STATUS_FAIL if violations else STATUS_PASS,
        "violations": violations,
        "ram_origin": ram_origin,
        "ram_end": ram_end,
    }


def account_physical_memory(
    *,
    ram_origin: int,
    ram_size: int,
    elf_report: Dict[str, Any],
    boot_stack_bytes: int = 0,
    pmm_metadata_bytes: int = 0,
    kernel_heap_bytes: int = 0,
    user_base: Optional[int] = None,
    user_size: int = 0,
    user_granule: int = 0x4000,
    dtb_start: Optional[int] = None,
    dtb_size: int = 0,
    dtb_reclaimable: bool = True,
    init_module_start: Optional[int] = None,
    init_module_size: int = 0,
    boot_module_reclaimable: bool = False,
    min_free_headroom_bytes: int = 0,
    reserved_regions: Optional[List[Dict[str, Any]]] = None,
) -> Dict[str, Any]:
    """Produce complete physical RAM accounting from an ELF report and boot layout."""
    violations: List[str] = []
    ram_end = _check_u64_add(ram_origin, ram_size, "ram")

    sections = elf_report.get("sections", {})
    load_segments = elf_report.get("load_segments", [])
    ram_segments = [
        seg for seg in load_segments
        if seg.get("paddr", 0) >= ram_origin and seg.get("paddr", 0) < ram_end
    ]
    if ram_segments:
        kernel_start = min(int(seg["paddr"]) for seg in ram_segments)
        kernel_end = max(_check_u64_add(int(seg["paddr"]), int(seg["memory_bytes"]), "kernel_seg") for seg in ram_segments)
    else:
        kernel_start = ram_origin
        kernel_end = ram_origin

    kernel_span_bytes = max(0, kernel_end - kernel_start)
    text_bytes = int(sections.get("text_bytes", 0))
    rodata_bytes = int(sections.get("rodata_bytes", 0))
    data_bytes = int(sections.get("data_bytes", 0))
    bss_bytes = int(sections.get("bss_bytes", 0))
    pstore_bytes = int(sections.get("pstore_bytes", 0))
    padding_bytes = int(elf_report.get("alignment_padding_bytes", 0))

    for label, val in [
        ("boot_stack_bytes", boot_stack_bytes),
        ("pmm_metadata_bytes", pmm_metadata_bytes),
        ("kernel_heap_bytes", kernel_heap_bytes),
        ("user_size", user_size),
        ("dtb_size", dtb_size),
        ("init_module_size", init_module_size),
        ("min_free_headroom_bytes", min_free_headroom_bytes),
    ]:
        if val < 0:
            violations.append(f"Negative size for {label}: {val}")

    named_regions: List[Tuple[int, int, str]] = []
    if kernel_span_bytes > 0:
        named_regions.append((kernel_start, kernel_end, "kernel"))
    if user_base is not None and user_size > 0:
        if user_granule <= 0 or (user_granule & (user_granule - 1)) != 0:
            violations.append(f"Invalid MPU granule size: {user_granule}")
        else:
            if user_base % user_granule != 0:
                violations.append(f"MPU user_base 0x{user_base:x} not aligned to 0x{user_granule:x}")
            if user_size % user_granule != 0:
                violations.append(f"MPU user_size 0x{user_size:x} not a multiple of 0x{user_granule:x}")
        named_regions.append((user_base, _check_u64_add(user_base, user_size, "mpu_user_window"), "mpu_user_window"))
    if dtb_start is not None and dtb_size > 0:
        named_regions.append((dtb_start, _check_u64_add(dtb_start, dtb_size, "dtb"), "dtb"))
    if init_module_start is not None and init_module_size > 0:
        named_regions.append((init_module_start, _check_u64_add(init_module_start, init_module_size, "init_module"), "init_module"))

    for start, end, label in named_regions:
        if start < ram_origin or end > ram_end:
            violations.append(f"{label} [0x{start:x}, 0x{end:x}) lies outside RAM [0x{ram_origin:x}, 0x{ram_end:x})")

    for ov in _find_overlapping_intervals(named_regions):
        violations.append(f"{ov['first']} overlaps {ov['second']} at [0x{ov['overlap_start']:x}, 0x{ov['overlap_end']:x})")

    for res in reserved_regions or []:
        r_start = int(res["origin"])
        r_end = _check_u64_add(r_start, int(res["length"]), f"reserved:{res.get('name', 'unknown')}")
        for start, end, label in named_regions:
            if start < r_end and end > r_start:
                violations.append(
                    f"{label} [0x{start:x}, 0x{end:x}) overlaps reserved '{res.get('name', 'unknown')}' [0x{r_start:x}, 0x{r_end:x})"
                )

    reclaimable_boot_bytes = 0
    if dtb_size > 0 and dtb_reclaimable:
        reclaimable_boot_bytes += dtb_size
    if init_module_size > 0 and boot_module_reclaimable:
        reclaimable_boot_bytes += init_module_size

    non_reclaimable_boot_bytes = (dtb_size if not dtb_reclaimable else 0) + (
        init_module_size if not boot_module_reclaimable else 0
    )

    static_reserved_bytes = (
        kernel_span_bytes
        + boot_stack_bytes
        + pmm_metadata_bytes
        + kernel_heap_bytes
        + user_size
        + non_reclaimable_boot_bytes
    )
    peak_simultaneous_ram_bytes = static_reserved_bytes + reclaimable_boot_bytes
    free_ram_after_boot_bytes = ram_size - static_reserved_bytes
    free_ram_peak_bytes = ram_size - peak_simultaneous_ram_bytes

    accounted_kernel_sections = text_bytes + rodata_bytes + data_bytes + bss_bytes + pstore_bytes + padding_bytes
    unaccounted_bytes = max(0, kernel_span_bytes - accounted_kernel_sections)

    if free_ram_peak_bytes < min_free_headroom_bytes:
        violations.append(
            f"Peak free RAM {free_ram_peak_bytes} bytes is below required headroom {min_free_headroom_bytes} bytes"
        )

    return {
        "status": STATUS_FAIL if violations else STATUS_PASS,
        "violations": violations,
        "ram_origin": ram_origin,
        "ram_end": ram_end,
        "ram_size_bytes": ram_size,
        "kernel": {
            "start": kernel_start,
            "end": kernel_end,
            "span_bytes": kernel_span_bytes,
            "load_segment_count": len(ram_segments),
            "text_bytes": text_bytes,
            "rodata_bytes": rodata_bytes,
            "data_bytes": data_bytes,
            "bss_bytes": bss_bytes,
            "pstore_bytes": pstore_bytes,
            "alignment_padding_bytes": padding_bytes,
            "boot_stack_bytes": boot_stack_bytes,
        },
        "runtime_reservations": {
            "pmm_metadata_bytes": pmm_metadata_bytes,
            "kernel_heap_bytes": kernel_heap_bytes,
            "mpu_user_window": {
                "base": user_base,
                "end": (user_base + user_size) if user_base is not None else None,
                "size_bytes": user_size,
            },
        },
        "boot_artifacts": {
            "dtb": {"start": dtb_start, "size_bytes": dtb_size, "reclaimable": dtb_reclaimable},
            "init_module": {
                "start": init_module_start,
                "size_bytes": init_module_size,
                "reclaimable": boot_module_reclaimable,
            },
        },
        "summary": {
            "static_reserved_bytes": static_reserved_bytes,
            "reclaimable_boot_bytes": reclaimable_boot_bytes,
            "peak_simultaneous_ram_bytes": peak_simultaneous_ram_bytes,
            "free_ram_after_boot_bytes": free_ram_after_boot_bytes,
            "free_ram_peak_bytes": free_ram_peak_bytes,
            "unaccounted_bytes": unaccounted_bytes,
        },
    }


def format_physical_memory_report(report: Dict[str, Any]) -> str:
    """Format an account_physical_memory() report as a human-readable summary."""
    k = report["kernel"]
    r = report["runtime_reservations"]
    b = report["boot_artifacts"]
    s = report["summary"]
    lines = [
        f"Physical RAM: [0x{report['ram_origin']:08x}, 0x{report['ram_end']:08x}) ({report['ram_size_bytes']} B)",
        f"Kernel Span : [0x{k['start']:08x}, 0x{k['end']:08x}) ({k['span_bytes']} B; text={k['text_bytes']}, rodata={k['rodata_bytes']}, data={k['data_bytes']}, bss={k['bss_bytes']}, pstore={k['pstore_bytes']}, pad={k['alignment_padding_bytes']})",
        f"Runtime Res : boot_stack={k['boot_stack_bytes']} B, pmm_meta={r['pmm_metadata_bytes']} B, kheap={r['kernel_heap_bytes']} B, mpu_user={r['mpu_user_window']['size_bytes']} B",
        f"Boot Artif. : dtb={b['dtb']['size_bytes']} B (reclaim={b['dtb']['reclaimable']}), init_module={b['init_module']['size_bytes']} B (reclaim={b['init_module']['reclaimable']})",
        f"Totals      : static={s['static_reserved_bytes']} B, reclaimable={s['reclaimable_boot_bytes']} B, peak={s['peak_simultaneous_ram_bytes']} B, free_after_boot={s['free_ram_after_boot_bytes']} B, free_peak={s['free_ram_peak_bytes']} B",
        f"Status      : {report['status']}",
    ]
    for v in report.get("violations", []):
        lines.append(f"  VIOLATION: {v}")
    return "\n".join(lines)


def validate_xip_application_image(
    elf_report: Dict[str, Any],
    *,
    flash_origin: int,
    flash_size: int,
    sram_origin: int,
    sram_size: int,
    max_mpu_regions: int = 8,
    stack_bytes: int = 4096,
    min_region_align: int = 32,
) -> Dict[str, Any]:
    """Validate a native Flash/XIP application ELF against Flash, SRAM, W^X, and MPU/PMP constraints."""
    violations: List[str] = []
    flash_end = _check_u64_add(flash_origin, flash_size, "flash")
    sram_end = _check_u64_add(sram_origin, sram_size, "sram")

    if stack_bytes < 0:
        violations.append(f"Negative stack_bytes: {stack_bytes}")
    if min_region_align <= 0 or (min_region_align & (min_region_align - 1)) != 0:
        violations.append(f"Invalid min_region_align: {min_region_align}")

    entry_point = int(elf_report.get("entry_point", 0))
    load_segments = elf_report.get("load_segments", [])
    if not load_segments:
        violations.append("No PT_LOAD segments present in XIP application image")

    entry_in_exec_flash = False
    flash_bytes = 0
    sram_data_bytes = 0
    sram_bss_bytes = 0
    copy_bytes = 0
    mpu_regions_required = 1 if stack_bytes > 0 else 0
    vma_intervals: List[Tuple[int, int, str]] = []
    lma_intervals: List[Tuple[int, int, str]] = []

    for idx, seg in enumerate(load_segments):
        vaddr = int(seg.get("vaddr", 0))
        paddr = int(seg.get("paddr", 0))
        fsize = int(seg.get("file_bytes", 0))
        msize = int(seg.get("memory_bytes", 0))
        flags = int(seg.get("flags", 0))
        align = int(seg.get("align", 1))

        if fsize > msize:
            violations.append(f"Segment {idx}: file_bytes ({fsize}) exceeds memory_bytes ({msize})")

        v_end = _check_u64_add(vaddr, msize, f"seg{idx}_vaddr")
        p_end = _check_u64_add(paddr, fsize, f"seg{idx}_paddr")
        vma_intervals.append((vaddr, v_end, f"seg{idx}(flags=0x{flags:x})"))
        if fsize > 0:
            lma_intervals.append((paddr, p_end, f"seg{idx}_lma"))

        offset = int(seg.get("offset", 0))
        if align > 1 and ((align & (align - 1)) != 0 or (vaddr % align) != (offset % align)):
            violations.append(f"Segment {idx}: vaddr 0x{vaddr:x} / offset 0x{offset:x} not aligned to 0x{align:x}")
        if min_region_align > 1 and (min_region_align & (min_region_align - 1)) == 0:
            if (vaddr % min_region_align) != 0:
                violations.append(f"Segment {idx}: vaddr 0x{vaddr:x} not aligned to min_region_align 0x{min_region_align:x}")

        is_write = (flags & PF_W) != 0
        is_exec = (flags & PF_X) != 0

        if is_write and is_exec:
            violations.append(f"Segment {idx}: W^X violation (writable and executable)")

        if is_write:
            # Writable data/BSS must live in SRAM VMA; initialized file bytes must have Flash LMA
            if vaddr < sram_origin or v_end > sram_end:
                violations.append(
                    f"Segment {idx}: writable VMA [0x{vaddr:x}, 0x{v_end:x}) outside SRAM [0x{sram_origin:x}, 0x{sram_end:x})"
                )
            if fsize > 0 and (paddr < flash_origin or p_end > flash_end):
                violations.append(
                    f"Segment {idx}: initialized data LMA [0x{paddr:x}, 0x{p_end:x}) outside Flash [0x{flash_origin:x}, 0x{flash_end:x})"
                )
            sram_data_bytes += fsize
            sram_bss_bytes += max(0, msize - fsize)
            copy_bytes += fsize
            flash_bytes += fsize
        else:
            # Immutable code/rodata must execute/reside in Flash
            if vaddr < flash_origin or v_end > flash_end:
                violations.append(
                    f"Segment {idx}: immutable segment [0x{vaddr:x}, 0x{v_end:x}) outside Flash [0x{flash_origin:x}, 0x{flash_end:x})"
                )
            flash_bytes += fsize
            if is_exec and vaddr <= entry_point < v_end:
                entry_in_exec_flash = True

        mpu_regions_required += 1

    if not entry_in_exec_flash:
        violations.append(f"Entry point 0x{entry_point:x} is outside executable Flash segments")

    for ov in _find_overlapping_intervals(vma_intervals):
        violations.append(
            f"Overlapping VMA regions {ov['first']} and {ov['second']} at [0x{ov['overlap_start']:x}, 0x{ov['overlap_end']:x})"
        )
    for ov in _find_overlapping_intervals(lma_intervals):
        violations.append(
            f"Overlapping Flash LMA regions {ov['first']} and {ov['second']} at [0x{ov['overlap_start']:x}, 0x{ov['overlap_end']:x})"
        )

    sram_total_bytes = sram_data_bytes + sram_bss_bytes + max(0, stack_bytes)
    if sram_total_bytes > sram_size:
        violations.append(f"Total SRAM demand ({sram_total_bytes} B) exceeds SRAM size ({sram_size} B)")
    if flash_bytes > flash_size:
        violations.append(f"Total Flash demand ({flash_bytes} B) exceeds Flash size ({flash_size} B)")
    if mpu_regions_required > max_mpu_regions:
        violations.append(
            f"Required MPU/PMP regions ({mpu_regions_required}) exceed hardware limit ({max_mpu_regions})"
        )

    return {
        "status": STATUS_FAIL if violations else STATUS_PASS,
        "violations": violations,
        "entry_point": entry_point,
        "flash_bytes": flash_bytes,
        "sram_data_bytes": sram_data_bytes,
        "sram_bss_bytes": sram_bss_bytes,
        "stack_bytes": stack_bytes,
        "sram_total_bytes": sram_total_bytes,
        "copy_bytes": copy_bytes,
        "mpu_regions_required": mpu_regions_required,
    }


