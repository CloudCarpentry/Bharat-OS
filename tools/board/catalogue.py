#!/usr/bin/env python3
"""
Unified Board Catalogue for Bharat-OS (BH-HWP-001D).

Dynamically discovers and unifies board metadata from existing repository
authorities without creating a competing source of truth:
  - platform/boards/*/board.yaml          (declarative board memory/MMIO manifests)
  - delivery/packs/components.yaml        (board hardware capabilities & arch map)
  - delivery/targets/{qemu,renode,cloud}  (simulator, CPU, RAM, boot & image configs)
  - quality/ci/*.yaml & headless boot contract (empirical CI qualification status)
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.manifest import BoardManifest, load_board_manifest, parse_size
from tools.board.validate import BoardValidator
from tools.pack_resolver import facts

# Qualification status enum (never confuse YAML validity with hardware execution)
QUAL_PLANNED = "PLANNED"
QUAL_MANIFEST_VALIDATED = "MANIFEST_VALIDATED"
QUAL_BUILD_VERIFIED = "BUILD_VERIFIED"
QUAL_EMULATOR_VERIFIED = "EMULATOR_VERIFIED"
QUAL_HARDWARE_VERIFIED = "HARDWARE_VERIFIED"
QUAL_UNSUPPORTED = "UNSUPPORTED"

QUALIFICATION_STATUSES = (
    QUAL_PLANNED,
    QUAL_MANIFEST_VALIDATED,
    QUAL_BUILD_VERIFIED,
    QUAL_EMULATOR_VERIFIED,
    QUAL_HARDWARE_VERIFIED,
    QUAL_UNSUPPORTED,
)

# Map embedded manifest architecture strings to canonical Bharat-OS arch names
MANIFEST_ARCH_TO_CANONICAL = {
    "armv7e-m": "arm32",
    "armv7-a": "arm32",
    "rv32-mcu": "riscv32",
    "rv32-sv32": "riscv32",
    "aarch64": "arm64",
    "arm64": "arm64",
    "x86_64": "x86_64",
    "riscv64": "riscv64",
    "riscv32": "riscv32",
    "arm32": "arm32",
}

# Known cross-source aliases unifying platform/boards/* and delivery/targets/*
CANONICAL_BOARD_ALIASES = {
    "qemu_virt_arm32": "qemu-virt-arm32",
    "rv32_virt": "qemu-virt-riscv32",
    "stm32f4_discovery": "stm32f407_discovery",
}

DISPLAY_NAMES = {
    "qemu-virt-x86_64": "QEMU x86_64 Q35/PC Virtual Machine",
    "qemu-virt-arm64": "QEMU ARM64 Virt (Cortex-A72)",
    "virt": "QEMU RISC-V Virt (RV64/RV32)",
    "qemu-virt-arm32": "QEMU ARM32 Virt (Cortex-A15)",
    "qemu-virt-riscv32": "QEMU RISC-V 32 Virt (Sv32/PMP)",
    "mps3-an536": "Arm MPS3-AN536 (Cortex-R52 MPU)",
    "stm32f407_discovery": "STMicroelectronics STM32F407 Discovery (Cortex-M4)",
    "hifive1_rev_b": "SiFive HiFive1 Rev B (FE310-G002 RV32)",
    "aries_v3": "C-DAC ARIES v3.0 (THEJAS32 VEGA ET1031 RV32IM)",
    "renode-cortex-a53": "Renode ARM64 Cortex-A53 ECU Platform",
}

DEFAULT_CPU_FAMILIES = {
    "x86_64": "x86-64",
    "arm64": "ARMv8-A",
    "arm32": "ARMv7",
    "riscv64": "RV64GC",
    "riscv32": "RV32IMAC",
}


class DuplicateBoardError(ValueError):
    """Raised when multiple board manifests declare the same canonical board ID."""


def _parse_memory_to_bytes(val: Any) -> Optional[int]:
    if val is None:
        return None
    try:
        return parse_size(val)
    except (ValueError, TypeError):
        return None


def _infer_controllers_from_manifest(manifest: BoardManifest) -> Dict[str, Any]:
    mmio_desc = " ".join(f"{m.name} {m.description}" for m in manifest.mmio).lower()
    storage = []
    if manifest.get_flash_region() and manifest.boot.execution_model != "sram_resident":
        storage.append("flash")
    if isinstance(manifest.raw_data.get("storage"), dict):
        storage.extend(manifest.raw_data["storage"].keys())
    return {
        "uart": [manifest.devices.console] if manifest.devices.console else [],
        "gpio": ["gpio"] if "gpio" in mmio_desc else [],
        "spi": ["spi"] if "spi" in mmio_desc else [],
        "i2c": ["i2c"] if "i2c" in mmio_desc else [],
        "timers": [manifest.devices.timer] if manifest.devices.timer else [],
        "interrupt_controller": manifest.devices.interrupt_controller,
        "can": ["can"] if re.search(r"\bcan\d*\b", mmio_desc) else [],
        "networking": [],
        "storage": storage,
        "display": [],
        "input": [],
        "watchdog": ["wdt"] if "wdt" in mmio_desc or "watchdog" in mmio_desc else [],
        "accelerators": [],
    }


def _infer_capabilities_from_manifest(manifest: BoardManifest) -> List[str]:
    caps = set()
    if manifest.devices.console:
        caps.add("serial")
    if manifest.devices.timer:
        caps.add("timer")
    if manifest.devices.interrupt_controller:
        caps.add("interrupt_controller")
    mmio_desc = " ".join(f"{m.name} {m.description}" for m in manifest.mmio).lower()
    if "gpio" in mmio_desc:
        caps.add("gpio")
    if "spi" in mmio_desc:
        caps.add("spi")
    if "i2c" in mmio_desc:
        caps.add("i2c")
    if re.search(r"\bcan\d*\b", mmio_desc):
        caps.add("can")
    if "wdt" in mmio_desc or "watchdog" in mmio_desc:
        caps.add("watchdog")
    return sorted(caps)


def _merge_capabilities_to_controllers(controllers: Dict[str, Any], capabilities: List[str], arch: str) -> Dict[str, Any]:
    out = {k: (list(v) if isinstance(v, list) else v) for k, v in controllers.items()}
    cap_set = set(capabilities)

    if "serial" in cap_set and not out.get("uart"):
        if arch in ("arm64", "arm32"):
            out["uart"] = ["pl011"]
        elif arch in ("x86_64", "riscv64", "riscv32"):
            out["uart"] = ["ns16550"]
    if "timer" in cap_set and not out.get("timers"):
        if arch in ("arm64", "arm32"):
            out["timers"] = ["arch_timer"]
        elif arch in ("riscv64", "riscv32"):
            out["timers"] = ["clint/sbi"]
        else:
            out["timers"] = ["lapic/pit"]
    if "interrupt_controller" in cap_set and not out.get("interrupt_controller"):
        if arch in ("arm64", "arm32"):
            out["interrupt_controller"] = "gic"
        elif arch in ("riscv64", "riscv32"):
            out["interrupt_controller"] = "plic"
        else:
            out["interrupt_controller"] = "apic"
    if "gpio" in cap_set and not out.get("gpio"):
        out["gpio"] = ["gpio"]
    if "network" in cap_set and not out.get("networking"):
        out["networking"] = ["virtio-net"]
    if "block_storage" in cap_set and not out.get("storage"):
        out["storage"] = ["virtio-blk"]
    if "display" in cap_set and not out.get("display"):
        out["display"] = ["framebuffer/virtio-gpu"]
    if "input" in cap_set and not out.get("input"):
        out["input"] = ["virtio-input"]
    if "watchdog" in cap_set and not out.get("watchdog"):
        out["watchdog"] = ["i6300esb"]
    if "can" in cap_set and not out.get("can"):
        out["can"] = ["can"]
    return out


def _default_firmware(arch: str, boot_protocols: List[str], manifest: Optional[BoardManifest]) -> List[str]:
    fw = []
    if arch in ("riscv64", "riscv32"):
        if manifest and manifest.architecture == "rv32-mcu":
            fw.append("none (bare-metal M-mode flash boot)")
        else:
            fw.append("OpenSBI (fw_dynamic.bin)")
    elif arch == "x86_64":
        if "multiboot2" in boot_protocols:
            fw.append("Multiboot2 / QEMU direct kernel loader")
        else:
            fw.append("UEFI / BIOS")
    elif arch in ("arm64", "arm32"):
        if manifest and manifest.architecture == "armv7e-m":
            fw.append("none (Cortex-M flash vector table)")
        elif "elf_direct" in boot_protocols:
            fw.append("none (direct ELF boot)")
        else:
            fw.append("DTB handoff (QEMU / PSCI)")
    return fw


@dataclass
class BoardEntry:
    board_id: str
    display_name: str
    architecture: str
    architectures: List[str]
    cpu: str
    cpu_family: str
    soc: str
    available_cpus: int
    supported_memory_models: List[str]
    ram_bytes: Optional[int]
    flash_bytes: Optional[int]
    boot_protocols: List[str]
    firmware_requirements: List[str]
    hardware_controllers: Dict[str, Any]
    hardware_capabilities: List[str]
    supported_simulators: List[str]
    supported_image_formats: List[str]
    target_configs: List[str]
    qualification_status: str
    qualification_evidence: List[str]
    simulated: bool = True
    aliases: List[str] = field(default_factory=list)
    manifest_path: Optional[str] = None
    manifest_architecture: Optional[str] = None

    @property
    def ram_kib(self) -> Optional[int]:
        return self.ram_bytes // 1024 if self.ram_bytes is not None else None

    @property
    def flash_kib(self) -> Optional[int]:
        return self.flash_bytes // 1024 if self.flash_bytes is not None else None

    def to_dict(self) -> Dict[str, Any]:
        return {
            "board_id": self.board_id,
            "display_name": self.display_name,
            "aliases": sorted(self.aliases),
            "architecture": self.architecture,
            "architectures": sorted(self.architectures),
            "manifest_architecture": self.manifest_architecture,
            "cpu": self.cpu,
            "cpu_family": self.cpu_family,
            "soc": self.soc,
            "available_cpus": self.available_cpus,
            "supported_memory_models": list(self.supported_memory_models),
            "ram_bytes": self.ram_bytes,
            "ram_kib": self.ram_kib,
            "flash_bytes": self.flash_bytes,
            "flash_kib": self.flash_kib,
            "boot_protocols": sorted(self.boot_protocols),
            "firmware_requirements": list(self.firmware_requirements),
            "hardware_controllers": self.hardware_controllers,
            "hardware_capabilities": sorted(self.hardware_capabilities),
            "supported_simulators": sorted(self.supported_simulators),
            "supported_image_formats": sorted(self.supported_image_formats),
            "target_configs": sorted(self.target_configs),
            "manifest_path": self.manifest_path,
            "simulated": self.simulated,
            "qualification_status": self.qualification_status,
            "qualification_evidence": sorted(self.qualification_evidence),
        }


class BoardCatalogue:
    """Unified, dynamically-discovered board catalogue."""

    def __init__(self, entries: Dict[str, BoardEntry], alias_map: Dict[str, str], repo_root: Path):
        self.entries = entries
        self.alias_map = alias_map
        self.repo_root = repo_root

    def resolve_id(self, board_id: str) -> Optional[str]:
        if board_id in self.entries:
            return board_id
        return self.alias_map.get(board_id)

    def get(self, board_id: str) -> Optional[BoardEntry]:
        canonical = self.resolve_id(board_id)
        return self.entries.get(canonical) if canonical else None

    def list_boards(
        self,
        arch: Optional[str] = None,
        memory_model: Optional[str] = None,
        status: Optional[str] = None,
        simulator: Optional[str] = None,
    ) -> List[BoardEntry]:
        result = []
        arch_norm = MANIFEST_ARCH_TO_CANONICAL.get(arch, arch) if arch else None
        for board_id in sorted(self.entries):
            entry = self.entries[board_id]
            if arch_norm and arch_norm not in entry.architectures and entry.manifest_architecture != arch:
                continue
            if memory_model and memory_model not in entry.supported_memory_models:
                continue
            if status and entry.qualification_status != status:
                continue
            if simulator and simulator not in entry.supported_simulators:
                continue
            result.append(entry)
        return result

    def validate_board(
        self,
        board_id: str,
        elf_path: Optional[Path] = None,
        profile: Optional[str] = None,
    ) -> Tuple[bool, List[Tuple[str, Optional[bool], str]]]:
        """Validate any board in the catalogue (manifest-backed or target-backed)."""
        entry = self.get(board_id)
        if entry is None:
            return False, [("Board lookup", False, f"Unknown board '{board_id}'")]

        if entry.manifest_path:
            manifest = load_board_manifest(self.repo_root / entry.manifest_path, repo_root=self.repo_root)
            validator = BoardValidator(manifest, elf_path=elf_path, profile=profile)
            ok = validator.validate_all()
            results = list(validator.results)
            results.append((
                "Unified catalogue qualification status",
                True,
                f"{entry.qualification_status} ({'; '.join(entry.qualification_evidence) or 'manifest only'})",
            ))
            return ok, results

        # Target-backed virtual board validation
        results: List[Tuple[str, Optional[bool], str]] = []
        all_ok = True

        if entry.architectures:
            results.append(("Architecture and CPU defined", True, f"{', '.join(entry.architectures)} / {entry.cpu}"))
        else:
            results.append(("Architecture and CPU defined", False, "No architecture registered"))
            all_ok = False

        if entry.supported_memory_models:
            results.append(("Supported memory protection models", True, ", ".join(entry.supported_memory_models)))
        else:
            results.append(("Supported memory protection models", False, "No memory protection model defined"))
            all_ok = False

        if entry.ram_bytes and entry.ram_bytes >= 64 * 1024:
            results.append(("RAM capacity validated", True, f"{entry.ram_kib} KiB ({entry.ram_bytes // (1024 * 1024)} MiB)"))
        else:
            results.append(("RAM capacity validated", False, f"Insufficient or unknown RAM ({entry.ram_bytes})"))
            all_ok = False

        required_caps = {"serial", "timer", "interrupt_controller"}
        missing_caps = sorted(required_caps - set(entry.hardware_capabilities))
        if not missing_caps:
            results.append(("Essential hardware capabilities present", True, ", ".join(sorted(required_caps))))
        else:
            results.append(("Essential hardware capabilities present", False, f"Missing: {', '.join(missing_caps)}"))
            all_ok = False

        if entry.target_configs:
            results.append(("Target YAML configurations present", True, f"{len(entry.target_configs)} target(s) discovered"))
        else:
            results.append(("Target YAML configurations present", False, "No target YAML files found"))
            all_ok = False

        results.append((
            "Qualification status",
            True if entry.qualification_status == QUAL_EMULATOR_VERIFIED else None,
            f"{entry.qualification_status} ({'; '.join(entry.qualification_evidence) or 'no CI emulator proof'})",
        ))
        return all_ok, results


def _load_ci_verified_targets(repo_root: Path) -> Dict[str, List[str]]:
    """Map (board_id) -> sorted list of CI-run boot-contract target names."""
    verified_by_board: Dict[str, set] = {}
    contract_path = repo_root / facts.BOOT_CONTRACT
    ci_dir = repo_root / facts.CI_TARGET_LISTS
    if not contract_path.is_file() or not ci_dir.is_dir():
        return {}

    contract_targets = facts.load_yaml(contract_path).get("targets", {})
    target_paths = set()
    for ci_file in sorted(ci_dir.glob("*.yaml")):
        data = facts.load_yaml(ci_file) or {}
        target_paths.update(data.get("targets", []))

    for rel in sorted(target_paths):
        full = repo_root / rel
        if not full.is_file():
            continue
        raw = facts.load_yaml(full)
        if not isinstance(raw, dict):
            continue
        name = raw.get("name")
        raw_board = raw.get("board")
        if not name or not raw_board or name not in contract_targets:
            continue
        canonical = CANONICAL_BOARD_ALIASES.get(raw_board, raw_board)
        verified_by_board.setdefault(canonical, set()).add(name)

    return {k: sorted(v) for k, v in verified_by_board.items()}


def load_board_catalogue(repo_root: Optional[Path] = None) -> BoardCatalogue:
    """Dynamically assemble the unified board catalogue from repository authorities."""
    root = (repo_root or REPO_ROOT).resolve()

    # 1. Load components.yaml board & architecture metadata
    comp_path = root / "delivery" / "packs" / "components.yaml"
    comp_data = facts.load_yaml(comp_path) if comp_path.is_file() else {}
    arch_defs = comp_data.get("architectures", {})
    comp_boards = comp_data.get("boards", {})

    # 2. Load platform/boards/*/board.yaml manifests with duplicate-ID detection
    manifests_by_canonical: Dict[str, Tuple[BoardManifest, str]] = {}
    seen_raw_ids: Dict[str, Path] = {}
    boards_dir = root / "platform" / "boards"
    if boards_dir.is_dir():
        for bdir in sorted(boards_dir.iterdir()):
            manifest_file = bdir / "board.yaml"
            if not bdir.is_dir() or not manifest_file.is_file():
                continue
            manifest = load_board_manifest(manifest_file, repo_root=root)
            if manifest.board in seen_raw_ids:
                raise DuplicateBoardError(
                    f"Duplicate board identifier '{manifest.board}' in "
                    f"{seen_raw_ids[manifest.board]} and {manifest_file}"
                )
            seen_raw_ids[manifest.board] = manifest_file
            canonical = CANONICAL_BOARD_ALIASES.get(manifest.board, manifest.board)
            if canonical in manifests_by_canonical:
                raise DuplicateBoardError(
                    f"Duplicate canonical board identifier '{canonical}' "
                    f"({manifests_by_canonical[canonical][1]} and {manifest_file.relative_to(root).as_posix()})"
                )
            manifests_by_canonical[canonical] = (manifest, manifest_file.relative_to(root).as_posix())

    # 3. Scan delivery/targets/**/*.yaml for target configs, CPUs, RAM, simulators, boot protocols
    targets_by_board: Dict[str, List[Tuple[str, Dict[str, Any]]]] = {}
    targets_root = root / "delivery" / "targets"
    if targets_root.is_dir():
        for tfile in sorted(targets_root.rglob("*.yaml")):
            if tfile.name == "arch_maturity.yaml":
                continue
            try:
                raw = yaml.safe_load(tfile.read_text(encoding="utf-8"))
            except Exception:
                continue
            if not isinstance(raw, dict) or "board" not in raw or "arch" not in raw:
                continue
            raw_board = str(raw["board"])
            canonical = CANONICAL_BOARD_ALIASES.get(raw_board, raw_board)
            rel = tfile.relative_to(root).as_posix()
            targets_by_board.setdefault(canonical, []).append((rel, raw))

    # 4. Discover CI-verified emulator boot targets
    ci_verified = _load_ci_verified_targets(root)

    # 5. Union of all discovered canonical board IDs
    all_ids = sorted(set(comp_boards) | set(manifests_by_canonical) | set(targets_by_board))
    entries: Dict[str, BoardEntry] = {}
    alias_map: Dict[str, str] = {}

    for canonical in all_ids:
        cb = comp_boards.get(canonical, {})
        m_pair = manifests_by_canonical.get(canonical)
        manifest = m_pair[0] if m_pair else None
        manifest_rel = m_pair[1] if m_pair else None
        t_list = targets_by_board.get(canonical, [])

        aliases = set()
        for alias, target_id in CANONICAL_BOARD_ALIASES.items():
            if target_id == canonical and alias != canonical:
                aliases.add(alias)
        for _, traw in t_list:
            rb = str(traw["board"])
            if rb != canonical:
                aliases.add(rb)
        if manifest and manifest.board != canonical:
            aliases.add(manifest.board)

        # Architectures
        archs = set(cb.get("architectures", []))
        if manifest:
            archs.add(MANIFEST_ARCH_TO_CANONICAL.get(manifest.architecture, manifest.architecture))
        for _, traw in t_list:
            archs.add(str(traw["arch"]))
        arch_list = sorted(archs)
        primary_arch = arch_list[0] if arch_list else "unknown"
        if "riscv64" in arch_list and canonical == "virt":
            primary_arch = "riscv64"

        # CPU / SoC
        cpu = manifest.cpu if manifest else ""
        if not cpu:
            cpus_seen = [str(traw.get("run", {}).get("cpu", "")) for _, traw in t_list if traw.get("run", {}).get("cpu")]
            cpu = cpus_seen[0] if cpus_seen else DEFAULT_CPU_FAMILIES.get(primary_arch, primary_arch)
        soc = manifest.soc if manifest else canonical.replace("-", "_")
        cpu_family = manifest.architecture if manifest else DEFAULT_CPU_FAMILIES.get(primary_arch, primary_arch)

        # Available CPUs
        max_cpus = 1
        for _, traw in t_list:
            smp = traw.get("run", {}).get("smp")
            if isinstance(smp, int) and smp > max_cpus:
                max_cpus = smp
            cdefs = traw.get("build", {}).get("cmake_defs", {})
            mc = cdefs.get("BHARAT_MAX_CORES")
            if isinstance(mc, int) and mc > max_cpus:
                max_cpus = mc

        # Memory protection models
        mem_models = set()
        if manifest:
            mem_models.add(manifest.protection.model)
        for _, traw in t_list:
            try:
                mem_models.add(facts.target_memory_model(traw))
            except ValueError:
                pass
        if not mem_models:
            for a in arch_list:
                mem_models.update(arch_defs.get(a, {}).get("memory", []))
        # Preserve canonical ordering
        order = ("MMU_FULL", "MMU_LITE", "MPU_ONLY", "PMP_ONLY", "NONE")
        supported_memory = [m for m in order if m in mem_models] + sorted(mem_models - set(order))

        # RAM and Flash capacity
        ram_bytes: Optional[int] = None
        flash_bytes: Optional[int] = None
        if manifest:
            ram_reg = manifest.get_ram_region()
            if ram_reg:
                ram_bytes = ram_reg.length
            flash_reg = manifest.get_flash_region()
            if flash_reg and flash_reg != ram_reg:
                flash_bytes = flash_reg.length
        if ram_bytes is None:
            ram_candidates = []
            for _, traw in t_list:
                rb = _parse_memory_to_bytes(traw.get("run", {}).get("memory"))
                if rb is not None:
                    ram_candidates.append(rb)
            if ram_candidates:
                ram_bytes = max(ram_candidates)

        # Simulators, boot protocols, image formats
        simulators = set()
        boot_protocols = set()
        image_formats = set()
        for _, traw in t_list:
            backend = traw.get("run", {}).get("backend")
            if backend:
                simulators.add(str(backend))
            bp = traw.get("boot", {}).get("protocol")
            if bp:
                boot_protocols.add(str(bp))
            af = traw.get("boot", {}).get("artifact_format")
            if af:
                image_formats.add(str(af))
            for tr in traw.get("package", {}).get("transforms", []):
                if isinstance(tr, dict) and tr.get("output"):
                    ext = Path(str(tr["output"])).suffix.lstrip(".")
                    if ext:
                        image_formats.add(ext)
        if manifest:
            from tools.board.validate import RENODE_PLATFORMS
            if RENODE_PLATFORMS.get(manifest.board):
                simulators.add("renode")
            if not boot_protocols:
                boot_protocols.add(f"vector_table_{manifest.boot.vector_location}")
            image_formats.add("elf")
        if not image_formats:
            image_formats.add("elf")

        firmware_reqs = _default_firmware(primary_arch, sorted(boot_protocols), manifest)

        # Hardware capabilities & controllers
        caps = set(cb.get("hardware", []))
        if manifest:
            caps.update(_infer_capabilities_from_manifest(manifest))
        if not caps and t_list:
            caps.update(("serial", "timer", "interrupt_controller"))
        controllers = _infer_controllers_from_manifest(manifest) if manifest else {
            "uart": [], "gpio": [], "spi": [], "i2c": [], "timers": [],
            "interrupt_controller": "", "can": [], "networking": [], "storage": [],
            "display": [], "input": [], "watchdog": [], "accelerators": [],
        }
        controllers = _merge_capabilities_to_controllers(controllers, sorted(caps), primary_arch)

        # Simulated vs physical
        if "simulated" in cb:
            is_simulated = bool(cb["simulated"])
        elif canonical.startswith(("qemu-", "renode-")) or canonical in ("virt", "mps3-an536"):
            is_simulated = True
        else:
            is_simulated = False

        # Honest qualification status
        ci_targets = ci_verified.get(canonical, [])
        qual_evidence: List[str] = []
        if ci_targets:
            qual_status = QUAL_EMULATOR_VERIFIED
            qual_evidence.append(f"CI QEMU boot contract targets: {', '.join(ci_targets[:5])}"
                                 + (f" (+{len(ci_targets) - 5} more)" if len(ci_targets) > 5 else ""))
        elif manifest is not None:
            validator = BoardValidator(manifest)
            if validator.validate_all():
                qual_status = QUAL_MANIFEST_VALIDATED
                qual_evidence.append(f"Board manifest validated ({manifest_rel}); not yet verified on emulator/hardware in CI")
            else:
                qual_status = QUAL_PLANNED
                qual_evidence.append(f"Board manifest has failing checks ({manifest_rel})")
        elif t_list:
            qual_status = QUAL_PLANNED
            qual_evidence.append(f"{len(t_list)} target YAML(s) present; no CI boot-contract verification yet")
        else:
            qual_status = QUAL_PLANNED
            qual_evidence.append("Registered metadata only")

        display_name = DISPLAY_NAMES.get(canonical, canonical)
        entry = BoardEntry(
            board_id=canonical,
            display_name=display_name,
            architecture=primary_arch,
            architectures=arch_list,
            cpu=cpu,
            cpu_family=cpu_family,
            soc=soc,
            available_cpus=max_cpus,
            supported_memory_models=supported_memory,
            ram_bytes=ram_bytes,
            flash_bytes=flash_bytes,
            boot_protocols=sorted(boot_protocols),
            firmware_requirements=firmware_reqs,
            hardware_controllers=controllers,
            hardware_capabilities=sorted(caps),
            supported_simulators=sorted(simulators),
            supported_image_formats=sorted(image_formats),
            target_configs=sorted(rel for rel, _ in t_list),
            qualification_status=qual_status,
            qualification_evidence=qual_evidence,
            simulated=is_simulated,
            aliases=sorted(aliases),
            manifest_path=manifest_rel,
            manifest_architecture=manifest.architecture if manifest else None,
        )
        entries[canonical] = entry
        for alias in aliases:
            alias_map[alias] = canonical

    return BoardCatalogue(entries=entries, alias_map=alias_map, repo_root=root)
