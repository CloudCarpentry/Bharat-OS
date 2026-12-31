#!/usr/bin/env python3
"""
Bharat-OS Reference Board Qualification Runner (BH-BSP-006A).

Runs a bounded, reproducible qualification flow over the boards, target YAMLs,
build artifacts and QEMU/Renode commands that already exist in this repository.
It does not create a second board catalogue, build system or emulator runner.

The report keeps these results separate:
  manifest validation, target composition, build verification, artifact
  verification, emulator launch, kernel boot, console readiness, timer
  evidence, interrupt evidence and device/runtime evidence.

Allowed statuses are PASS, FAIL, BLOCKED and NOT_RUN. A check that did not
execute is never reported as PASS. Emulator evidence never qualifies physical
hardware.
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import queue
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.board.catalogue import BoardCatalogue, BoardEntry, load_board_catalogue
from tools.board.manifest import load_board_manifest
from tools.board.validate import BoardValidator
from tools.run.emulator import candidates as qemu_candidates
from tools.run.emulator import machines as qemu_machines
from tools.run.runner_qemu import build_qemu_command

SCHEMA_VERSION = "1.0.0"
TOOL_NAME = "bharat-board-qualifier"
BOOT_MARKER = "BOOT: kernel_main reached"

PASS = "PASS"
FAIL = "FAIL"
BLOCKED = "BLOCKED"
NOT_RUN = "NOT_RUN"
STATUSES = (PASS, FAIL, BLOCKED, NOT_RUN)

CHECK_ORDER = (
    "manifest_validation",
    "target_composition",
    "build_verification",
    "artifact_verification",
    "emulator_launch",
    "kernel_boot",
    "console_readiness",
    "timer_evidence",
    "interrupt_evidence",
    "device_runtime_evidence",
)

QEMU_BY_ARCH = {
    "x86_64": "qemu-system-x86_64",
    "arm64": "qemu-system-aarch64",
    "arm32": "qemu-system-arm",
    "riscv64": "qemu-system-riscv64",
    "riscv32": "qemu-system-riscv32",
}

ELF_MACHINES = {
    40: ("ARM", "arm32"),
    183: ("AARCH64", "arm64"),
    243: ("RISCV", "riscv"),
    62: ("X86_64", "x86_64"),
}

EXPECTED_ELF = {
    "arm32": ("ARM", 32),
    "arm64": ("AARCH64", 64),
    "riscv32": ("RISCV", 32),
    "riscv64": ("RISCV", 64),
    "x86_64": ("X86_64", 64),
}

RISCV32_OPENSBI = Path("/usr/lib/riscv32-linux-gnu/opensbi/generic/fw_dynamic.bin")
DEFAULT_FORBIDDEN = ["PANIC", "ASSERT", "FAULT", "Unhandled exception", "BOOT_FAIL:"]

TOOLCHAIN_NAMES = ("clang", "ld.lld", "ld", "cmake", "ninja", "make")


@dataclass
class ToolInfo:
    found: bool
    executable: Optional[str]
    version: Optional[str]
    reason: str


@dataclass
class RunOutcome:
    launched: bool
    launch_error: Optional[str]
    returncode: Optional[int]
    timed_out: bool
    lines: List[str]
    console_bytes: int
    observed_required: List[str]
    forbidden_observed: List[str]
    terminal_state: str  # complete | forbidden | timeout | exited | launch_error


def _check(check_id: str, status: str, detail: str) -> Dict[str, str]:
    return {"id": check_id, "status": status, "detail": detail}


def _rel(repo_root: Path, path: Optional[Path]) -> Optional[str]:
    if path is None:
        return None
    try:
        return path.resolve().relative_to(repo_root.resolve()).as_posix()
    except (ValueError, OSError):
        return Path(path).as_posix()


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _tool_version(executable: str) -> str:
    try:
        proc = subprocess.run(
            [executable, "--version"],
            capture_output=True,
            text=True,
            timeout=5,
        )
    except Exception:
        return "unknown"
    text = (proc.stdout or proc.stderr or "").strip()
    first = next((line.strip() for line in text.splitlines() if line.strip()), "")
    return first or "unknown"


def discover_boards(
    catalogue: BoardCatalogue,
    arch: Optional[str] = None,
    simulator: Optional[str] = None,
) -> List[BoardEntry]:
    """Return board entries from the existing unified catalogue, with filters."""
    return catalogue.list_boards(arch=arch, simulator=simulator)


def _discovered_board_rows(catalogue: BoardCatalogue) -> List[Dict[str, Any]]:
    rows = []
    for entry in sorted(catalogue.list_boards(), key=lambda item: item.board_id):
        rows.append({
            "board_id": entry.board_id,
            "architectures": list(entry.architectures),
            "simulators": list(entry.supported_simulators),
            "memory_models": list(entry.supported_memory_models),
            "manifest_path": entry.manifest_path,
            "qualification_status": entry.qualification_status,
        })
    return rows


def select_target_yaml(
    repo_root: Path,
    entry: BoardEntry,
    simulator: Optional[str] = None,
) -> Optional[Path]:
    """Pick one deterministic headless target YAML from a board's target configs."""
    candidates: List[Tuple[Tuple[int, int, str], Path]] = []
    for rel in entry.target_configs:
        path = repo_root / rel
        if not path.is_file():
            continue
        try:
            raw = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
        except Exception:
            continue
        if raw.get("kind") not in ("qemu_target", "renode_target"):
            continue
        backend = str((raw.get("run") or {}).get("backend") or "")
        if simulator and backend != simulator:
            continue
        name = str(raw.get("name") or path.stem)
        is_gui = "_gui" in name or name.endswith("gui")
        is_headless = "headless" in name
        rank = (0 if is_headless and not is_gui else 1 if not is_gui else 2, 0 if backend == "qemu" else 1, rel)
        candidates.append((rank, path))
    if not candidates:
        return None
    candidates.sort(key=lambda item: item[0])
    return candidates[0][1]


def parse_elf_identity(path: Path) -> Dict[str, Any]:
    """Read the ELF header enough to identify architecture and size class."""
    with open(path, "rb") as handle:
        header = handle.read(64)
    if len(header) < 52 or header[0:4] != b"\x7fELF":
        raise ValueError("missing ELF magic")
    ei_class = header[4]
    ei_data = header[5]
    if ei_class not in (1, 2):
        raise ValueError(f"unsupported ELF class {ei_class}")
    if ei_data not in (1, 2):
        raise ValueError(f"unsupported ELF data encoding {ei_data}")
    endian = "<" if ei_data == 1 else ">"
    bits = 32 if ei_class == 1 else 64
    machine = struct.unpack_from(endian + "H", header, 18)[0]
    entry = struct.unpack_from(endian + ("I" if bits == 32 else "Q"), header, 24)[0]
    machine_name, base_arch = ELF_MACHINES.get(machine, (f"UNKNOWN({machine})", None))
    detected = None
    if base_arch == "riscv":
        detected = "riscv32" if bits == 32 else "riscv64"
    else:
        detected = base_arch
    return {
        "elf_class": bits,
        "elf_machine": machine,
        "elf_machine_name": machine_name,
        "detected_architecture": detected,
        "entry_point": f"0x{entry:0{bits // 4}X}",
        "endianness": "little" if ei_data == 1 else "big",
    }


def _contract_marker_text(marker: Any) -> str:
    if isinstance(marker, str):
        return marker
    if isinstance(marker, dict):
        return str(marker.get("marker") or marker.get("pattern") or "")
    return ""


def load_boot_contract(
    repo_root: Path,
    target_name: str,
    contract_path: Optional[Path] = None,
) -> Dict[str, Any]:
    """Read the existing headless boot contract for a target name."""
    path = contract_path or (repo_root / "quality" / "contracts" / "boot" / "headless_boot_contract.yaml")
    if not path.is_file():
        return {
            "source": _rel(repo_root, path),
            "found": False,
            "required": [BOOT_MARKER],
            "forbidden": list(DEFAULT_FORBIDDEN),
            "timeout_seconds": 60.0,
            "detail": "boot contract file not found; using the canonical BOOT marker fallback",
        }
    try:
        data = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    except Exception as exc:
        return {
            "source": _rel(repo_root, path),
            "found": False,
            "required": [BOOT_MARKER],
            "forbidden": list(DEFAULT_FORBIDDEN),
            "timeout_seconds": 60.0,
            "detail": f"boot contract could not be parsed ({exc}); using fallback",
        }

    targets = data.get("targets") or {}
    cfg = targets.get(target_name)
    if not isinstance(cfg, dict):
        return {
            "source": _rel(repo_root, path),
            "found": False,
            "required": [BOOT_MARKER],
            "forbidden": list(DEFAULT_FORBIDDEN),
            "timeout_seconds": 60.0,
            "detail": f"target '{target_name}' has no named contract entry; using canonical BOOT marker fallback",
        }

    required_raw: List[Any] = []
    timeout = 60.0
    if "alias_of" in cfg:
        base = targets.get(cfg["alias_of"])
        if isinstance(base, dict):
            required_raw.extend(base.get("required", []))
            timeout = max(timeout, float(base.get("timeout_seconds", 0) or 0))
            forbidden_raw = list(base.get("forbidden", []))
        else:
            forbidden_raw = list(cfg.get("forbidden", []))
        required_raw.extend(cfg.get("also_required", []))
        timeout = max(timeout, float(cfg.get("timeout_seconds", 0) or 0))
    else:
        required_raw = list(cfg.get("required", []))
        forbidden_raw = list(cfg.get("forbidden", []))
        timeout = max(timeout, float(cfg.get("timeout_seconds", 0) or 0))

    required = [text for text in (_contract_marker_text(item) for item in required_raw) if text]
    forbidden = [text for text in (_contract_marker_text(item) for item in forbidden_raw) if text]
    if not required:
        required = [BOOT_MARKER]
    if "BOOT_FAIL:" not in forbidden:
        forbidden.append("BOOT_FAIL:")
    return {
        "source": _rel(repo_root, path),
        "found": True,
        "required": required,
        "forbidden": forbidden,
        "timeout_seconds": timeout,
        "detail": f"contract entry '{target_name}' loaded",
    }


def classify_markers(required: Sequence[str]) -> Dict[str, List[str]]:
    """Split required contract markers into boot, timer, interrupt and runtime groups."""
    boot: List[str] = []
    timer: List[str] = []
    interrupt: List[str] = []
    other: List[str] = []
    for marker in required:
        if marker.startswith(("BOOT:", "BOOT_HANDOFF", "BOOT_PROFILE", "BOOT_MEMORY", "BOOT_CLASS")):
            boot.append(marker)
        elif re.search(r"(?:^|[^A-Za-z0-9])TIMER(?:[^A-Za-z0-9]|$)", marker):
            timer.append(marker)
        elif re.search(r"(?:^|[^A-Za-z0-9])(?:IRQ|INTERRUPT)(?:[^A-Za-z0-9]|$)", marker):
            interrupt.append(marker)
        else:
            other.append(marker)
    if not boot:
        boot = [BOOT_MARKER]
    return {"boot": boot, "timer": timer, "interrupt": interrupt, "device": other}


def _marker_observed(lines: Sequence[str], marker: str) -> bool:
    return any(marker in line for line in lines)


def _tool_version_row(name: str) -> Dict[str, Any]:
    found = shutil.which(name)
    if not found:
        return {"found": False, "path": None, "version": None}
    return {"found": True, "path": str(Path(found).resolve()), "version": _tool_version(found)}


def collect_toolchains() -> Dict[str, Any]:
    return {name: _tool_version_row(name) for name in TOOLCHAIN_NAMES}


def detect_simulator(backend: str, arch: str, machine: Optional[str]) -> ToolInfo:
    """Locate the simulator for a target and record its version."""
    if backend == "qemu":
        qemu_name = QEMU_BY_ARCH.get(arch)
        if not qemu_name:
            return ToolInfo(False, None, None, f"no QEMU executable is mapped for architecture '{arch}'")
        candidates = qemu_candidates(qemu_name)
        if not candidates:
            return ToolInfo(False, None, None, f"{qemu_name} not found on PATH or BHARAT_QEMU_DIR")
        board_machine = (machine or "").split(",")[0]
        chosen = None
        supported_seen: List[str] = []
        for candidate in candidates:
            try:
                supported = qemu_machines(candidate)
            except Exception:
                supported = frozenset()
            supported_seen.append(candidate)
            if not board_machine or board_machine in supported:
                chosen = candidate
                break
        if chosen is None:
            version = _tool_version(candidates[0])
            detail = (
                f"{qemu_name} found at {candidates[0]} (version {version}) but machine "
                f"'{board_machine}' is not supported"
            )
            if board_machine == "mps3-an536":
                detail += "; Cortex-R52 mps3-an536 needs QEMU 9.0 or later"
            return ToolInfo(False, candidates[0], version, detail)
        version = _tool_version(chosen)
        return ToolInfo(True, str(Path(chosen).resolve()), version, f"{qemu_name} ready for machine '{board_machine}'")

    if backend == "renode":
        from tools.runners.runner_renode import find_renode_executable

        executable = find_renode_executable()
        if executable is None:
            return ToolInfo(False, None, None, "Renode executable not found (set RENODE_PATH or install Renode)")
        version = _tool_version(str(executable))
        return ToolInfo(True, str(executable.resolve()), version, "Renode executable found")

    return ToolInfo(False, None, None, f"unsupported simulator backend '{backend}'")


def check_firmware(
    target_raw: Dict[str, Any],
    arch: str,
    run: Any,
    backend: str,
) -> Dict[str, Any]:
    """Check external firmware availability where the target needs it."""
    result: Dict[str, Any] = {"required": False, "status": PASS, "checks": []}
    if backend == "renode":
        result["checks"].append({
            "name": "Renode platform firmware",
            "status": NOT_RUN,
            "detail": "Renode loads the platform description; no external firmware file is required by this check",
        })
        result["status"] = NOT_RUN
        return result

    boot = target_raw.get("boot") or {}
    protocol = str(boot.get("protocol") or "")
    extra_args = list(getattr(run, "extra_args", None) or [])
    img_format = str(boot.get("artifact_format") or "")

    if arch == "riscv32":
        if "-bios" in extra_args:
            index = extra_args.index("-bios")
            value = extra_args[index + 1] if index + 1 < len(extra_args) else ""
            if value == "none":
                result["checks"].append({
                    "name": "OpenSBI firmware",
                    "status": PASS,
                    "detail": "no firmware required (-bios none)",
                })
                return result
            fw_path = Path(value)
            required = True
            result["required"] = required
            if fw_path.is_file():
                result["checks"].append({"name": "OpenSBI firmware", "status": PASS, "detail": f"found {fw_path}"})
                return result
            result["checks"].append({"name": "OpenSBI firmware", "status": BLOCKED, "detail": f"required firmware missing: {fw_path}"})
            result["status"] = BLOCKED
            return result

        if protocol == "elf_direct" or img_format == "elf" and protocol == "elf_direct":
            result["checks"].append({"name": "OpenSBI firmware", "status": PASS, "detail": "direct ELF boot needs no firmware"})
            return result

        result["required"] = True
        if RISCV32_OPENSBI.is_file():
            result["checks"].append({"name": "OpenSBI firmware", "status": PASS, "detail": f"found {RISCV32_OPENSBI}"})
            return result
        result["checks"].append({
            "name": "OpenSBI firmware",
            "status": BLOCKED,
            "detail": f"required firmware missing: {RISCV32_OPENSBI}",
        })
        result["status"] = BLOCKED
        return result

    if "-bios" in extra_args:
        index = extra_args.index("-bios")
        value = extra_args[index + 1] if index + 1 < len(extra_args) else ""
        if value and value != "none" and value.startswith("/") and not Path(value).is_file():
            result["required"] = True
            result["status"] = BLOCKED
            result["checks"].append({"name": "Firmware", "status": BLOCKED, "detail": f"required firmware missing: {value}"})
            return result

    result["checks"].append({
        "name": "Firmware",
        "status": PASS,
        "detail": f"no external firmware file required (protocol '{protocol or 'unspecified'}')",
    })
    return result


def _write_log(path: Path, lines: Sequence[str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("".join(lines), encoding="utf-8")


def _run_qemu_process(
    cmd: Sequence[str],
    timeout: float,
    log_path: Path,
    required: Sequence[str],
    forbidden: Sequence[str],
) -> RunOutcome:
    lines: List[str] = []
    observed: List[str] = []
    forbidden_observed: List[str] = []
    timed_out = False
    terminal_state = "exited"
    launch_error: Optional[str] = None
    returncode: Optional[int] = None
    console_bytes = 0

    try:
        proc = subprocess.Popen(
            list(cmd),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
    except OSError as exc:
        return RunOutcome(False, f"failed to start emulator: {exc}", None, False, [], 0, [], [], "launch_error")

    out_q: "queue.Queue[Optional[str]]" = queue.Queue()

    def reader(pipe):
        try:
            for line in pipe:
                out_q.put(line)
        except OSError:
            pass
        finally:
            out_q.put(None)

    thread = threading.Thread(target=reader, args=(proc.stdout,), daemon=True)
    thread.start()
    start = time.monotonic()
    deadline = start + max(0.01, float(timeout))
    reader_done = False

    def consume(line: str) -> None:
        nonlocal console_bytes
        lines.append(line)
        console_bytes += len(line.encode("utf-8", errors="replace"))
        for marker in forbidden:
            if marker not in forbidden_observed and marker in line:
                forbidden_observed.append(marker)
        for marker in required:
            if marker not in observed and marker in line:
                observed.append(marker)

    try:
        while True:
            try:
                line = out_q.get(timeout=0.05)
            except queue.Empty:
                line = ""
            if line is None:
                reader_done = True
            elif line:
                consume(line)

            if forbidden_observed:
                terminal_state = "forbidden"
                break
            if len(observed) == len(required):
                terminal_state = "complete"
                break
            if proc.poll() is not None and (reader_done or out_q.empty()):
                terminal_state = "exited"
                break
            if time.monotonic() >= deadline:
                timed_out = True
                terminal_state = "timeout"
                break
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2)
        thread.join(timeout=1.0)
        while True:
            try:
                line = out_q.get_nowait()
            except queue.Empty:
                break
            if line is not None and line:
                consume(line)
        returncode = proc.returncode

    _write_log(log_path, lines)
    return RunOutcome(
        launched=True,
        launch_error=launch_error,
        returncode=returncode,
        timed_out=timed_out,
        lines=lines,
        console_bytes=console_bytes,
        observed_required=observed,
        forbidden_observed=forbidden_observed,
        terminal_state=terminal_state,
    )


def _run_renode_process(
    repo_root: Path,
    simulator_path: str,
    manifest: Dict[str, Any],
    timeout: float,
    log_path: Path,
    required: Sequence[str],
    forbidden: Sequence[str],
) -> RunOutcome:
    from tools.runners.runner_renode import build_resc_script, find_free_port

    lines: List[str] = []
    observed: List[str] = []
    forbidden_observed: List[str] = []
    timed_out = False
    terminal_state = "exited"
    console_bytes = 0
    port = find_free_port()
    resc_path = log_path.with_suffix(".resc")
    resc_path.parent.mkdir(parents=True, exist_ok=True)
    try:
        build_resc_script(manifest, port, repo_root, resc_path)
    except Exception as exc:
        return RunOutcome(False, f"failed to generate Renode script: {exc}", None, False, [], 0, [], [], "launch_error")

    cmd = [simulator_path, "--plain", "--disable-gui", "--console", str(resc_path)]
    try:
        proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
    except OSError as exc:
        return RunOutcome(False, f"failed to start emulator: {exc}", None, False, [], 0, [], [], "launch_error")

    out_q: "queue.Queue[Optional[str]]" = queue.Queue()
    client_sock: Optional[socket.socket] = None

    def renode_reader(pipe):
        try:
            for line in pipe:
                out_q.put(line)
        except OSError:
            pass
        finally:
            out_q.put(None)

    def socket_reader(sock):
        buf = ""
        try:
            while True:
                data = sock.recv(1024)
                if not data:
                    break
                buf += data.decode("latin1", errors="replace")
                while "\n" in buf:
                    line, buf = buf.split("\n", 1)
                    out_q.put(line + "\n")
        except OSError:
            pass

    threading.Thread(target=renode_reader, args=(proc.stdout,), daemon=True).start()

    connect_deadline = time.monotonic() + 10.0
    while time.monotonic() < connect_deadline and proc.poll() is None:
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.connect(("127.0.0.1", port))
            sock.settimeout(0.5)
            client_sock = sock
            break
        except OSError:
            time.sleep(0.2)
    if client_sock is not None:
        threading.Thread(target=socket_reader, args=(client_sock,), daemon=True).start()

    deadline = time.monotonic() + max(0.01, float(timeout))

    def consume(line: str) -> None:
        nonlocal console_bytes
        lines.append(line)
        if not line.startswith("[Renode"):
            console_bytes += len(line.encode("utf-8", errors="replace"))
        for marker in forbidden:
            if marker not in forbidden_observed and marker in line:
                forbidden_observed.append(marker)
        for marker in required:
            if marker not in observed and marker in line:
                observed.append(marker)

    try:
        while True:
            try:
                line = out_q.get(timeout=0.05)
            except queue.Empty:
                line = ""
            if line:
                consume(line)
            if forbidden_observed:
                terminal_state = "forbidden"
                break
            if len(observed) == len(required):
                terminal_state = "complete"
                break
            if proc.poll() is not None and out_q.empty():
                terminal_state = "exited"
                break
            if time.monotonic() >= deadline:
                timed_out = True
                terminal_state = "timeout"
                break
    finally:
        if client_sock is not None:
            try:
                client_sock.close()
            except OSError:
                pass
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2)
        while True:
            try:
                line = out_q.get_nowait()
            except queue.Empty:
                break
            if line:
                consume(line)

    _write_log(log_path, lines)
    return RunOutcome(
        launched=True,
        launch_error=None,
        returncode=proc.returncode,
        timed_out=timed_out,
        lines=lines,
        console_bytes=console_bytes,
        observed_required=observed,
        forbidden_observed=forbidden_observed,
        terminal_state=terminal_state,
    )


def _build_expected_run_manifest(
    repo_root: Path,
    resolved: Any,
    artifact_path: Path,
    init_module_path: Optional[Path],
    dtb_path: Optional[Path],
) -> Dict[str, Any]:
    run = resolved.run
    return {
        "target_name": resolved.name,
        "arch": resolved.arch,
        "board": resolved.board,
        "runner_type": run.backend,
        "run_config": {
            "machine": run.machine,
            "cpu": run.cpu,
            "memory": run.memory,
            "smp": run.smp if run.smp is not None else 1,
            "required_online_cpus": run.required_online_cpus,
            "ap_boot_timeout_ms": run.ap_boot_timeout_ms,
            "serial": list(run.serial or []),
            "display": run.display,
            "nographic": bool(run.nographic),
            "extra_args": list(run.extra_args or []),
            "reboot_policy": run.reboot_policy or "stop",
        },
        "artifacts": {
            "boot_artifact": str(artifact_path),
            "canonical_elf": str(repo_root / "build" / resolved.build.cmake_preset / resolved.kernel.canonical_elf),
            "init_module": str(init_module_path) if init_module_path else "",
            "dtb_artifact": str(dtb_path) if dtb_path else "",
        },
        "boot_contract": {
            "protocol": resolved.boot.protocol,
            "cmdline": resolved.boot.cmdline or "",
            "dtb": {
                "mode": resolved.boot.dtb.mode,
                "required": bool(resolved.boot.dtb.required),
                "path": str(dtb_path) if dtb_path else "",
            },
        },
    }


def _evaluate_build_and_artifact(
    repo_root: Path,
    target_yaml_path: Path,
    resolved: Any,
    entry: Optional[BoardEntry],
    explicit_artifact: Optional[Path],
    expected_sha256: Optional[str],
) -> Tuple[Dict[str, str], Dict[str, str], Dict[str, Any], Dict[str, Any], Optional[Path], Optional[Path]]:
    build_dir = repo_root / "build" / resolved.build.cmake_preset
    run_manifest_path = build_dir / "manifests" / "run-manifest.json"
    expected_artifact_default = build_dir / (resolved.run.boot_artifact or resolved.kernel.canonical_elf)
    packaged_init = build_dir / "packaged" / "init_module.bin"
    run_manifest: Optional[Dict[str, Any]] = None
    run_manifest_problem: Optional[str] = None

    if run_manifest_path.is_file():
        try:
            loaded = json.loads(run_manifest_path.read_text(encoding="utf-8"))
            if isinstance(loaded, dict):
                run_manifest = loaded
            else:
                run_manifest_problem = "run manifest is not a JSON object"
        except Exception as exc:
            run_manifest_problem = f"run manifest is not valid JSON: {exc}"

    if explicit_artifact is not None:
        artifact_path = explicit_artifact if explicit_artifact.is_absolute() else (repo_root / explicit_artifact)
    elif run_manifest and isinstance(run_manifest.get("artifacts"), dict):
        boot = run_manifest["artifacts"].get("boot_artifact")
        artifact_path = Path(boot) if boot else expected_artifact_default
        if not artifact_path.is_absolute():
            artifact_path = repo_root / artifact_path
    else:
        artifact_path = expected_artifact_default

    build_artifact_rel = _rel(repo_root, artifact_path)
    sources = [target_yaml_path]
    if entry and entry.manifest_path:
        sources.append(repo_root / entry.manifest_path)

    artifact_info: Dict[str, Any] = {
        "path": build_artifact_rel,
        "exists": False,
        "size_bytes": None,
        "sha256": None,
        "expected_architecture": resolved.arch,
        "detected_architecture": None,
        "elf_class": None,
        "elf_machine": None,
        "elf_machine_name": None,
        "architecture_status": NOT_RUN,
        "expected_sha256": expected_sha256,
        "sha256_status": NOT_RUN,
    }

    if run_manifest_problem:
        build_check = _check("build_verification", FAIL, f"build run manifest problem: {run_manifest_problem}")
        artifact_check = _check("artifact_verification", NOT_RUN, "not checked: build verification failed")
        return build_check, artifact_check, artifact_info, {}, None, None

    if run_manifest and run_manifest.get("target_name") not in (None, resolved.name) and explicit_artifact is None:
        reason = (
            f"build directory holds a run manifest for target "
            f"'{run_manifest.get('target_name')}', not '{resolved.name}'"
        )
        build_check = _check("build_verification", FAIL, reason)
        artifact_check = _check("artifact_verification", NOT_RUN, "not checked: build verification failed")
        return build_check, artifact_check, artifact_info, run_manifest, artifact_path, packaged_init

    if not artifact_path.is_file():
        reason = (
            f"build artifact not found: {build_artifact_rel} "
            f"(target '{resolved.name}'; build the target before qualification)"
        )
        build_check = _check("build_verification", BLOCKED, reason)
        artifact_check = _check("artifact_verification", BLOCKED, reason)
        return build_check, artifact_check, artifact_info, run_manifest or {}, None, None

    size = artifact_path.stat().st_size
    artifact_info["exists"] = True
    artifact_info["size_bytes"] = size

    if size == 0:
        build_check = _check("build_verification", FAIL, f"build artifact is empty: {build_artifact_rel}")
    else:
        artifact_mtime = artifact_path.stat().st_mtime
        stale_ref = None
        for source in sources:
            try:
                if source.is_file() and source.stat().st_mtime > artifact_mtime:
                    stale_ref = source
                    break
            except OSError:
                continue
        if stale_ref is not None:
            build_check = _check(
                "build_verification",
                FAIL,
                f"build artifact is stale: {build_artifact_rel} is older than {_rel(repo_root, stale_ref)}",
            )
        else:
            build_check = _check(
                "build_verification",
                PASS,
                f"build artifact present and newer than target/manifest definitions ({size} bytes): {build_artifact_rel}",
            )

    # Optional packaged prerequisites referenced by the run target.
    extra_args = list(getattr(resolved.run, "extra_args", None) or [])
    requires_init_module = any("{init_module}" in str(arg) for arg in extra_args)
    init_module_path: Optional[Path] = None
    if run_manifest and isinstance(run_manifest.get("artifacts"), dict):
        raw_init = run_manifest["artifacts"].get("init_module")
        if raw_init:
            candidate = Path(raw_init)
            init_module_path = candidate if candidate.is_absolute() else (repo_root / candidate)
    if init_module_path is None and packaged_init.is_file():
        init_module_path = packaged_init
    if requires_init_module and (init_module_path is None or not init_module_path.is_file()):
        missing = _rel(repo_root, init_module_path or packaged_init)
        if build_check["status"] == PASS:
            build_check = _check("build_verification", BLOCKED, f"required init_module is missing: {missing}")
    if init_module_path is not None and isinstance(run_manifest, dict) and run_manifest.get("artifacts", {}).get("init_module"):
        if not init_module_path.is_file() and build_check["status"] == PASS:
            build_check = _check(
                "build_verification",
                BLOCKED,
                f"run manifest init_module is missing: {_rel(repo_root, init_module_path)}",
            )

    dtb_path: Optional[Path] = None
    if run_manifest and isinstance(run_manifest.get("artifacts"), dict):
        raw_dtb = run_manifest["artifacts"].get("dtb_artifact") or run_manifest["artifacts"].get("dtb_path")
        if raw_dtb:
            candidate = Path(raw_dtb)
            dtb_path = candidate if candidate.is_absolute() else (repo_root / candidate)

    # Artifact identity: path, size, SHA-256 and architecture.
    sha = _sha256(artifact_path)
    artifact_info["sha256"] = sha
    sha_ok = True
    if expected_sha256:
        if sha.lower() == expected_sha256.lower():
            artifact_info["sha256_status"] = PASS
        else:
            artifact_info["sha256_status"] = FAIL
            sha_ok = False

    try:
        identity = parse_elf_identity(artifact_path)
        artifact_info.update({
            "detected_architecture": identity["detected_architecture"],
            "elf_class": identity["elf_class"],
            "elf_machine": identity["elf_machine"],
            "elf_machine_name": identity["elf_machine_name"],
        })
        expected = EXPECTED_ELF.get(resolved.arch)
        if expected is None:
            artifact_info["architecture_status"] = NOT_RUN
            arch_ok = None
            arch_detail = f"architecture '{resolved.arch}' has no ELF expectation"
        elif (
            identity["elf_machine_name"] == expected[0]
            and identity["elf_class"] == expected[1]
        ):
            artifact_info["architecture_status"] = PASS
            arch_ok = True
            arch_detail = f"ELF{identity['elf_class']} {identity['elf_machine_name']} matches {resolved.arch}"
        else:
            artifact_info["architecture_status"] = FAIL
            arch_ok = False
            arch_detail = (
                f"expected {resolved.arch} (ELF{expected[1]} {expected[0]}), "
                f"detected {identity['detected_architecture'] or 'unknown'} "
                f"(ELF{identity['elf_class']} {identity['elf_machine_name']})"
            )
        is_elf = True
    except ValueError as exc:
        is_elf = False
        identity = None
        arch_ok = None
        artifact_format = resolved.boot.artifact_format
        if artifact_format == "raw_bin":
            artifact_info["architecture_status"] = NOT_RUN
            arch_detail = f"raw binary artifact: SHA-256 and size recorded, ELF architecture check NOT_RUN ({exc})"
        else:
            artifact_info["architecture_status"] = FAIL
            arch_ok = False
            arch_detail = f"invalid ELF artifact for artifact_format '{artifact_format}': {exc}"

    if not sha_ok:
        artifact_check = _check(
            "artifact_verification",
            FAIL,
            f"SHA-256 mismatch: expected {expected_sha256}, got {sha} ({build_artifact_rel})",
        )
    elif not is_elf:
        if arch_ok is False:
            artifact_check = _check("artifact_verification", FAIL, arch_detail)
        else:
            artifact_check = _check(
                "artifact_verification",
                NOT_RUN,
                f"{arch_detail}; size={size} sha256={sha}",
            )
    elif arch_ok is False:
        artifact_check = _check("artifact_verification", FAIL, f"artifact architecture mismatch: {arch_detail}")
    elif arch_ok is None:
        artifact_check = _check(
            "artifact_verification",
            NOT_RUN,
            f"{arch_detail}; size={size} sha256={sha}",
        )
    else:
        artifact_check = _check(
            "artifact_verification",
            PASS,
            f"{arch_detail}; size={size} bytes; sha256={sha}; path={build_artifact_rel}",
        )

    return build_check, artifact_check, artifact_info, run_manifest or {}, artifact_path, init_module_path


def _empty_checks(manifest_check: Optional[Dict[str, str]] = None, composition: Optional[Dict[str, str]] = None) -> Dict[str, Dict[str, str]]:
    checks: Dict[str, Dict[str, str]] = {}
    for check_id in CHECK_ORDER:
        if check_id == "manifest_validation" and manifest_check is not None:
            checks[check_id] = manifest_check
        elif check_id == "target_composition" and composition is not None:
            checks[check_id] = composition
        else:
            checks[check_id] = _check(check_id, NOT_RUN, "not executed")
    return checks


def _overall(checks: Sequence[Dict[str, str]]) -> Tuple[str, bool]:
    statuses = [item["status"] for item in checks]
    if FAIL in statuses:
        return FAIL, False
    if BLOCKED in statuses:
        return BLOCKED, False
    if all(status == NOT_RUN for status in statuses):
        return NOT_RUN, False
    partial = any(status == NOT_RUN for status in statuses)
    return PASS, partial


def _result_skeleton(
    repo_root: Path,
    board_id: str,
    target_yaml: Optional[Path],
    architecture: str,
    simulator: Optional[str],
) -> Dict[str, Any]:
    return {
        "board_id": board_id,
        "architecture": architecture,
        "target_yaml": _rel(repo_root, target_yaml),
        "target_name": target_yaml.stem if target_yaml else None,
        "simulator": simulator,
        "simulator_executable": None,
        "simulator_version": None,
        "toolchains": {},
        "firmware": {"required": False, "status": NOT_RUN, "checks": []},
        "artifact": {},
        "timeout_seconds": None,
        "contract": {},
        "console_log": None,
        "checks": [],
        "overall": NOT_RUN,
        "partial": False,
        "hardware_qualified": False,
    }


def _unknown_board_result(repo_root: Path, board_id: str) -> Dict[str, Any]:
    checks = _empty_checks(
        _check("manifest_validation", FAIL, f"unsupported or unknown board '{board_id}' (not in discovered board catalogue)")
    )
    result = _result_skeleton(repo_root, board_id, None, "unknown", None)
    result["checks"] = [checks[check_id] for check_id in CHECK_ORDER]
    result["overall"] = FAIL
    return result


def qualify_board(
    repo_root: Optional[Path] = None,
    board_id: Optional[str] = None,
    target_yaml: Optional[Path] = None,
    artifact: Optional[Path] = None,
    timeout: Optional[float] = None,
    simulator: Optional[str] = None,
    contract_path: Optional[Path] = None,
    expected_sha256: Optional[str] = None,
    log_dir: Optional[Path] = None,
    catalogue: Optional[BoardCatalogue] = None,
) -> Dict[str, Any]:
    """Qualify one board/target pair and return a deterministic evidence dict."""
    root = (repo_root or REPO_ROOT).resolve()
    if catalogue is None:
        catalogue = load_board_catalogue(root)

    target_path: Optional[Path] = None
    raw_target: Optional[Dict[str, Any]] = None
    entry: Optional[BoardEntry] = None

    if target_yaml is not None:
        target_path = Path(target_yaml)
        if not target_path.is_absolute():
            target_path = root / target_path
        if not target_path.is_file():
            checks = _empty_checks(
                _check("manifest_validation", NOT_RUN, "not checked: target YAML was not found"),
                _check("target_composition", FAIL, f"target YAML not found: {target_yaml}"),
            )
            result = _result_skeleton(root, board_id or "unknown", target_path, "unknown", simulator)
            result["checks"] = [checks[cid] for cid in CHECK_ORDER]
            result["overall"] = FAIL
            return result
        try:
            raw_target = yaml.safe_load(target_path.read_text(encoding="utf-8")) or {}
        except Exception as exc:
            checks = _empty_checks(
                _check("manifest_validation", NOT_RUN, "not checked: target YAML could not be parsed"),
                _check("target_composition", FAIL, f"target YAML could not be parsed: {exc}"),
            )
            result = _result_skeleton(root, board_id or target_path.stem, target_path, "unknown", simulator)
            result["checks"] = [checks[cid] for cid in CHECK_ORDER]
            result["overall"] = FAIL
            return result
        if not isinstance(raw_target, dict):
            raw_target = {}
        lookup_id = board_id or str(raw_target.get("board") or "")
        entry = catalogue.get(lookup_id) if lookup_id else None
        if board_id is None:
            board_id = entry.board_id if entry else (lookup_id or target_path.stem)
    else:
        if not board_id:
            raise ValueError("qualify_board requires board_id or target_yaml")
        entry = catalogue.get(board_id)
        if entry is None:
            return _unknown_board_result(root, board_id)
        board_id = entry.board_id
        target_path = select_target_yaml(root, entry, simulator=simulator)
        if target_path is None:
            checks = _empty_checks(
                None,
                _check(
                    "target_composition",
                    BLOCKED,
                    f"no supported target YAML found for board '{board_id}'"
                    + (f" with simulator '{simulator}'" if simulator else ""),
                ),
            )
            result = _result_skeleton(root, board_id, None, entry.architecture, simulator)
            result["checks"] = [checks[cid] for cid in CHECK_ORDER]
            result["overall"] = BLOCKED
            return result
        raw_target = yaml.safe_load(target_path.read_text(encoding="utf-8")) or {}

    return _qualify_target(
        root,
        entry,
        board_id or (entry.board_id if entry else "unknown"),
        target_path,
        raw_target or {},
        artifact=artifact,
        timeout=timeout,
        contract_path=contract_path,
        expected_sha256=expected_sha256,
        log_dir=log_dir,
    )


def _qualify_target(
    repo_root: Path,
    entry: Optional[BoardEntry],
    board_id: str,
    target_yaml_path: Path,
    raw_target: Dict[str, Any],
    artifact: Optional[Path],
    timeout: Optional[float],
    contract_path: Optional[Path],
    expected_sha256: Optional[str],
    log_dir: Optional[Path],
) -> Dict[str, Any]:
    target_name = str(raw_target.get("name") or target_yaml_path.stem)
    raw_arch = str(raw_target.get("arch") or (entry.architecture if entry else "unknown"))
    raw_run = raw_target.get("run") or {}
    raw_backend = str(raw_run.get("backend") or "unknown")

    result = _result_skeleton(repo_root, board_id, target_yaml_path, raw_arch, raw_backend)
    result["target_name"] = target_name
    result["toolchains"] = collect_toolchains()

    checks: Dict[str, Dict[str, str]] = {}

    # 1. Manifest validation (only manifest-backed boards have one).
    if entry is not None and entry.manifest_path:
        try:
            manifest_file = repo_root / entry.manifest_path
            manifest = load_board_manifest(manifest_file, repo_root=repo_root)
            validator = BoardValidator(manifest, elf_path=None)
            passed = validator.validate_all()
            failures = [f"{name}: {detail}" for name, state, detail in validator.results if state is False]
            if passed:
                checks["manifest_validation"] = _check(
                    "manifest_validation",
                    PASS,
                    f"board manifest validated: {entry.manifest_path}",
                )
            else:
                checks["manifest_validation"] = _check(
                    "manifest_validation",
                    FAIL,
                    "board manifest failed validation: " + "; ".join(failures),
                )
        except Exception as exc:
            checks["manifest_validation"] = _check(
                "manifest_validation",
                FAIL,
                f"board manifest could not be loaded: {exc}",
            )
    else:
        checks["manifest_validation"] = _check(
            "manifest_validation",
            NOT_RUN,
            f"board '{board_id}' is target-backed only; no platform/boards manifest is present",
        )

    # 2. Target composition using the existing resolver and validators.
    composition_buffer = io.StringIO()
    resolved = None
    composition_error: Optional[str] = None
    try:
        with contextlib.redirect_stdout(composition_buffer), contextlib.redirect_stderr(composition_buffer):
            from tools.build.target_resolver import resolve_yaml_target
            from tools.build.validators import validate_resolved_target

            resolved = resolve_yaml_target(target_yaml_path)
            validate_resolved_target(resolved, repo_root)
    except SystemExit as exc:
        resolved = None
        captured = composition_buffer.getvalue().strip()
        composition_error = captured or f"target validation exited with code {exc.code}"
    except Exception as exc:
        resolved = None
        captured = composition_buffer.getvalue().strip()
        composition_error = f"{type(exc).__name__}: {exc}"
        if captured:
            composition_error = f"{composition_error} ({captured})"

    if resolved is None:
        checks["target_composition"] = _check("target_composition", FAIL, composition_error or "target composition failed")
        for cid in CHECK_ORDER:
            checks.setdefault(cid, _check(cid, NOT_RUN, "not executed: target composition failed"))
        result["checks"] = [checks[cid] for cid in CHECK_ORDER]
        result["overall"] = FAIL
        return result

    result["architecture"] = resolved.arch
    result["simulator"] = str(resolved.run.backend) if resolved.run else "none"
    checks["target_composition"] = _check(
        "target_composition",
        PASS,
        f"resolved {resolved.name} ({resolved.kind}, arch={resolved.arch}, board={resolved.board}, backend={result['simulator']})",
    )

    sim = detect_simulator(result["simulator"], resolved.arch, getattr(resolved.run, "machine", None))
    result["simulator_executable"] = sim.executable
    result["simulator_version"] = sim.version

    firmware = check_firmware(raw_target, resolved.arch, resolved.run, result["simulator"])
    result["firmware"] = firmware

    # 3/4. Build artifact and artifact verification.
    build_check, artifact_check, artifact_info, run_manifest, artifact_path, init_module_path = _evaluate_build_and_artifact(
        repo_root,
        target_yaml_path,
        resolved,
        entry,
        artifact,
        expected_sha256,
    )
    checks["build_verification"] = build_check
    checks["artifact_verification"] = artifact_check
    result["artifact"] = artifact_info

    # 5. Emulator launch preconditions.
    launch_blockers: List[str] = []
    if build_check["status"] == BLOCKED:
        launch_blockers.append(build_check["detail"])
    elif build_check["status"] == FAIL:
        checks["emulator_launch"] = _check("emulator_launch", NOT_RUN, "not attempted: build verification failed")
    if not sim.found:
        launch_blockers.append(sim.reason)
    if firmware.get("status") == BLOCKED:
        details = [item["detail"] for item in firmware.get("checks", []) if item.get("status") == BLOCKED]
        launch_blockers.extend(details or ["required firmware is missing"])

    if launch_blockers:
        checks["emulator_launch"] = _check("emulator_launch", BLOCKED, "; ".join(launch_blockers))
        for cid in ("kernel_boot", "console_readiness", "timer_evidence", "interrupt_evidence", "device_runtime_evidence"):
            checks[cid] = _check(cid, NOT_RUN, "not executed: emulator launch was blocked")
        result["checks"] = [checks[cid] for cid in CHECK_ORDER]
        result["overall"], result["partial"] = _overall(result["checks"])
        return result

    if "emulator_launch" in checks and checks["emulator_launch"]["status"] == NOT_RUN:
        for cid in ("kernel_boot", "console_readiness", "timer_evidence", "interrupt_evidence", "device_runtime_evidence"):
            checks[cid] = _check(cid, NOT_RUN, "not attempted: build verification failed")
        result["checks"] = [checks[cid] for cid in CHECK_ORDER]
        result["overall"], result["partial"] = _overall(result["checks"])
        return result

    if checks["artifact_verification"]["status"] == FAIL:
        checks["emulator_launch"] = _check("emulator_launch", NOT_RUN, "not attempted: artifact verification failed")
        for cid in ("kernel_boot", "console_readiness", "timer_evidence", "interrupt_evidence", "device_runtime_evidence"):
            checks[cid] = _check(cid, NOT_RUN, "not attempted: artifact verification failed")
        result["checks"] = [checks[cid] for cid in CHECK_ORDER]
        result["overall"], result["partial"] = _overall(result["checks"])
        return result

    # Contract and marker classification.
    contract = load_boot_contract(repo_root, resolved.name, contract_path=contract_path)
    result["contract"] = {
        "source": contract["source"],
        "found": contract["found"],
        "required": contract["required"],
        "forbidden": contract["forbidden"],
        "detail": contract["detail"],
    }
    groups = classify_markers(contract["required"])
    effective_timeout = float(timeout) if timeout is not None else float(contract["timeout_seconds"])
    result["timeout_seconds"] = effective_timeout
    required = contract["required"]
    forbidden = contract["forbidden"]

    if log_dir is None:
        log_dir = repo_root / "build" / "board-qualification" / "logs"
    log_dir = Path(log_dir)
    if not log_dir.is_absolute():
        log_dir = repo_root / log_dir
    log_path = log_dir / f"{resolved.name}.log"
    result["console_log"] = _rel(repo_root, log_path)

    # Make sure the run manifest points at the verified artifact when synthesizing.
    if run_manifest and isinstance(run_manifest.get("artifacts"), dict) and artifact_path is not None:
        run_manifest["artifacts"]["boot_artifact"] = str(artifact_path)
        if init_module_path is not None and init_module_path.is_file():
            run_manifest["artifacts"]["init_module"] = str(init_module_path)
    else:
        run_manifest = _build_expected_run_manifest(
            repo_root,
            resolved,
            artifact_path or Path(""),
            init_module_path,
            None,
        )
    run_manifest.setdefault("boot_contract", {
        "protocol": resolved.boot.protocol,
        "cmdline": resolved.boot.cmdline or "",
        "dtb": {"mode": resolved.boot.dtb.mode, "required": bool(resolved.boot.dtb.required), "path": ""},
    })
    run_manifest.setdefault("run_config", {})
    run_manifest.setdefault("artifacts", {})
    if isinstance(run_manifest.get("artifacts"), dict) and artifact_path is not None:
        run_manifest["artifacts"]["boot_artifact"] = str(artifact_path)
    if run_manifest.get("runner_type") is None:
        run_manifest["runner_type"] = resolved.run.backend

    outcome: Optional[RunOutcome]
    if result["simulator"] == "qemu":
        try:
            cmd = build_qemu_command(run_manifest, mode_override="smoke", display_override="headless")
        except Exception as exc:
            outcome = RunOutcome(False, f"failed to build QEMU command: {exc}", None, False, [], 0, [], [], "launch_error")
        else:
            if sim.executable:
                cmd[0] = sim.executable
            outcome = _run_qemu_process(cmd, effective_timeout, log_path, required, forbidden)
    elif result["simulator"] == "renode":
        manifest_path = log_dir / f"{resolved.name}.run-manifest.json"
        log_dir.mkdir(parents=True, exist_ok=True)
        manifest_path.write_text(json.dumps(run_manifest, indent=2, sort_keys=True), encoding="utf-8")
        outcome = _run_renode_process(
            repo_root,
            sim.executable or "",
            run_manifest,
            effective_timeout,
            log_path,
            required,
            forbidden,
        )
    else:
        outcome = RunOutcome(False, f"unsupported simulator backend '{result['simulator']}'", None, False, [], 0, [], [], "launch_error")

    # 5. Emulator launch result.
    if not outcome.launched:
        checks["emulator_launch"] = _check("emulator_launch", FAIL, outcome.launch_error or "emulator failed to launch")
        for cid in ("kernel_boot", "console_readiness", "timer_evidence", "interrupt_evidence", "device_runtime_evidence"):
            checks[cid] = _check(cid, NOT_RUN, "not executed: emulator did not start")
        result["checks"] = [checks[cid] for cid in CHECK_ORDER]
        result["overall"], result["partial"] = _overall(result["checks"])
        return result

    required_count = len(required)
    observed = set(outcome.observed_required)
    if outcome.terminal_state == "exited" and outcome.returncode not in (0, None) and len(observed) < required_count:
        checks["emulator_launch"] = _check(
            "emulator_launch",
            FAIL,
            f"emulator exited unexpectedly with code {outcome.returncode} before all required markers were observed",
        )
    elif outcome.timed_out:
        checks["emulator_launch"] = _check(
            "emulator_launch",
            PASS,
            f"emulator started and was stopped at the {effective_timeout:g}s timeout",
        )
    elif outcome.terminal_state == "forbidden":
        checks["emulator_launch"] = _check(
            "emulator_launch",
            PASS,
            "emulator started; a forbidden marker stopped the run",
        )
    elif outcome.terminal_state == "complete":
        checks["emulator_launch"] = _check(
            "emulator_launch",
            PASS,
            f"emulator started and emitted all {required_count} required contract markers",
        )
    else:
        checks["emulator_launch"] = _check(
            "emulator_launch",
            PASS,
            f"emulator started and exited with code {outcome.returncode}",
        )

    executed = True
    forbidden_note = ""
    if outcome.forbidden_observed:
        forbidden_note = f"forbidden marker(s) observed: {', '.join(sorted(outcome.forbidden_observed))}"

    # 6. Kernel boot.
    boot_required = groups["boot"]
    missing_boot = [marker for marker in boot_required if marker not in observed]
    if outcome.forbidden_observed:
        checks["kernel_boot"] = _check("kernel_boot", FAIL, forbidden_note)
    elif missing_boot:
        suffix = f" (emulator timeout after {effective_timeout:g}s)" if outcome.timed_out else ""
        checks["kernel_boot"] = _check(
            "kernel_boot",
            FAIL,
            f"missing required kernel boot marker(s): {', '.join(missing_boot)}{suffix}",
        )
    else:
        checks["kernel_boot"] = _check(
            "kernel_boot",
            PASS,
            f"observed {len(boot_required)}/{len(boot_required)} kernel boot marker(s)",
        )

    # 7. Console readiness.
    if outcome.console_bytes > 0:
        checks["console_readiness"] = _check(
            "console_readiness",
            PASS,
            f"serial console captured {outcome.console_bytes} bytes in {len(outcome.lines)} line(s)",
        )
    else:
        checks["console_readiness"] = _check(
            "console_readiness",
            FAIL,
            "serial console produced no output",
        )

    # 8/9/10. Timer, interrupt and device/runtime evidence.
    def marker_group_check(check_id: str, markers: List[str], label: str) -> Dict[str, str]:
        if not markers:
            return _check(check_id, NOT_RUN, f"target boot contract defines no {label} markers")
        missing = [marker for marker in markers if marker not in observed]
        if missing:
            suffix = f" (emulator timeout after {effective_timeout:g}s)" if outcome.timed_out else ""
            return _check(check_id, FAIL, f"missing required {label} marker(s): {', '.join(missing)}{suffix}")
        return _check(check_id, PASS, f"observed {len(markers)}/{len(markers)} {label} marker(s)")

    checks["timer_evidence"] = marker_group_check("timer_evidence", groups["timer"], "timer")
    checks["interrupt_evidence"] = marker_group_check("interrupt_evidence", groups["interrupt"], "interrupt")
    device_check = marker_group_check("device_runtime_evidence", groups["device"], "runtime/device")
    if device_check["status"] == PASS:
        device_check["detail"] += " (emulator evidence only; not physical peripheral qualification)"
    checks["device_runtime_evidence"] = device_check

    result["checks"] = [checks[cid] for cid in CHECK_ORDER]
    result["overall"], result["partial"] = _overall(result["checks"])
    return result


def build_report(
    repo_root: Path,
    catalogue: BoardCatalogue,
    results: Sequence[Dict[str, Any]],
    filters: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    summary = {PASS: 0, FAIL: 0, BLOCKED: 0, NOT_RUN: 0}
    for item in results:
        summary[item["overall"]] = summary.get(item["overall"], 0) + 1
    git_sha = "unknown"
    try:
        git_sha = subprocess.check_output(
            ["git", "-C", str(repo_root), "rev-parse", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
    except Exception:
        pass
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_NAME,
        "scope": "emulator",
        "hardware_qualified": False,
        "hardware_qualification": NOT_RUN,
        "git_sha": git_sha,
        "filters": filters or {},
        "boards_discovered": _discovered_board_rows(catalogue),
        "discovered_board_count": len(catalogue.list_boards()),
        "results": list(results),
        "summary": {
            "attempted": len(results),
            "pass": summary[PASS],
            "fail": summary[FAIL],
            "blocked": summary[BLOCKED],
            "not_run": summary[NOT_RUN],
        },
        "notes": [
            "Emulator evidence is not physical hardware qualification.",
            "An unexecuted check is reported as NOT_RUN or BLOCKED, never PASS.",
            "A boot marker is not proof of unrelated peripheral functionality.",
        ],
    }


def _format_text_report(report: Dict[str, Any]) -> str:
    lines = [
        "Board qualification (emulator scope; NOT physical hardware qualification)",
        f"Discovered boards: {report['discovered_board_count']}",
    ]
    for result in report["results"]:
        lines.append(
            f"[{result['overall']}] board={result['board_id']} target={result['target_name']} "
            f"arch={result['architecture']} simulator={result['simulator']} partial={result['partial']}"
        )
        for check in result["checks"]:
            lines.append(f"    [{check['status']}] {check['id']}: {check['detail']}")
    summary = report["summary"]
    lines.append(
        f"Summary: attempted={summary['attempted']} pass={summary['pass']} fail={summary['fail']} "
        f"blocked={summary['blocked']} not_run={summary['not_run']}"
    )
    return "\n".join(lines)


def run_qualification(
    args: Any,
    catalogue: Optional[BoardCatalogue] = None,
    repo_root: Optional[Path] = None,
) -> int:
    root = (repo_root or REPO_ROOT).resolve()
    if catalogue is None:
        try:
            catalogue = load_board_catalogue(root)
        except Exception as exc:
            print(f"ERROR: Failed to load board catalogue: {exc}", file=sys.stderr)
            return 2

    boards: List[str] = list(getattr(args, "board", None) or [])
    target_yamls: List[str] = list(getattr(args, "target_yaml", None) or [])
    select_all = bool(getattr(args, "all", False))
    simulator = getattr(args, "simulator", None)
    arch = getattr(args, "arch", None)
    timeout = getattr(args, "timeout", None)
    artifact = getattr(args, "artifact", None)
    contract_path = getattr(args, "contract_path", None)
    expected_sha = getattr(args, "expected_sha256", None)
    log_dir = getattr(args, "log_dir", None)
    report_path = getattr(args, "report", None)
    output_format = getattr(args, "format", "text")

    if not boards and not target_yamls and not select_all:
        print("ERROR: Specify --board, --target-yaml, or --all.", file=sys.stderr)
        return 2

    results: List[Dict[str, Any]] = []
    common_kwargs = {
        "repo_root": root,
        "artifact": Path(artifact) if artifact else None,
        "timeout": timeout,
        "simulator": simulator,
        "contract_path": Path(contract_path) if contract_path else None,
        "expected_sha256": expected_sha,
        "log_dir": Path(log_dir) if log_dir else None,
        "catalogue": catalogue,
    }

    for board in boards:
        entry = catalogue.get(board)
        if entry is None:
            results.append(_unknown_board_result(root, board))
            continue
        if arch and arch not in entry.architectures:
            continue
        results.append(qualify_board(board_id=board, **common_kwargs))

    for target in target_yamls:
        result = qualify_board(target_yaml=Path(target), **common_kwargs)
        if arch and result.get("architecture") not in (None, "unknown", arch):
            continue
        results.append(result)

    if select_all:
        for entry in discover_boards(catalogue, arch=arch, simulator=simulator):
            if target_yamls and any(
                (Path(path).stem == entry.board_id) for path in target_yamls
            ):
                continue
            results.append(qualify_board(board_id=entry.board_id, **common_kwargs))

    report = build_report(
        root,
        catalogue,
        results,
        filters={"arch": arch, "simulator": simulator, "board": boards, "target_yaml": target_yamls, "all": select_all},
    )

    if report_path:
        path = Path(report_path)
        if not path.is_absolute():
            path = root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    if output_format == "json":
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        print(_format_text_report(report))

    statuses = [result["overall"] for result in results]
    if FAIL in statuses:
        return 1
    if BLOCKED in statuses:
        return 2
    return 0


def add_cli_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--board", action="append", help="Board identifier or alias from the catalogue")
    parser.add_argument("--target-yaml", action="append", dest="target_yaml", help="Target YAML path")
    parser.add_argument("--all", action="store_true", help="Qualify one headless target for every discovered board")
    parser.add_argument("--arch", help="Filter discovered boards by architecture")
    parser.add_argument("--simulator", help="Filter by simulator backend (qemu or renode)")
    parser.add_argument("--timeout", type=float, help="Bounded execution timeout in seconds")
    parser.add_argument("--artifact", help="Explicit build artifact path")
    parser.add_argument("--expected-sha256", dest="expected_sha256", help="Expected artifact SHA-256")
    parser.add_argument("--contract-path", dest="contract_path", help="Override the boot contract YAML")
    parser.add_argument("--log-dir", dest="log_dir", help="Directory for serial console logs")
    parser.add_argument("--report", help="Write deterministic JSON evidence to this path")
    parser.add_argument("--format", choices=["text", "json"], default="text")


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python3 tools/board/qualify.py",
        description="Bharat-OS reference board qualification runner (emulator scope).",
    )
    add_cli_arguments(parser)
    args = parser.parse_args(argv)
    return run_qualification(args)


if __name__ == "__main__":
    sys.exit(main())
