#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline boot-evidence, kernel-panic and fault diagnostics for Bharat-OS.

This tool reads only retained serial logs. It does not run QEMU, a compiler,
hardware or a network service. Existing boot-evidence rules are reused from
tools/testing/check_boot_evidence.py and tools/testing/check_boot_log.py.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import io
import json
import os
import re
import sys
from contextlib import redirect_stdout, redirect_stderr
from pathlib import Path
from typing import Any, Iterable, Optional

TOOLS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TOOLS_DIR.parent
for _path in (str(TOOLS_DIR), str(REPO_ROOT)):
    if _path not in sys.path:
        sys.path.insert(0, _path)

from testing import check_boot_evidence as boot_evidence  # noqa: E402

try:  # PyYAML is optional; it is needed only when --contract is used.
    import yaml  # noqa: E402
except Exception:  # pragma: no cover - optional dependency
    yaml = None

SCHEMA_VERSION = 1
DEFAULT_MAX_BYTES = 5_000_000
DEFAULT_MAX_LINES = 100_000
DEFAULT_MAX_LINE = 4096
SNIPPET_LIMIT = 240

NO_FAILURE_OBSERVED = 'NO_FAILURE_OBSERVED'
FAILURE_OBSERVED = 'FAILURE_OBSERVED'
INCOMPLETE_EVIDENCE = 'INCOMPLETE_EVIDENCE'
MALFORMED_EVIDENCE = 'MALFORMED_EVIDENCE'
UNSUPPORTED_FORMAT = 'UNSUPPORTED_FORMAT'
STATES = (
    NO_FAILURE_OBSERVED,
    FAILURE_OBSERVED,
    INCOMPLETE_EVIDENCE,
    MALFORMED_EVIDENCE,
    UNSUPPORTED_FORMAT,
)
STATE_EXIT_CODES = {
    NO_FAILURE_OBSERVED: 0,
    FAILURE_OBSERVED: 1,
    INCOMPLETE_EVIDENCE: 2,
    MALFORMED_EVIDENCE: 3,
    UNSUPPORTED_FORMAT: 4,
}
STATE_PRECEDENCE = {
    NO_FAILURE_OBSERVED: 0,
    INCOMPLETE_EVIDENCE: 1,
    FAILURE_OBSERVED: 2,
    MALFORMED_EVIDENCE: 3,
    UNSUPPORTED_FORMAT: 4,
}

FAILURE_CATEGORIES = (
    'KERNEL_PANIC',
    'MEMORY_PROTECTION_FAILURE',
    'ILLEGAL_INSTRUCTION',
    'MEMORY_ALLOCATION_FAILURE',
    'SMP_STARTUP_FAILURE',
    'SCHEDULER_OR_TIMEOUT',
    'IPC_OR_SERVICE_INIT_FAILURE',
    'WATCHDOG_OR_RESET',
    'RT_DEADLINE_OR_BUDGET',
    'MISSING_BOOT_ARTIFACT',
    'EMULATOR_OR_INFRASTRUCTURE',
    'UNKNOWN_FAILURE',
    'INSUFFICIENT_EVIDENCE',
)

# Failure expressions are taken from existing kernel print sites, panic output
# and checked boot contracts. Missing markers are never matched here.
_FAILURE_PATTERNS: tuple[tuple[re.Pattern[str], str], ...] = (
    (re.compile(r'BOOT_FAIL:\s*INIT_MODULE_MISSING|module not found|INIT_LOAD_FAIL|'
                r'ELF invalid|missing (?:kernel|image|init|artifact)|'
                r'No such file or directory', re.I), 'MISSING_BOOT_ARTIFACT'),
    (re.compile(r'QEMU TIMEOUT|qemu-system-[a-z0-9_]+.*(?:not found|failed|cannot)|'
                r'QEMU:.*(?:error|failed)|KVM.*(?:unavailable|failed)|'
                r'Could not open (?:disk|image|rom)|Address already in use', re.I),
     'EMULATOR_OR_INFRASTRUCTURE'),
    (re.compile(r'PMM initialization failed|VMM initialization failed|'
                r'ZSWAP initialization failed|out of memory|\bOOM\b|'
                r'allocation failed|K_ERR_NO_MEMORY|K_ERR_NO_RESOURCES|'
                r'\bENOMEM\b|memory allocation|No free memory|'
                r'allocator.*(?:failed|exhausted)', re.I), 'MEMORY_ALLOCATION_FAILURE'),
    (re.compile(r'secondary core boot failed|secondary CPU.*(?:failed|timeout|did not)|'
                r'\bAP boot.*(?:failed|timeout)|CPU \d+ did not (?:start|answer)|'
                r'SMP.*(?:start|boot).*failed|SMP_STOP: FAILED_AT_LINE|'
                r'smp_boot.*(?:failed|timeout)', re.I), 'SMP_STARTUP_FAILURE'),
    (re.compile(r'TIME_BUDGET.*(?:FAIL|EXHAUST|VIOLAT|OVER)|'
                r'deadline.*(?:missed|exceeded|expired|overrun)|'
                r'budget.*(?:exceeded|overrun|exhausted|missed)|'
                r'RT_SUPERVISOR_ERROR:.*budget|\bRT overrun\b', re.I),
     'RT_DEADLINE_OR_BUDGET'),
    (re.compile(r'watchdog.*(?:reset|restart|timeout|expired|fired)|'
                r'WATCHDOG.*(?:RESET|RESTART|EXPIRED|TIMEOUT)|'
                r'Restarting\.|restarted the machine|Rebooting system\.?|'
                r'triple fault|unexpected reset|RT_WATCHDOG: RESTARTED_THE_MACHINE', re.I),
     'WATCHDOG_OR_RESET'),
    (re.compile(r'IPC.*(?:failed|error|timeout)|per-core urpc.*(?:failed|error)|'
                r'per-core urpc channel init failed|message fabric init failed|'
                r'trap gate initialization failed|USER_INIT: .*FAILED|'
                r'USER_INIT: .*FAIL|service.*(?:failed|not ready|unready)|'
                r'namesvc.*failed|process_manager.*failed|BOOT_EVT.*event=CRASHED|'
                r'SERVICE_GRAPH.*(?:FAIL|INCOMPLETE)', re.I),
     'IPC_OR_SERVICE_INIT_FAILURE'),
    (re.compile(r'illegal instruction|undefined instruction|invalid opcode|'
                r'unsupported instruction', re.I), 'ILLEGAL_INSTRUCTION'),
    (re.compile(r'page fault|general protection fault|protection fault|'
                r'MMU fault|MPU (?:fault|violation|error)|PMP (?:fault|violation|error)|'
                r'access fault|stack overflow|guard page|'
                r'USER_EXCEPTION: program stopped', re.I), 'MEMORY_PROTECTION_FAILURE'),
    (re.compile(r'scheduler.*(?:failed|error|timeout)|sched_.*failed|'
                r'lock.*(?:timeout|deadlock)|spinlock.*panic|'
                r'CPU \d+ does not answer|does not answer|\bBOOT TIMEOUT\b|'
                r'\bSMP_STOP: CPU_STOPPED\b', re.I), 'SCHEDULER_OR_TIMEOUT'),
)
_GENERIC_FAILURE = re.compile(
    r'(?:\b(?:FAIL|FAILED|FATAL|ASSERT|ASSERTION)\b|^\s*(?:\[?ERROR\]?:|ERROR:)|'
    r'^\s*PANIC\b|\[\s*PANIC\s*\]|KERNEL PANIC)',
    re.I,
)
_BENIGN_COUNT = re.compile(
    r'\b(?:fail(?:ed|ures?)?|errors?)\s*[:=]\s*0\b|\b0\s+fail(?:ed|ures?)?\b|'
    r'\bpass=\d+\s+fail=0\b|\bFAIL:\s*0\b',
    re.I,
)
_EXPECTED_LINE_PATTERNS = (
    re.compile(r'SMP_STOP:\s*(?:CPU_STOPPED|OTHERS_CONTINUE|RECOVERED|FLUSH_REFUSED)'),
    re.compile(r'\[WATCHDOG\]\s+TEST:|\bIt restarted the machine\.|'
               r'RT_WATCHDOG:\s*(?:RESTARTED_THE_MACHINE|KICKED_IN_TIME)|'
               r'RT_SUPERVISION:\s*(?:SILENT_PROGRAM_FOUND|RESTART_LIMIT|SAFE_STATE|WORKS)'),
    re.compile(r'RT_PROGRAMS:\s*ISOLATED|USER_EXCEPTION:\s*program stopped'),
    re.compile(r'CONVEYOR:\s*SENSOR_STOPS|ENERGY:\s*.*REJECTION PASS'),
)
_EXPECTED_TARGET_SUFFIXES = ('_fault_headless', '_watchdog_headless')

_PANIC_HEADER = re.compile(
    r'^\s*(?:={5,}\s*KERNEL PANIC\s*={5,}|\[\s*PANIC\s*\]|'
    r'(?:KERNEL PANIC|PANIC)\s*:\s*(?P<msg>.*))$',
    re.I,
)
_PANIC_HEADER_WITH_MSG = re.compile(
    r'^\s*KERNEL PANIC\s*:\s*(?P<msg>.+)$|^\s*PANIC\s*:\s*(?P<msg2>.+)$',
    re.I,
)
_KEY_VALUE = re.compile(r'^\s*([A-Za-z_][A-Za-z0-9_ ()/-]*?)\s*:\s*(.*?)\s*$')
_HEX_TOKEN = re.compile(r'^0[xX]([0-9a-fA-F]+)$')
_DEC_TOKEN = re.compile(r'^[0-9]+$')

_FIELD_MAP = {
    'message': 'message',
    'cause': 'cause_description',
    'cause_code': 'cause_code',
    'core': 'cpu_id',
    'cpu': 'cpu_id',
    'thread': 'thread_id',
    'tid': 'thread_id',
    'process': 'process_id',
    'pid': 'process_id',
    'aspace': 'aspace_id',
    'active_aspace_id': 'aspace_id',
    'last_syscall': 'last_syscall',
    'fault_va': 'fault_address',
    'cr2': 'fault_address',
    'far_el1': 'fault_address',
    'stval': 'fault_address',
    'ip': 'instruction_pointer',
    'rip': 'instruction_pointer',
    'pc': 'instruction_pointer',
    'elr_el1': 'instruction_pointer',
    'sepc': 'instruction_pointer',
    'sp': 'stack_pointer',
    'rsp': 'stack_pointer',
    'vector': 'trap_cause',
    'error_code': 'trap_error_code',
    'cause (esr)': 'trap_cause',
    'esr_el1': 'trap_cause',
    'scause': 'trap_cause',
    'from_user': 'from_user',
    'last_fault_va': 'breadcrumb_fault_va',
    'last_trap': 'breadcrumb_trap',
    'last_exception_vector': 'breadcrumb_exception_vector',
}
_BREADCRUMB_FIELDS = {
    'last_syscall', 'breadcrumb_fault_va', 'breadcrumb_trap',
    'breadcrumb_exception_vector',
}
_NUMERIC_FIELDS = {
    'cause_code', 'cpu_id', 'thread_id', 'process_id', 'aspace_id',
    'last_syscall', 'fault_address', 'instruction_pointer', 'stack_pointer',
    'trap_cause', 'trap_error_code', 'from_user',
    'breadcrumb_fault_va', 'breadcrumb_trap', 'breadcrumb_exception_vector',
}

_SERVICE_READY = re.compile(
    r'NAMESVC_READY|PROCESS_MANAGER_READY|VM_MANAGER_READY|BOOT_CLASS_CORE_READY|'
    r'USER_INIT:\s*SERVICE_GRAPH_COMPLETE|BOOT_RUNTIME:\s*STABLE|'
    r'RT_RUNTIME:\s*STABLE|BOOT_HANDOFF:\s*VALIDATED|'
    r'BOOT_EVT\s+.*\bevent=READY\b|^\s*[A-Za-z0-9_.-]+:\s*READY\s*$|'
    r'\[BH-DIAG\] BOOT_STAGE stage=BOOT_SERVICE_HANDOFF status=SUCCEEDED',
    re.I,
)
_BOOT_PROGRESS = re.compile(
    r'BOOT_HANDOFF:|BOOT_MEMORY:|INIT_MODULE:|INIT_ELF:|INIT_ASPACE:|'
    r'INIT_THREAD:|USER_INIT:|BOOT_RUNTIME:|RT_PROGRAM|RT_SUPERVISOR|'
    r'BOOT_CLASS_CORE_READY|BOOT: kernel_main reached|\[BOOT\]|BOOT: pmm|BOOT: vmm|'
    r'\[BH-DIAG\]\s+BOOT_STAGE|Bharat-OS|RT_IMAGE:|RT_REGIONS:',
)
_BOOT_COMPLETE_PLAIN = re.compile(
    r'BOOT_RUNTIME:\s*STABLE|RT_RUNTIME:\s*STABLE|'
    r'Kernel loading successful - boot complete|^\s*BOOT_COMPLETE\s*$',
)
_RESET_LINE = re.compile(
    r'Rebooting system|restarted the machine|RT_WATCHDOG:\s*RESTARTED_THE_MACHINE|'
    r'\breset\b|Rebooting|Reboot requested|machine restart',
    re.I,
)
_HALT_LINE = re.compile(r'System halted\.|kernel halt|HALTED', re.I)
_SESSION_START_PATTERNS = (
    ('structured_stage', re.compile(
        r'^\[BH-DIAG\] BOOT_STAGE stage=BOOT_KERNEL_ENTRY\b')),
    ('boot_meta', re.compile(r'^\[BH-DIAG\]\s+BOOT_META\b')),
    ('boot_banner', re.compile(r'^\s*(?:Bharat-OS|BOOT: kernel_main reached)\s*$')),
)

_CAUSE_DESCRIPTIONS = {
    'x86_64': {
        6: 'illegal instruction (#UD)',
        8: 'double fault',
        12: 'stack fault',
        13: 'general protection fault',
        14: 'page fault',
    },
    'arm64': {
        0x20: 'instruction abort',
        0x21: 'instruction abort',
        0x24: 'data abort',
        0x25: 'data abort',
        0x3c: 'breakpoint',
    },
    'riscv': {
        1: 'instruction access fault',
        2: 'illegal instruction',
        3: 'breakpoint',
        5: 'load access fault',
        6: 'store/AMO access fault',
        7: 'store/AMO access fault',
        12: 'instruction page fault',
        13: 'load page fault',
        15: 'store/AMO page fault',
    },
}


def state_rank(state: str) -> int:
    return STATE_PRECEDENCE.get(state, 0)


def aggregate_state(states: Iterable[str]) -> str:
    best = NO_FAILURE_OBSERVED
    for state in states:
        if state_rank(state) > state_rank(best):
            best = state
    return best


def _snippet(text: str, limit: int = SNIPPET_LIMIT) -> str:
    clean = ''.join(ch if ch == '\t' or 32 <= ord(ch) < 127 else ' ' for ch in text)
    clean = re.sub(r'\s+', ' ', clean).strip()
    if len(clean) > limit:
        clean = clean[:limit - 3] + '...'
    return clean


def _markdown_escape(text: Any) -> str:
    value = str(text if text is not None else 'unknown')
    value = value.replace('\\', '\\\\').replace('|', '\\|')
    value = value.replace('\r', ' ').replace('\n', '<br>')
    return value


def _parse_int(raw: str, *, field: str, source_file: str, line_no: int,
               warnings: list[dict]) -> Optional[int]:
    value = raw.strip()
    # Kernel hex dumps sometimes have a short value padded with spaces.
    value = value.split()[0] if value else value
    if not value or value.lower() in ('unknown', 'n/a', 'na', 'none', '0x'):
        if value.lower().startswith('0x'):
            warnings.append({
                'source_file': source_file, 'line': line_no, 'field': field,
                'warning': f'invalid hexadecimal value {raw!r}',
            })
        return None
    match = _HEX_TOKEN.fullmatch(value)
    if match:
        try:
            return int(match.group(1), 16)
        except ValueError:
            pass
    if value.lower().startswith('0x') or re.search(r'[a-fA-F]', value):
        warnings.append({
            'source_file': source_file, 'line': line_no, 'field': field,
            'warning': f'invalid hexadecimal value {raw!r}',
        })
        return None
    if _DEC_TOKEN.fullmatch(value):
        try:
            return int(value, 10)
        except ValueError:
            pass
    warnings.append({
        'source_file': source_file, 'line': line_no, 'field': field,
        'warning': f'invalid numeric value {raw!r}',
    })
    return None


def read_log(path: Path, *, max_bytes: int = DEFAULT_MAX_BYTES,
             max_lines: int = DEFAULT_MAX_LINES,
             max_line: int = DEFAULT_MAX_LINE) -> dict:
    """Read a bounded serial log without loading unbounded memory."""
    result: dict[str, Any] = {
        'path': str(path),
        'name': path.name,
        'exists': path.exists(),
        'is_file': path.is_file(),
        'lines': [],
        'line_count': 0,
        'bytes_read': 0,
        'size_bytes': None,
        'truncated': False,
        'unsupported': False,
        'malformed_text': False,
        'warnings': [],
    }
    if not path.exists() or not path.is_file():
        result['warnings'].append('log file is missing or is not a regular file')
        return result
    try:
        result['size_bytes'] = path.stat().st_size
    except OSError as exc:
        result['warnings'].append(f'cannot stat log: {exc}')
        return result
    try:
        with path.open('rb') as stream:
            data = stream.read(max_bytes + 1)
    except OSError as exc:
        result['warnings'].append(f'cannot read log: {exc}')
        return result
    if len(data) > max_bytes:
        result['truncated'] = True
        result['warnings'].append(f'log exceeded {max_bytes} bytes; read was truncated')
        data = data[:max_bytes]
    result['bytes_read'] = len(data)
    if b'\x00' in data[:4096] or data.startswith((b'\xff\xfe', b'\xfe\xff')):
        result['unsupported'] = True
        result['warnings'].append('binary or UTF-16 content is not a supported serial log format')
        return result
    nul_count = data.count(b'\x00')
    if nul_count > 0:
        result['unsupported'] = True
        result['warnings'].append(f'log contains {nul_count} NUL bytes; unsupported text format')
        return result
    decoded = data.decode('utf-8', errors='replace')
    replacement_count = decoded.count('\ufffd')
    if replacement_count:
        result['malformed_text'] = True
        result['warnings'].append(
            f'log contains {replacement_count} invalid UTF-8 replacement characters'
        )
    if not decoded:
        result['warnings'].append('log file is empty')
        return result
    lines: list[str] = []
    for line_no, raw in enumerate(decoded.splitlines(), 1):
        if line_no > max_lines:
            result['truncated'] = True
            result['warnings'].append(f'log exceeded {max_lines} lines; read was truncated')
            break
        if len(raw) > max_line:
            result['malformed_text'] = True
            result['warnings'].append(
                f'line {line_no} exceeded {max_line} characters and was truncated'
            )
            raw = raw[:max_line]
        # Strip other control characters except tab; logs are text evidence only.
        if any((ord(ch) < 32 and ch != '\t') or ord(ch) == 127 for ch in raw):
            result['malformed_text'] = True
            result['warnings'].append(f'line {line_no} contains non-printable control characters')
            raw = ''.join(ch if ch == '\t' or 32 <= ord(ch) < 127 else ' ' for ch in raw)
        lines.append(raw)
    result['lines'] = lines
    result['line_count'] = len(lines)
    return result


def _infer_architecture(panic: dict, target_arch: Optional[str], lines_seen: list[str]) -> Optional[str]:
    if target_arch:
        return target_arch
    joined = '\n'.join(lines_seen[-80:])
    if re.search(r'RISC-V 32', joined, re.I):
        return 'riscv32'
    if re.search(r'ELR_EL1|FAR_EL1|ESR_EL1|ARM64|X29|\bPC:\s+0x', joined):
        return 'arm64'
    if re.search(r'SEPC|SCAUSE|RISC-V', joined):
        return 'riscv64'
    if re.search(r'\brip\b|\bcr2\b|\bCR2\b|RFLAGS|x86_64', joined, re.I):
        return 'x86_64'
    return None


def _cause_description(arch: Optional[str], cause_code: Optional[int],
                       explicit: Optional[str]) -> Optional[str]:
    if explicit:
        return explicit
    if cause_code is None:
        return None
    if arch == 'x86_64':
        return _CAUSE_DESCRIPTIONS['x86_64'].get(cause_code)
    if arch in ('arm64', 'aarch64') and cause_code > 0xFFFF:
        ec = (cause_code >> 26) & 0x3F
        return _CAUSE_DESCRIPTIONS['arm64'].get(ec)
    if arch in ('riscv64', 'riscv32'):
        code = cause_code & 0x7FFFFFFF if cause_code > 0xFFFF else cause_code
        # Interrupt bit is the top bit in the architectural encoding.
        if cause_code & (1 << 63):
            code = cause_code & ~(1 << 63)
        return _CAUSE_DESCRIPTIONS['riscv'].get(code)
    return None


def parse_panics(lines: list[str], *, source_file: str, target_arch: Optional[str] = None,
                 start_line: int = 1) -> dict:
    """Parse structured panic output without inventing unknown register values."""
    panics: list[dict] = []
    warnings: list[dict] = []
    consumed_lines: set[int] = set()
    current: Optional[dict] = None
    in_breadcrumbs = False
    session_started_at: Optional[int] = None
    arch = target_arch

    def new_panic(line_no: int, message: Optional[str], header: str) -> dict:
        nonlocal arch, session_started_at
        record = {
            'source_file': source_file,
            'line': line_no,
            'end_line': line_no,
            'header': _snippet(header),
            'message': message,
            'architecture': arch,
            'cpu_id': None,
            'thread_id': None,
            'process_id': None,
            'aspace_id': None,
            'instruction_pointer': None,
            'stack_pointer': None,
            'fault_address': None,
            'cause_code': None,
            'cause_description': None,
            'trap_cause': None,
            'trap_error_code': None,
            'last_syscall': None,
            'breadcrumbs': {},
            'field_lines': [],
            'missing_fields': [],
            'warnings': [],
            'category': None,
            'expected': False,
        }
        panics.append(record)
        return record

    for offset, line in enumerate(lines):
        line_no = start_line + offset
        # A new boot start closes any active panic record.
        if any(pattern.match(line) for _, pattern in _SESSION_START_PATTERNS[:2]):
            if current is not None and line_no > current['line']:
                current['end_line'] = line_no - 1
            current = None
            in_breadcrumbs = False

        header = _PANIC_HEADER.match(line)
        if header:
            msg = header.group('msg')
            explicit = _PANIC_HEADER_WITH_MSG.match(line)
            if explicit:
                msg = explicit.group('msg') or explicit.group('msg2') or ''
            message = _snippet(msg) if msg else None
            if current is None or current['line'] != line_no:
                if current is not None:
                    current['end_line'] = line_no - 1
                current = new_panic(line_no, message or None, line)
                consumed_lines.add(line_no)
            in_breadcrumbs = False
            continue

        if current is None:
            # Plain panic lines without the structured header still keep a record.
            plain = re.match(r'^\s*PANIC:\s*(.+)$', line, re.I)
            if plain:
                current = new_panic(line_no, _snippet(plain.group(1)), line)
                consumed_lines.add(line_no)
            continue

        current['end_line'] = line_no
        if re.search(r'---\s*Breadcrumbs\s*---', line, re.I):
            in_breadcrumbs = True
            consumed_lines.add(line_no)
            continue
        if re.search(r'^-{5,}$', line.strip()):
            in_breadcrumbs = False
            consumed_lines.add(line_no)
            continue
        if re.search(r'^={5,}$', line.strip()):
            consumed_lines.add(line_no)
            continue
        if in_breadcrumbs:
            kv = _KEY_VALUE.match(line)
            if kv:
                key_raw, value = kv.groups()
                field = _FIELD_MAP.get(key_raw.strip().lower())
                consumed_lines.add(line_no)
                if field in _NUMERIC_FIELDS:
                    parsed = _parse_int(value, field=field, source_file=source_file,
                                        line_no=line_no, warnings=warnings)
                    if parsed is not None:
                        current['breadcrumbs'][key_raw.strip().lower()] = parsed
                        current['field_lines'].append(line_no)
                        if field == 'last_syscall' and current['last_syscall'] is None:
                            current['last_syscall'] = parsed
                elif field:
                    current['breadcrumbs'][key_raw.strip().lower()] = _snippet(value, 120)
                    current['field_lines'].append(line_no)
                continue
        kv = _KEY_VALUE.match(line)
        if kv:
            key_raw, value = kv.groups()
            key = key_raw.strip().lower()
            field = _FIELD_MAP.get(key)
            if field is None:
                # Lines in a panic block such as stack frames or unknown fields
                # are not attached as panic fields.
                continue
            consumed_lines.add(line_no)
            current['field_lines'].append(line_no)
            if field in _NUMERIC_FIELDS:
                parsed = _parse_int(value, field=field, source_file=source_file,
                                    line_no=line_no, warnings=warnings)
                if parsed is not None:
                    if field not in _BREADCRUMB_FIELDS:
                        if (current.get(field) is None or current.get(field) == 0
                                or field in ('trap_cause', 'trap_error_code')):
                            current[field] = parsed
                    elif field == 'last_syscall' and current['last_syscall'] is None:
                        current['last_syscall'] = parsed
            elif field == 'message':
                if current['message'] is None:
                    current['message'] = _snippet(value)
            elif field == 'cause_description' and not current['cause_description']:
                current['cause_description'] = _snippet(value, 120)
            current['architecture'] = arch or _infer_architecture(current, target_arch, lines[:offset + 1])
            arch = current['architecture']
    if current is not None:
        current['end_line'] = min(start_line + len(lines) - 1, current['end_line'])

    for panic in panics:
        if panic['architecture'] is None:
            window = lines[max(0, panic['line'] - start_line - 20):
                           min(len(lines), panic['end_line'] - start_line + 15)]
            panic['architecture'] = _infer_architecture(panic, target_arch, window)
        derived_description = _cause_description(
            panic['architecture'], panic['cause_code'], None
        )
        reported_cause = (panic.get('cause_description') or '').strip().lower()
        if panic['cause_description'] is None or (
            derived_description and reported_cause in (
                'unhandled_kernel_trap', 'unknown', 'unknown_cause', 'panic', 'n/a'
            )
        ):
            panic['cause_description'] = derived_description
        if panic['cause_code'] is None:
            # Only use a trap cause register when it is a real observed value.
            for candidate in ('trap_cause',):
                if panic.get(candidate) is not None:
                    panic['cause_code'] = panic[candidate]
                    break
        if panic['cause_code'] is None:
            panic['cause_code'] = None
        missing = [
            field for field in (
                'message', 'cpu_id', 'thread_id', 'process_id', 'aspace_id',
                'instruction_pointer', 'stack_pointer', 'fault_address',
                'cause_code', 'cause_description', 'last_syscall',
            ) if panic.get(field) is None
        ]
        if not panic['breadcrumbs']:
            missing.append('breadcrumbs')
        panic['missing_fields'] = missing
        panic['warnings'] = [w for w in warnings if w['line'] >= panic['line']
                             and w['line'] <= panic['end_line']]
        panic['category'], panic['expected'] = classify_panic(panic)

    return {
        'panics': panics,
        'consumed_lines': consumed_lines,
        'warnings': warnings,
    }


def _line_expected(line: str, target: Optional[str], log_has_isolation: bool) -> bool:
    if target and target.lower().endswith(_EXPECTED_TARGET_SUFFIXES):
        if any(pattern.search(line) for pattern in _EXPECTED_LINE_PATTERNS):
            return True
    if re.search(r'\[WATCHDOG\]\s+TEST:|\bIt restarted the machine\.|'
                 r'RT_WATCHDOG:\s*RESTARTED_THE_MACHINE', line):
        return True
    if re.search(r'SMP_STOP:\s*(?:CPU_STOPPED|OTHERS_CONTINUE|RECOVERED|FLUSH_REFUSED)', line):
        return True
    if log_has_isolation and re.search(
        r'RT_PROGRAMS:\s*ISOLATED|USER_EXCEPTION:\s*program stopped', line
    ):
        return True
    return False


def classify_line(line: str, *, target: Optional[str] = None,
                  log_has_isolation: bool = False) -> Optional[dict]:
    """Classify a single serial line using source-verified expressions."""
    if not line.strip():
        return None
    expected = _line_expected(line, target, log_has_isolation)
    category: Optional[str] = None
    for pattern, candidate in _FAILURE_PATTERNS:
        if pattern.search(line):
            category = candidate
            break
    if category is None and _GENERIC_FAILURE.search(line) and not _BENIGN_COUNT.search(line):
        category = 'UNKNOWN_FAILURE'
    if category is None and expected:
        if re.search(r'WATCHDOG|restarted|RESTART', line, re.I):
            category = 'WATCHDOG_OR_RESET'
        elif re.search(r'USER_EXCEPTION|ISOLATED', line, re.I):
            category = 'MEMORY_PROTECTION_FAILURE'
        elif re.search(r'SMP_STOP', line):
            category = 'SMP_STARTUP_FAILURE'
    if category is None:
        return None
    expected = expected and any(p.search(line) for p in _EXPECTED_LINE_PATTERNS)
    reason = _classifier_reason(line, category)
    return {
        'category': category,
        'expected': expected,
        'text': _snippet(line),
        'reason': reason,
    }


def _classifier_reason(line: str, category: str) -> str:
    patterns = {
        'MISSING_BOOT_ARTIFACT': r'BOOT_FAIL:|module not found|INIT_LOAD_FAIL|ELF invalid|missing|No such file',
        'EMULATOR_OR_INFRASTRUCTURE': r'QEMU|qemu|KVM|Could not open|Address already in use',
        'MEMORY_ALLOCATION_FAILURE': r'PMM|VMM|ZSWAP|memory|alloc|K_ERR_NO|ENOMEM|OOM',
        'SMP_STARTUP_FAILURE': r'secondary|SMP|AP boot|CPU \d+ did not|smp_boot',
        'RT_DEADLINE_OR_BUDGET': r'TIME_BUDGET|deadline|budget|RT_SUPERVISOR_ERROR',
        'WATCHDOG_OR_RESET': r'watchdog|WATCHDOG|Restart|restart|Reboot|triple fault|reset',
        'IPC_OR_SERVICE_INIT_FAILURE': r'IPC|urpc|fabric|trap gate|USER_INIT|service|namesvc|process_manager|BOOT_EVT|SERVICE_GRAPH',
        'ILLEGAL_INSTRUCTION': r'illegal|undefined instruction|invalid opcode|unsupported instruction',
        'MEMORY_PROTECTION_FAILURE': r'page fault|protection fault|MMU|MPU|PMP|access fault|overflow|guard page|USER_EXCEPTION',
        'SCHEDULER_OR_TIMEOUT': r'scheduler|sched_|lock|spinlock|does not answer|TIMEOUT|SMP_STOP',
    }
    pattern = patterns.get(category)
    match = re.search(pattern, line, re.I) if pattern else None
    if match:
        return f'line matches verified {category} expression: {match.group(0)!r}'
    return f'line matches verified {category} expression'


def classify_panic(panic: dict) -> tuple[str, bool]:
    derived = _cause_description(
        panic.get('architecture'), panic.get('cause_code'), None
    )
    text = ' '.join(str(panic.get(key) or '') for key in (
        'message', 'cause_description', 'header'
    )) + ' ' + str(derived or '')
    expected = bool(panic.get('expected'))
    mapping = (
        (r'illegal instruction|undefined instruction|invalid opcode|#UD', 'ILLEGAL_INSTRUCTION'),
        (r'page fault|protection fault|general protection|access fault|data abort|'
         r'instruction abort|MPU|PMP|stack overflow|guard page', 'MEMORY_PROTECTION_FAILURE'),
        (r'out of memory|allocation|no memory|PMM initialization failed|'
         r'VMM initialization failed|ZSWAP initialization failed', 'MEMORY_ALLOCATION_FAILURE'),
        (r'secondary core|secondary CPU|AP boot|SMP startup|SMP_STOP', 'SMP_STARTUP_FAILURE'),
        (r'budget|deadline|overrun|RT overrun', 'RT_DEADLINE_OR_BUDGET'),
        (r'watchdog|reset|restart|reboot', 'WATCHDOG_OR_RESET'),
        (r'scheduler|spinlock|lock timeout|does not answer', 'SCHEDULER_OR_TIMEOUT'),
        (r'ipc|urpc|service|trap gate|fabric|process_manager|namesvc', 'IPC_OR_SERVICE_INIT_FAILURE'),
    )
    for pattern, category in mapping:
        if re.search(pattern, text, re.I):
            return category, expected
    return 'KERNEL_PANIC', expected


def _parse_boot_stages(lines: list[str], arch: Optional[str], profile: Optional[str],
                       required_stages: Optional[Iterable[str]] = None,
                       start_line: int = 1) -> dict:
    report, code = boot_evidence._parse_lines(
        lines, arch or 'unknown', profile or 'unknown',
        required_stages=required_stages,
    )
    stages: list[dict] = []
    for stage in report.get('stages', []):
        if 'line' not in stage:
            continue
        line_no = start_line + stage['line'] - 1
        match = boot_evidence.PAT.fullmatch(lines[stage['line'] - 1].strip()) \
            if 0 < stage['line'] <= len(lines) else None
        stages.append({
            'line': line_no,
            'stage': stage['stage'],
            'status': stage['result'],
            'timestamp_ns': int(match.group(3)) if match and match.group(3) else None,
        })
    return {'report': report, 'code': code, 'stages': stages}


def _session_starts(lines: list[str]) -> list[tuple[int, str]]:
    starts: list[tuple[int, str]] = []
    has_activity = False
    for index, line in enumerate(lines, 1):
        for kind, pattern in _SESSION_START_PATTERNS:
            if pattern.match(line):
                if not starts:
                    starts.append((index, kind))
                    has_activity = True
                elif index > starts[-1][0]:
                    # A repeated explicit boot start after boot activity is a
                    # reliable new-boot boundary.
                    previous_span = lines[starts[-1][0] - 1:index - 1]
                    if any(
                        _BOOT_COMPLETE_PLAIN.search(prev) or
                        _PANIC_HEADER.match(prev) or
                        _RESET_LINE.search(prev) or
                        _BOOT_PROGRESS.search(prev)
                        for prev in previous_span
                    ):
                        starts.append((index, kind))
                        has_activity = True
                break
        if not has_activity and _BOOT_PROGRESS.search(line):
            has_activity = True
    return starts or [(1, 'log_start')]


def _build_timeline(lines: list[str], *, source_file: str, target: Optional[str],
                    target_arch: Optional[str], panics: list[dict],
                    failure_events: list[dict], start_line: int = 1) -> dict:
    """Build one session timeline from already-classified events."""
    events: list[dict] = []
    last_stage: Optional[dict] = None
    first_failure: Optional[dict] = None
    last_ready: Optional[dict] = None
    reset_events: list[dict] = []
    panic_events: list[dict] = []
    preceding: list[dict] = []

    for offset, line in enumerate(lines):
        line_no = start_line + offset
        if _BOOT_PROGRESS.search(line):
            if _SERVICE_READY.search(line):
                item = {'line': line_no, 'source_file': source_file,
                        'kind': 'service_ready', 'text': _snippet(line)}
                events.append(item)
                last_ready = item
            match = boot_evidence.PAT.fullmatch(line.strip())
            if match and match.group(2) == 'SUCCEEDED':
                last_stage = {'line': line_no, 'source_file': source_file,
                              'kind': 'boot_stage', 'stage': match.group(1)}
        if _RESET_LINE.search(line):
            item = {'line': line_no, 'source_file': source_file,
                    'kind': 'reset_or_reboot', 'text': _snippet(line)}
            events.append(item)
            reset_events.append(item)
        if _HALT_LINE.search(line):
            events.append({'line': line_no, 'source_file': source_file,
                           'kind': 'halt', 'text': _snippet(line)})

    for panic in panics:
        item = {
            'line': panic['line'],
            'source_file': source_file,
            'kind': 'panic',
            'category': panic['category'],
            'expected': panic['expected'],
            'text': _snippet(panic.get('message') or panic.get('header') or 'panic'),
        }
        events.append(item)
        panic_events.append(item)

    for event in failure_events:
        item = {
            'line': event['line'],
            'source_file': source_file,
            'kind': 'failure',
            'category': event['category'],
            'expected': event['expected'],
            'text': _snippet(event['text']),
        }
        events.append(item)

    events.sort(key=lambda item: (item['line'], item['kind']))
    unexpected = [item for item in events if item['kind'] in ('failure', 'panic')
                  and not item.get('expected')]
    if unexpected:
        first_failure = unexpected[0]
    elif failure_events:
        first_failure = None

    if first_failure is not None:
        cut = first_failure['line'] - start_line
        for offset in range(max(0, cut - 12), cut):
            line = lines[offset]
            if not line.strip():
                continue
            if boot_evidence.PAT.fullmatch(line.strip()) or _BOOT_PROGRESS.search(line):
                preceding.append({
                    'line': start_line + offset,
                    'source_file': source_file,
                    'text': _snippet(line),
                })
        subsequent_resets = [item for item in reset_events
                             if item['line'] > first_failure['line']]
    else:
        subsequent_resets = reset_events

    return {
        'source_file': source_file,
        'start_line': start_line,
        'end_line': start_line + len(lines) - 1 if lines else start_line,
        'events': events,
        'last_successful_boot_stage': last_stage,
        'first_observed_failure': first_failure,
        'last_observed_service_ready_marker': last_ready,
        'panic_records': panic_events,
        'relevant_preceding_evidence': preceding,
        'subsequent_reset_or_reboot': subsequent_resets,
        'boot_boundary_ambiguous': False,
        'boundary_warnings': [],
    }


def _unstructured_boot_outcome(lines: list[str], *, malformed: bool,
                               truncated: bool, failure_before_complete: bool,
                               complete_lines: list[int]) -> dict:
    has_progress = any(_BOOT_PROGRESS.search(line) for line in lines)
    has_complete = bool(complete_lines)
    complete_line = complete_lines[-1] if complete_lines else None
    if malformed:
        boot = 'malformed'
    elif has_complete and has_progress and not failure_before_complete:
        boot = 'succeeded'
    elif has_progress and not failure_before_complete:
        boot = 'incomplete'
    elif failure_before_complete:
        boot = 'failed'
    else:
        boot = 'unknown'
    evidence_quality = (
        'malformed' if malformed else
        'truncated' if truncated else
        'complete' if boot == 'succeeded' else
        'incomplete'
    )
    return {
        'boot_outcome': boot,
        'runtime_outcome': 'failed' if failure_before_complete else (
            'healthy' if boot == 'succeeded' else 'unknown'
        ),
        'evidence_quality': evidence_quality,
        'boot_complete_line': complete_line,
        'has_boot_progress': has_progress,
    }


def _load_contract(contract_path: Optional[str], target: Optional[str]) -> Optional[dict]:
    if not contract_path:
        return None
    path = Path(contract_path)
    if not path.is_file():
        return {'_error': f'contract not found: {contract_path}'}
    if yaml is None:
        return {'_error': 'PyYAML is unavailable; contract check skipped'}
    try:
        data = yaml.safe_load(path.read_text(encoding='utf-8'))
    except Exception as exc:
        return {'_error': f'cannot parse contract: {exc}'}
    if not isinstance(data, dict) or not target:
        return {'_error': 'contract has no targets mapping or target was not provided'}
    targets = data.get('targets', {})
    if not isinstance(targets, dict):
        return {'_error': 'contract targets mapping is invalid'}
    config = targets.get(target)
    if not isinstance(config, dict):
        return {'_error': f'target {target!r} is not in boot contract'}
    if 'alias_of' in config:
        base = targets.get(config['alias_of'])
        if not isinstance(base, dict):
            return {'_error': f'alias target {config["alias_of"]!r} is not in boot contract'}
        merged = dict(base)
        merged['required'] = list(base.get('required', [])) + list(config.get('also_required', []))
        merged['forbidden'] = list(config.get('forbidden', base.get('forbidden', [])))
        merged['allowed_skip'] = list(base.get('allowed_skip', []))
        merged['summary'] = base.get('summary', {})
        config = merged
    return {'target': target, 'target_config': config}


def _run_contract_check(lines: list[str], contract: Optional[dict]) -> Optional[dict]:
    if not contract or '_error' in contract:
        return None
    try:
        from testing.check_boot_log import BootLogParser
        out, err = io.StringIO(), io.StringIO()
        try:
            with redirect_stdout(out), redirect_stderr(err):
                parser = BootLogParser(
                    {'targets': {contract['target']: contract['target_config']}},
                    contract['target'],
                    strict=False,
                )
                results = parser.parse(lines)
        except SystemExit:
            return {'_error': 'boot contract parser exited on invalid target configuration'}
        required_ok = all(results.get('required', {}).values())
        forbidden = list(results.get('forbidden_found', []))
        summary_required = contract['target_config'].get('summary', {}).get('required', False)
        summary_ok = bool(results.get('summary_pass', True))
        succeeded = required_ok and not forbidden and (summary_ok if summary_required else True)
        return {
            'target': contract['target'],
            'required_markers_ok': required_ok,
            'forbidden_markers_found': len(forbidden),
            'succeeded': succeeded,
        }
    except Exception as exc:
        return {'_error': f'contract check failed: {exc}'}


def analyze_log(path: Path, *, target: Optional[str] = None,
                arch: Optional[str] = None, profile: Optional[str] = None,
                commit: Optional[str] = None, ci_run: Optional[str] = None,
                contract_path: Optional[str] = None,
                max_bytes: int = DEFAULT_MAX_BYTES,
                max_lines: int = DEFAULT_MAX_LINES,
                max_line: int = DEFAULT_MAX_LINE,
                required_stages: Optional[Iterable[str]] = None) -> dict:
    """Analyze one retained serial log and return a JSON-serializable report."""
    source_file = path.name
    loaded = read_log(path, max_bytes=max_bytes, max_lines=max_lines, max_line=max_line)
    warnings = [{'source_file': source_file, 'warning': item} for item in loaded['warnings']]
    lines = loaded['lines']
    metadata = {
        'source_file': source_file,
        'path': str(path),
        'target': target or 'unknown',
        'architecture': arch or 'unknown',
        'profile': profile or 'unknown',
        'commit': commit or 'unknown',
        'ci_run': ci_run or 'unknown',
        'target_provided': bool(target),
        'architecture_provided': bool(arch),
        'profile_provided': bool(profile),
        'commit_provided': bool(commit),
        'ci_run_provided': bool(ci_run),
    }

    if not loaded['exists'] or not loaded['is_file']:
        return _empty_report(
            metadata, loaded, warnings, state=INCOMPLETE_EVIDENCE,
            category='MISSING_BOOT_ARTIFACT',
            detail='log file is missing or is not a regular file',
        )
    if loaded['unsupported']:
        return _empty_report(
            metadata, loaded, warnings, state=UNSUPPORTED_FORMAT,
            category='INSUFFICIENT_EVIDENCE',
            detail='log content is not a supported serial text format',
        )

    arch_for_parse = arch if arch and arch != 'unknown' else None
    panic_info = parse_panics(lines, source_file=source_file, target_arch=arch_for_parse)
    panics = panic_info['panics']
    consumed = panic_info['consumed_lines']
    warnings.extend(panic_info['warnings'])

    log_has_isolation = any(re.search(r'RT_PROGRAMS:\s*ISOLATED', line) for line in lines)

    failure_events: list[dict] = []
    expected_events: list[dict] = []
    for line_no, line in enumerate(lines, 1):
        if line_no in consumed:
            continue
        classified = classify_line(line, target=target, log_has_isolation=log_has_isolation)
        if classified:
            record = {'line': line_no, 'source_file': source_file, **classified}
            if record['expected']:
                expected_events.append(record)
            else:
                failure_events.append(record)
    for panic in panics:
        event = {
            'line': panic['line'],
            'source_file': source_file,
            'category': panic['category'],
            'expected': panic['expected'],
            'text': panic['message'] or panic['header'],
            'reason': 'structured kernel panic record',
        }
        if panic['expected']:
            expected_events.append(event)
        else:
            failure_events.append(event)
    failure_events.sort(key=lambda item: item['line'])
    expected_events.sort(key=lambda item: item['line'])

    # Reuse authoritative boot evidence rules when structured stage markers exist.
    structured_stage_lines = [
        line_no for line_no, line in enumerate(lines, 1)
        if boot_evidence.PAT.fullmatch(line.strip())
    ]
    structured_parse = None
    if structured_stage_lines:
        structured_parse = _parse_boot_stages(
            lines, arch, profile, required_stages=required_stages,
        )
        boot_report = structured_parse['report']
        structured_stages = structured_parse['stages']
        malformed = boot_report['result'] == 'malformed' or loaded['malformed_text']
        boot_outcome = boot_report.get('boot_outcome', 'incomplete')
        runtime_outcome = boot_report.get('runtime_outcome', 'unknown')
        evidence_quality = boot_report.get('evidence_quality', 'incomplete')
        missing_stages = boot_report.get('missing_mandatory_stages', [])
        first_failed_stage = boot_report.get('first_failed_stage')
        complete_lines = [
            item['line'] for item in structured_stages
            if item['stage'] == 'BOOT_COMPLETE' and item['status'] == 'SUCCEEDED'
        ]
    else:
        structured_stages = []
        complete_lines = [
            line_no for line_no, line in enumerate(lines, 1)
            if _BOOT_COMPLETE_PLAIN.search(line)
        ]
        first_failure_line = failure_events[0]['line'] if failure_events else None
        failure_before_complete = bool(
            first_failure_line is not None and complete_lines
            and first_failure_line < complete_lines[-1]
        )
        # A panic after completion is a runtime failure, not a boot failure.
        if first_failure_line is not None and complete_lines and first_failure_line > complete_lines[-1]:
            failure_before_complete = False
        parsed = _unstructured_boot_outcome(
            lines, malformed=loaded['malformed_text'], truncated=loaded['truncated'],
            failure_before_complete=failure_before_complete,
            complete_lines=complete_lines,
        )
        boot_outcome = parsed['boot_outcome']
        runtime_outcome = parsed['runtime_outcome']
        evidence_quality = parsed['evidence_quality']
        missing_stages = []
        first_failed_stage = None
        malformed = loaded['malformed_text']

    contract = _load_contract(contract_path, target)
    contract_result = _run_contract_check(lines, contract)
    if contract and '_error' in contract:
        warnings.append({'source_file': source_file, 'warning': contract['_error']})
    if contract_result and '_error' in contract_result:
        warnings.append({'source_file': source_file, 'warning': contract_result['_error']})
    if contract_result and contract_result.get('succeeded') is not None:
        # Contract required markers constrain boot success, but cannot override
        # positive failure evidence or malformed input.
        if not contract_result['succeeded'] and not failure_events and boot_outcome == 'succeeded':
            boot_outcome = 'incomplete'
            evidence_quality = 'incomplete'
            if runtime_outcome == 'healthy':
                runtime_outcome = 'unknown'

    # If the only positive evidence was an expected negative-test marker, keep
    # that evidence separate from an actual failure. A complete structured log
    # with only expected markers is a healthy boot with expected fault injection.
    if (
        expected_events
        and not failure_events
        and structured_parse is not None
        and complete_lines
        and structured_parse['report'].get('result') != 'malformed'
        and not structured_parse['report'].get('missing_mandatory_stages')
        and not loaded['truncated']
    ):
        boot_outcome = 'succeeded'
        runtime_outcome = 'expected_failure_injection'
        evidence_quality = 'complete'

    if loaded['truncated']:
        evidence_quality = 'truncated'
        if boot_outcome in ('succeeded', 'malformed'):
            boot_outcome = 'incomplete'
        if runtime_outcome in ('healthy', 'unknown'):
            runtime_outcome = 'unknown'

    # Distinguish later runtime failure from boot completion.
    complete_line = complete_lines[-1] if complete_lines else None
    runtime_failure_events = [
        event for event in failure_events
        if complete_line is not None and event['line'] > complete_line
    ]
    boot_failure_events = [
        event for event in failure_events
        if complete_line is None or event['line'] <= complete_line
    ]
    if runtime_failure_events:
        runtime_outcome = 'failed'
        if boot_outcome == 'succeeded':
            boot_outcome = 'succeeded'
    elif boot_failure_events:
        boot_outcome = 'failed'
        runtime_outcome = 'failed'
    elif boot_outcome == 'succeeded':
        runtime_outcome = 'healthy'

    first_failure_category = (
        boot_failure_events[0]['category'] if boot_failure_events else
        runtime_failure_events[0]['category'] if runtime_failure_events else
        None
    )
    if first_failure_category is None and failure_events:
        first_failure_category = failure_events[0]['category']
    if first_failure_category is None and structured_parse is not None:
        report_failure = structured_parse['report'].get('failure_category')
        if report_failure and report_failure not in (
            'NONE', 'EVIDENCE_INCOMPLETE', 'MALFORMED_EVIDENCE'
        ) and not str(report_failure).startswith('STAGE_FAILED:'):
            first_failure_category = report_failure
    if first_failure_category is None:
        if failure_events:
            first_failure_category = failure_events[0]['category']
        elif first_failed_stage:
            first_failure_category = 'UNKNOWN_FAILURE'
        elif boot_outcome == 'succeeded' and not expected_events:
            first_failure_category = 'NONE'
        elif expected_events and (boot_outcome == 'succeeded' or not structured_parse):
            first_failure_category = 'NONE'
        else:
            first_failure_category = 'INSUFFICIENT_EVIDENCE'

    if expected_events and first_failure_category == 'NONE' and not failure_events:
        runtime_outcome = 'expected_failure_injection' if boot_outcome == 'succeeded' else runtime_outcome

    # State rules. Missing markers alone never diagnose a specific kernel fault.
    if loaded['malformed_text']:
        state = MALFORMED_EVIDENCE
    elif loaded['truncated'] and not failure_events:
        state = INCOMPLETE_EVIDENCE
    elif not lines and loaded['size_bytes'] == 0:
        state = INCOMPLETE_EVIDENCE
    elif failure_events:
        # A failure before completion is a boot failure; a later panic is a
        # runtime failure. Both are FAILURE_OBSERVED.
        state = FAILURE_OBSERVED
    elif structured_parse is not None and structured_parse['report']['result'] == 'malformed':
        state = MALFORMED_EVIDENCE
    elif structured_parse is not None and structured_parse['report']['result'] == 'succeeded':
        state = NO_FAILURE_OBSERVED
    elif expected_events and (boot_outcome in ('succeeded',) or not structured_parse):
        state = NO_FAILURE_OBSERVED if boot_outcome == 'succeeded' else INCOMPLETE_EVIDENCE
    elif boot_outcome == 'succeeded' and evidence_quality == 'complete':
        state = NO_FAILURE_OBSERVED
    else:
        state = INCOMPLETE_EVIDENCE

    if state == INCOMPLETE_EVIDENCE and first_failure_category not in (
        'MISSING_BOOT_ARTIFACT', 'INSUFFICIENT_EVIDENCE', 'UNKNOWN_FAILURE'
    ):
        # Keep the category from explicit evidence if there was one; otherwise
        # report insufficient evidence rather than guessing a fault cause.
        if not failure_events and not first_failed_stage:
            first_failure_category = 'INSUFFICIENT_EVIDENCE'
    if state == NO_FAILURE_OBSERVED and not expected_events:
        first_failure_category = 'NONE'

    # Sessions: split only on reliable boot-start markers.
    starts = _session_starts(lines)
    timeline_sessions: list[dict] = []
    sessions: list[dict] = []
    for session_index, (start_idx, boundary) in enumerate(starts):
        end_idx = (starts[session_index + 1][0] - 1
                   if session_index + 1 < len(starts) else len(lines))
        slice_lines = lines[start_idx - 1:end_idx]
        session_panics = [
            panic for panic in panics
            if start_idx <= panic['line'] <= end_idx
        ]
        session_failures = [
            event for event in failure_events
            if start_idx <= event['line'] <= end_idx
        ]
        timeline = _build_timeline(
            slice_lines, source_file=source_file, target=target,
            target_arch=arch_for_parse, panics=session_panics,
            failure_events=session_failures, start_line=start_idx,
        )
        timeline['boundary'] = boundary
        # A crash line after a reset but before a new boot start is not
        # correlated with the old crash automatically.
        resets = timeline['subsequent_reset_or_reboot']
        panics_after_reset = [
            panic for panic in session_panics
            if resets and panic['line'] > resets[0]['line']
        ]
        if panics_after_reset and session_index == len(starts) - 1:
            timeline['boot_boundary_ambiguous'] = True
            timeline['boundary_warnings'].append(
                'failure observed after reset/reboot without a reliable new boot start'
            )
        # Session-local boot outcome from structured stages in this slice.
        session_stage_lines = [
            match for match in (boot_evidence.PAT.fullmatch(l.strip()) for l in slice_lines)
            if match
        ]
        complete_at_lines = [
            start_idx + offset for offset, line in enumerate(slice_lines)
            if boot_evidence.PAT.fullmatch(line.strip())
            and boot_evidence.PAT.fullmatch(line.strip()).group(1) == 'BOOT_COMPLETE'
            and boot_evidence.PAT.fullmatch(line.strip()).group(2) == 'SUCCEEDED'
        ]
        if not complete_at_lines:
            complete_at_lines = [
                start_idx + offset for offset, line in enumerate(slice_lines)
                if _BOOT_COMPLETE_PLAIN.search(line)
            ]
        session_failed_stage = any(m.group(2) == 'FAILED' for m in session_stage_lines)
        failures_before_complete = bool(
            session_failures and complete_at_lines
            and min(e['line'] for e in session_failures) < complete_at_lines[-1]
        )
        if session_failed_stage or failures_before_complete:
            session_boot = 'failed'
        elif complete_at_lines and any(_BOOT_PROGRESS.search(line) for line in slice_lines):
            session_boot = 'succeeded'
        elif any(_BOOT_PROGRESS.search(line) for line in slice_lines):
            session_boot = 'incomplete'
        else:
            session_boot = 'unknown'
        session_runtime = (
            'failed' if any(not e['expected'] for e in session_failures)
            else ('healthy' if session_boot == 'succeeded' else 'unknown')
        )
        session = {
            'session_id': session_index,
            'source_file': source_file,
            'start_line': start_idx,
            'end_line': end_idx,
            'boundary_evidence': boundary,
            'boot_outcome': session_boot,
            'runtime_outcome': session_runtime,
            'panic_count': len(session_panics),
            'failure_count': len(session_failures),
            'timeline': timeline,
        }
        sessions.append(session)
        timeline_sessions.append(timeline)

    timeline = {
        'source_file': source_file,
        'session_count': len(sessions),
        'multiple_sessions_detected': len(sessions) > 1,
        'sessions': sessions,
    }

    # Crash records and deterministic fingerprints.
    crash_records = build_crash_records(
        panics=panics, failure_events=failure_events, metadata=metadata,
        sessions=sessions,
    )

    hints = build_hints(
        category=first_failure_category,
        panics=panics,
        failure_events=failure_events,
        boot_outcome=boot_outcome,
        runtime_outcome=runtime_outcome,
        missing_stages=missing_stages,
    )

    return {
        'schema_version': SCHEMA_VERSION,
        'source_file': source_file,
        'path': str(path),
        'state': state,
        'boot_outcome': boot_outcome,
        'runtime_outcome': runtime_outcome,
        'evidence_quality': evidence_quality,
        'failure_category': first_failure_category,
        'metadata': metadata,
        'missing_metadata': [
            key for key in ('target', 'architecture', 'profile', 'commit', 'ci_run')
            if metadata.get(f'{key}_provided') is False
        ],
        'boot_evidence': {
            'result': structured_parse['report']['result'] if structured_parse else None,
            'boot_outcome': boot_outcome,
            'runtime_outcome': runtime_outcome,
            'evidence_quality': evidence_quality,
            'last_successful_stage': (
                structured_parse['report'].get('last_successful_stage')
                if structured_parse else None
            ),
            'first_failed_stage': first_failed_stage,
            'missing_mandatory_stages': missing_stages,
            'stages': structured_stages,
            'malformed': malformed,
            'truncated': loaded['truncated'],
            'contract': contract_result,
        },
        'panics': panics,
        'panic_count': len(panics),
        'failure_events': failure_events,
        'expected_events': expected_events,
        'timeline': timeline,
        'crash_records': crash_records,
        'hints': hints,
        'warnings': warnings,
        'input': {
            'size_bytes': loaded['size_bytes'],
            'bytes_read': loaded['bytes_read'],
            'line_count': loaded['line_count'],
            'truncated': loaded['truncated'],
            'unsupported': loaded['unsupported'],
            'malformed_text': loaded['malformed_text'],
        },
    }


def _empty_report(metadata: dict, loaded: dict, warnings: list[dict], *,
                  state: str, category: str, detail: str) -> dict:
    return {
        'schema_version': SCHEMA_VERSION,
        'source_file': metadata['source_file'],
        'path': metadata['path'],
        'state': state,
        'boot_outcome': 'unknown',
        'runtime_outcome': 'unknown',
        'evidence_quality': 'incomplete',
        'failure_category': category,
        'detail': detail,
        'metadata': metadata,
        'missing_metadata': [
            key for key in ('target', 'architecture', 'profile', 'commit', 'ci_run')
            if metadata.get(f'{key}_provided') is False
        ],
        'boot_evidence': {
            'result': None,
            'boot_outcome': 'unknown',
            'runtime_outcome': 'unknown',
            'evidence_quality': 'incomplete',
            'last_successful_stage': None,
            'first_failed_stage': None,
            'missing_mandatory_stages': [],
            'stages': [],
            'malformed': False,
            'truncated': loaded.get('truncated', False),
            'contract': None,
        },
        'panics': [],
        'panic_count': 0,
        'failure_events': [],
        'expected_events': [],
        'timeline': {
            'source_file': metadata['source_file'],
            'session_count': 0,
            'multiple_sessions_detected': False,
            'sessions': [],
        },
        'crash_records': [],
        'hints': [{
            'hypothesis': f'Evidence is insufficient: {detail}',
            'basis_evidence_lines': [],
            'confidence': 'hypothesis',
        }],
        'warnings': warnings,
        'input': {
            'size_bytes': loaded.get('size_bytes'),
            'bytes_read': loaded.get('bytes_read', 0),
            'line_count': 0,
            'truncated': loaded.get('truncated', False),
            'unsupported': loaded.get('unsupported', False),
            'malformed_text': loaded.get('malformed_text', False),
        },
    }


def normalize_crash_message(text: Optional[str]) -> str:
    if not text:
        return 'unknown'
    value = str(text).lower()
    value = re.sub(r'0x[0-9a-f]+', '<addr>', value)
    value = re.sub(r'\b[0-9a-f]{8,}\b', '<hex>', value)
    value = re.sub(r'\b\d+\b', '<n>', value)
    value = re.sub(r'\s+', ' ', value).strip()
    return value[:160] or 'unknown'


def crash_fingerprint(*, category: str, cause_code: Optional[int],
                      cause_description: Optional[str], message: Optional[str],
                      architecture: Optional[str]) -> str:
    """Stable fingerprint that excludes raw instruction/fault addresses.

    Raw PC/IP/SP/fault addresses are useful evidence fields in the report, but
    they are never part of the fingerprint because equal addresses in different
    binaries are not the same crash location.
    """
    payload = {
        'category': category,
        'architecture': architecture or 'unknown',
        'cause_code': cause_code,
        'cause_description': normalize_crash_message(cause_description),
        'message': normalize_crash_message(message),
    }
    encoded = json.dumps(payload, sort_keys=True, separators=(',', ':')).encode('utf-8')
    return hashlib.sha256(encoded).hexdigest()[:32]


def heuristic_fingerprint(*, category: str, cause_description: Optional[str],
                          message: Optional[str]) -> str:
    """Coarser similarity fingerprint; excludes architecture and numeric codes."""
    msg = normalize_crash_message(message)
    # Architecture-specific cause names (page fault vs data abort) differ while
    # the category and message can still be similar, so heuristic similarity
    # uses the semantic message and category, not register-level details.
    words = [w for w in re.findall(r'[a-z_][a-z0-9_]{2,}', msg)
             if w not in {'unknown', 'the', 'and', 'with', 'from', 'this', 'that'}]
    payload = {
        'category': category,
        'words': sorted(set(words))[:12],
    }
    encoded = json.dumps(payload, sort_keys=True, separators=(',', ':')).encode('utf-8')
    return hashlib.sha256(encoded).hexdigest()[:32]


def build_crash_records(*, panics: list[dict], failure_events: list[dict],
                        metadata: dict, sessions: list[dict]) -> list[dict]:
    records: list[dict] = []
    for panic in panics:
        session_id = 0
        for session in sessions:
            if session['start_line'] <= panic['line'] <= session['end_line']:
                session_id = session['session_id']
                break
        record = {
            'kind': 'panic',
            'source_file': metadata['source_file'],
            'line': panic['line'],
            'session_id': session_id,
            'category': panic['category'],
            'architecture': panic.get('architecture'),
            'message': panic.get('message'),
            'cause_code': panic.get('cause_code'),
            'cause_description': panic.get('cause_description'),
            'expected': panic['expected'],
            'context': {
                'target': metadata['target'],
                'profile': metadata['profile'],
                'commit': metadata['commit'],
                'ci_run': metadata['ci_run'],
            },
            'raw_addresses_excluded_from_fingerprint': [
                key for key in ('instruction_pointer', 'stack_pointer', 'fault_address')
                if panic.get(key) is not None
            ],
        }
        record['fingerprint'] = crash_fingerprint(
            category=record['category'], cause_code=record['cause_code'],
            cause_description=record['cause_description'],
            message=record['message'], architecture=record['architecture'],
        )
        record['heuristic_fingerprint'] = heuristic_fingerprint(
            category=record['category'], cause_description=record['cause_description'],
            message=record['message'],
        )
        records.append(record)
    if not panics:
        for event in failure_events[:1]:
            session_id = 0
            for session in sessions:
                if session['start_line'] <= event['line'] <= session['end_line']:
                    session_id = session['session_id']
                    break
            record = {
                'kind': 'failure_line',
                'source_file': metadata['source_file'],
                'line': event['line'],
                'session_id': session_id,
                'category': event['category'],
                'architecture': metadata['architecture'],
                'message': event['text'],
                'cause_code': None,
                'cause_description': None,
                'expected': event['expected'],
                'context': {
                    'target': metadata['target'],
                    'profile': metadata['profile'],
                    'commit': metadata['commit'],
                    'ci_run': metadata['ci_run'],
                },
                'raw_addresses_excluded_from_fingerprint': [],
            }
            record['fingerprint'] = crash_fingerprint(
                category=record['category'], cause_code=None,
                cause_description=event['category'], message=event['text'],
                architecture=record['architecture'],
            )
            record['heuristic_fingerprint'] = heuristic_fingerprint(
                category=record['category'], cause_description=event['category'],
                message=event['text'],
            )
            records.append(record)
    # Flag duplicate records within one log/session without dropping evidence.
    seen: dict[tuple[str, int, str], int] = {}
    for record in records:
        key = (record['source_file'], record['session_id'], record['fingerprint'])
        count = seen.get(key, 0)
        record['duplicate_record'] = count > 0
        if count:
            record['duplicate_of_line'] = next(
                item['line'] for item in records
                if item is not record
                and (item['source_file'], item['session_id'], item['fingerprint']) == key
            )
        seen[key] = count + 1
    return records


def build_hints(*, category: Optional[str], panics: list[dict],
                failure_events: list[dict], boot_outcome: str,
                runtime_outcome: str, missing_stages: list[str]) -> list[dict]:
    evidence_lines = []
    for item in failure_events[:4]:
        evidence_lines.append(f"{item['source_file']}:{item['line']}")
    for panic in panics[:4]:
        evidence_lines.append(f"{panic['source_file']}:{panic['line']}")
    hints_by_category = {
        'KERNEL_PANIC': (
            'Hypothesis: inspect the structured panic context, trap frame and '
            'the last boundary crossed before the panic.'
        ),
        'MEMORY_PROTECTION_FAILURE': (
            'Hypothesis: inspect fault address permissions, address-space mappings '
            'and page-table or MPU/PMP region setup.'
        ),
        'ILLEGAL_INSTRUCTION': (
            'Hypothesis: inspect ISA flags, compiler output and instruction alignment '
            'for the affected build.'
        ),
        'MEMORY_ALLOCATION_FAILURE': (
            'Hypothesis: inspect memory budget, allocator reservations and boot memory layout.'
        ),
        'SMP_STARTUP_FAILURE': (
            'Hypothesis: inspect secondary CPU bring-up, release sequencing and firmware handoff.'
        ),
        'SCHEDULER_OR_TIMEOUT': (
            'Hypothesis: inspect scheduler/lock wait limits, tick progress and CPU silence handling.'
        ),
        'IPC_OR_SERVICE_INIT_FAILURE': (
            'Hypothesis: inspect service graph dependencies, endpoint setup and readiness markers.'
        ),
        'WATCHDOG_OR_RESET': (
            'Hypothesis: inspect watchdog arm/kick timing and reset-cause evidence from the prior boot.'
        ),
        'RT_DEADLINE_OR_BUDGET': (
            'Hypothesis: inspect real-time thread budgets and execution time before the deadline.'
        ),
        'MISSING_BOOT_ARTIFACT': (
            'Hypothesis: inspect init module packaging, ELF validity and boot handoff artifacts.'
        ),
        'EMULATOR_OR_INFRASTRUCTURE': (
            'Hypothesis: inspect emulator version, machine options, firmware and host timeout settings.'
        ),
        'UNKNOWN_FAILURE': (
            'Hypothesis: evidence shows a positive failure but does not identify the cause; '
            'inspect surrounding serial output.'
        ),
        'INSUFFICIENT_EVIDENCE': (
            'Hypothesis: evidence is insufficient to diagnose a kernel fault; '
            'collect a complete serial log around the last successful stage.'
        ),
    }
    hints: list[dict] = []
    text = hints_by_category.get(category or 'INSUFFICIENT_EVIDENCE')
    if text:
        hints.append({
            'hypothesis': text,
            'basis_evidence_lines': evidence_lines,
            'confidence': 'hypothesis',
        })
    if category is None and boot_outcome == 'succeeded' and not panics:
        hints.append({
            'hypothesis': 'No failure is observed in the retained evidence. '
                          'This is an offline log result, not a runtime qualification claim.',
            'basis_evidence_lines': [],
            'confidence': 'hypothesis',
        })
    if missing_stages:
        hints.append({
            'hypothesis': 'Hypothesis: the log is incomplete because mandatory boot stages '
                          'are missing: ' + ', '.join(missing_stages),
            'basis_evidence_lines': evidence_lines,
            'confidence': 'hypothesis',
        })
    return hints


def group_crashes(log_reports: list[dict]) -> dict:
    exact: dict[str, dict] = {}
    heuristic: dict[str, dict] = {}
    for report in log_reports:
        for record in report.get('crash_records', []):
            if record.get('duplicate_record') and record.get('expected'):
                # Expected duplicate test markers are still kept in records;
                # grouping counts unique occurrences.
                pass
            fp = record['fingerprint']
            hfp = record['heuristic_fingerprint']
            context = record.get('context', {})
            occurrence = {
                'log': record['source_file'],
                'line': record['line'],
                'session_id': record['session_id'],
                'architecture': record.get('architecture'),
                'target': context.get('target'),
                'profile': context.get('profile'),
                'commit': context.get('commit'),
                'ci_run': context.get('ci_run'),
                'category': record.get('category'),
                'duplicate_record': bool(record.get('duplicate_record')),
            }
            group = exact.setdefault(fp, {
                'fingerprint': fp,
                'category': record.get('category'),
                'cause_code': record.get('cause_code'),
                'cause_description': record.get('cause_description'),
                'message': normalize_crash_message(record.get('message')),
                'occurrences': [],
                'unique_occurrences': 0,
                'commits': [],
                'targets': [],
                'architectures': [],
                'profiles': [],
                'ci_runs': [],
                'log_count': 0,
            })
            group['occurrences'].append(occurrence)
            if not occurrence['duplicate_record']:
                group['unique_occurrences'] += 1
            heuristic.setdefault(hfp, {
                'heuristic_fingerprint': hfp,
                'category': record.get('category'),
                'occurs_in_multiple_architectures': False,
                'occurs_in_multiple_commits': False,
                'occurs_in_multiple_targets': False,
                'exact_fingerprints': [],
                'occurrences': [],
                'unique_occurrences': 0,
                'commits': [],
                'targets': [],
                'architectures': [],
                'profiles': [],
                'ci_runs': [],
                'log_count': 0,
            })
            hgroup = heuristic[hfp]
            hgroup['occurrences'].append(occurrence)
            if not occurrence['duplicate_record']:
                hgroup['unique_occurrences'] += 1
            if fp not in hgroup['exact_fingerprints']:
                hgroup['exact_fingerprints'].append(fp)

    def summarize(group: dict, *, heuristic_group: bool = False) -> dict:
        occ = group['occurrences']
        commits = sorted({str(o['commit']) for o in occ if o.get('commit') not in (None, 'unknown')})
        targets = sorted({str(o['target']) for o in occ if o.get('target') not in (None, 'unknown')})
        arches = sorted({str(o['architecture']) for o in occ if o.get('architecture') not in (None, 'unknown')})
        profiles = sorted({str(o['profile']) for o in occ if o.get('profile') not in (None, 'unknown')})
        runs = sorted({str(o['ci_run']) for o in occ if o.get('ci_run') not in (None, 'unknown')})
        logs = sorted({o['log'] for o in occ})
        group['commits'] = commits
        group['targets'] = targets
        group['architectures'] = arches
        group['profiles'] = profiles
        group['ci_runs'] = runs
        group['log_count'] = len(logs)
        if heuristic_group:
            group['occurs_in_multiple_architectures'] = len(arches) > 1
            group['occurs_in_multiple_commits'] = len(commits) > 1
            group['occurs_in_multiple_targets'] = len(targets) > 1
        group['occurrences'] = sorted(occ, key=lambda o: (
            o['log'], o['line'], o['session_id'], o['duplicate_record']
        ))
        return group

    exact_groups = [
        summarize(group) for _, group in sorted(exact.items())
    ]
    heuristic_groups = [
        summarize(group, heuristic_group=True) for _, group in sorted(heuristic.items())
    ]
    return {
        'exact': exact_groups,
        'heuristic': heuristic_groups,
        'note': 'Exact groups use observed crash semantics and architecture and exclude raw '
                'instruction, stack and fault addresses. Heuristic groups are reported '
                'separately and ignore architecture and numeric details.',
    }


def _report_state_for_markdown(report: dict) -> str:
    return str(report.get('state', INCOMPLETE_EVIDENCE))


def format_markdown(payload: dict) -> str:
    logs = payload.get('logs', [])
    lines = [
        '# Bharat-OS Offline Fault Diagnostics Report',
        '',
        f"- **State**: `{payload.get('state')}`",
        f"- **Logs analyzed**: {len(logs)}",
        '- **Scope note**: offline retained-log analysis only. Missing fields are '
        '`unknown`; no register value or runtime qualification is inferred. '
        'Investigation hints are hypotheses, not confirmed root causes.',
        '',
        '## Log Summary',
        '',
        '| Log | Target | Arch | State | Boot | Runtime | Failure Category | Panics |',
        '|---|---|---|---|---|---|---|---:|',
    ]
    for report in logs:
        meta = report.get('metadata', {})
        lines.append(
            '| ' + ' | '.join(_markdown_escape(value) for value in (
                report.get('source_file'),
                meta.get('target'),
                meta.get('architecture'),
                report.get('state'),
                report.get('boot_outcome'),
                report.get('runtime_outcome'),
                report.get('failure_category'),
                report.get('panic_count'),
            )) + ' |'
        )
    lines += ['', '## Panic Details', '']
    any_panic = False
    for report in logs:
        for panic in report.get('panics', []):
            any_panic = True
            lines += [
                f"### {report.get('source_file')}:{panic.get('line')} "
                f"({_markdown_escape(panic.get('architecture') or 'unknown')})",
                '',
                f"- **Category**: `{panic.get('category')}` "
                f"(expected={panic.get('expected')})",
                f"- **Message**: {_markdown_escape(panic.get('message') or 'unknown')}",
                f"- **Cause code**: `{panic.get('cause_code') if panic.get('cause_code') is not None else 'unknown'}`",
                f"- **Cause description**: {_markdown_escape(panic.get('cause_description') or 'unknown')}",
                f"- **CPU / thread / process / aspace**: "
                f"`{panic.get('cpu_id')}` / `{panic.get('thread_id')}` / "
                f"`{panic.get('process_id')}` / `{panic.get('aspace_id')}`",
                f"- **Instruction pointer**: `{panic.get('instruction_pointer')}`",
                f"- **Stack pointer**: `{panic.get('stack_pointer')}`",
                f"- **Fault address**: `{panic.get('fault_address')}`",
                f"- **Last syscall**: `{panic.get('last_syscall')}`",
                f"- **Missing fields (unknown)**: "
                f"{_markdown_escape(', '.join(panic.get('missing_fields', [])) or 'none')}",
                '',
            ]
    if not any_panic:
        lines += ['No structured panic record was observed.', '']

    lines += ['## Failure Classification and Timeline', '']
    for report in logs:
        lines += [
            f"### {report.get('source_file')}",
            '',
            f"- State: `{_report_state_for_markdown(report)}`",
            f"- Boot outcome: `{report.get('boot_outcome')}`",
            f"- Runtime outcome: `{report.get('runtime_outcome')}`",
            f"- Evidence quality: `{report.get('evidence_quality')}`",
            f"- Failure category: `{report.get('failure_category')}`",
            '',
        ]
        timeline = report.get('timeline', {})
        for session in timeline.get('sessions', []):
            lines += [
                f"#### Session {session.get('session_id')} "
                f"({session.get('source_file')}:{session.get('start_line')}-{session.get('end_line')})",
                '',
                f"- Boundary evidence: `{session.get('boundary_evidence')}` "
                f"(ambiguous={session.get('timeline', {}).get('boot_boundary_ambiguous')})",
                f"- Boot outcome: `{session.get('boot_outcome')}`; "
                f"runtime outcome: `{session.get('runtime_outcome')}`",
            ]
            timeline_data = session.get('timeline', {})
            first = timeline_data.get('first_observed_failure')
            if first:
                lines.append(
                    f"- First observed failure: line {first.get('line')} "
                    f"`{first.get('category')}` — {_markdown_escape(first.get('text'))}"
                )
            else:
                lines.append('- First observed failure: none observed')
            last_ready = timeline_data.get('last_observed_service_ready_marker')
            if last_ready:
                lines.append(
                    f"- Last service readiness marker: line {last_ready.get('line')} "
                    f"— {_markdown_escape(last_ready.get('text'))}"
                )
            last_stage = timeline_data.get('last_successful_boot_stage')
            if last_stage:
                lines.append(
                    f"- Last successful boot stage: `{last_stage.get('stage')}` "
                    f"at line {last_stage.get('line')}"
                )
            preceding = timeline_data.get('relevant_preceding_evidence', [])
            if preceding:
                lines.append('- Relevant preceding evidence:')
                for item in preceding[-6:]:
                    lines.append(
                        f"  - line {item.get('line')}: {_markdown_escape(item.get('text'))}"
                    )
            resets = timeline_data.get('subsequent_reset_or_reboot', [])
            if resets:
                lines.append('- Subsequent reset/reboot evidence:')
                for item in resets:
                    lines.append(
                        f"  - line {item.get('line')}: {_markdown_escape(item.get('text'))}"
                    )
            lines.append('')
        if report.get('expected_events'):
            lines += ['Expected negative-test or fault-injection evidence:', '']
            for event in report['expected_events']:
                lines.append(
                    f"- `{event.get('category')}` expected at line {event.get('line')}: "
                    f"{_markdown_escape(event.get('text'))}"
                )
            lines.append('')

    lines += ['## Crash Groups', '']
    groups = payload.get('crash_groups', {})
    lines += ['### Exact groups', '']
    if groups.get('exact'):
        lines += ['| Fingerprint | Category | Unique | Logs | Commits | Targets | Architectures |',
                  '|---|---|---:|---:|---|---|---|']
        for group in groups['exact']:
            lines.append(
                '| ' + ' | '.join(_markdown_escape(value) for value in (
                    group['fingerprint'],
                    group.get('category'),
                    group.get('unique_occurrences'),
                    group.get('log_count'),
                    ', '.join(group.get('commits', [])) or 'unknown',
                    ', '.join(group.get('targets', [])) or 'unknown',
                    ', '.join(group.get('architectures', [])) or 'unknown',
                )) + ' |'
            )
    else:
        lines.append('No exact crash group was formed.')
    lines += ['', '### Heuristic groups (separate from exact groups)', '']
    if groups.get('heuristic'):
        lines += ['| Heuristic fingerprint | Category | Unique | Architectures | Commits | Note |',
                  '|---|---|---:|---|---|---|']
        for group in groups['heuristic']:
            note = ('heuristic similarity only; review evidence before merging causes')
            lines.append(
                '| ' + ' | '.join(_markdown_escape(value) for value in (
                    group['heuristic_fingerprint'],
                    group.get('category'),
                    group.get('unique_occurrences'),
                    ', '.join(group.get('architectures', [])) or 'unknown',
                    ', '.join(group.get('commits', [])) or 'unknown',
                    note,
                )) + ' |'
            )
    else:
        lines.append('No heuristic crash group was formed.')
    lines += ['', '## Investigation Hints (Hypotheses, Not Confirmed Root Causes)', '']
    for report in logs:
        for hint in report.get('hints', []):
            lines.append(f"- **{_markdown_escape(hint.get('hypothesis'))}** "
                         f"(confidence: {_markdown_escape(hint.get('confidence'))}; "
                         f"basis: {_markdown_escape(', '.join(hint.get('basis_evidence_lines', [])) or 'none')})")
    if not any(report.get('hints') for report in logs):
        lines.append('No hints were produced.')
    lines += ['', '## Evidence Limits and Warnings', '',
              '- Raw memory dumps and unrestricted raw log lines are not included by default.',
              '- Missing markers alone never produce a specific kernel fault diagnosis.',
              '- Register values are reported only when they are present in the serial output.',
              '']
    for report in logs:
        for warning in report.get('warnings', []):
            lines.append(
                f"- {report.get('source_file')}: "
                f"{_markdown_escape(json.dumps(warning, sort_keys=True))}"
            )
    if not any(report.get('warnings') for report in logs):
        lines.append('- No warnings.')
    return '\n'.join(lines).rstrip() + '\n'


def summary_rows(payload: dict) -> list[dict]:
    rows = []
    for report in payload.get('logs', []):
        meta = report.get('metadata', {})
        first_failure = None
        sessions = report.get('timeline', {}).get('sessions', [])
        for session in sessions:
            item = session.get('timeline', {}).get('first_observed_failure')
            if item:
                first_failure = item
                break
        records = report.get('crash_records', [])
        rows.append({
            'log': report.get('source_file'),
            'path': report.get('path'),
            'target': meta.get('target', 'unknown'),
            'architecture': meta.get('architecture', 'unknown'),
            'profile': meta.get('profile', 'unknown'),
            'commit': meta.get('commit', 'unknown'),
            'ci_run': meta.get('ci_run', 'unknown'),
            'state': report.get('state'),
            'boot_outcome': report.get('boot_outcome'),
            'runtime_outcome': report.get('runtime_outcome'),
            'evidence_quality': report.get('evidence_quality'),
            'failure_category': report.get('failure_category'),
            'panic_count': report.get('panic_count', 0),
            'expected_event_count': len(report.get('expected_events', [])),
            'first_failure_line': first_failure.get('line') if first_failure else '',
            'fingerprint': records[0].get('fingerprint') if records else '',
            'heuristic_fingerprint': records[0].get('heuristic_fingerprint') if records else '',
            'session_count': len(sessions),
            'truncated': report.get('input', {}).get('truncated', False),
            'detail': _snippet(report.get('detail', '') or ''),
        })
    return rows


def format_csv(payload: dict) -> str:
    rows = summary_rows(payload)
    fields = [
        'log', 'path', 'target', 'architecture', 'profile', 'commit', 'ci_run',
        'state', 'boot_outcome', 'runtime_outcome', 'evidence_quality',
        'failure_category', 'panic_count', 'expected_event_count',
        'first_failure_line', 'fingerprint', 'heuristic_fingerprint',
        'session_count', 'truncated', 'detail',
    ]
    buffer = io.StringIO()
    writer = csv.DictWriter(buffer, fieldnames=fields, lineterminator='\n')
    writer.writeheader()
    for row in rows:
        writer.writerow({field: row.get(field, '') for field in fields})
    return buffer.getvalue()


def build_report_payload(log_reports: list[dict], *, inputs: list[str],
                         metadata: Optional[dict] = None) -> dict:
    combined_state = aggregate_state(report['state'] for report in log_reports)
    groups = group_crashes(log_reports)
    payload: dict[str, Any] = {
        'schema_version': SCHEMA_VERSION,
        'tool': 'fault_diagnostics',
        'state': combined_state,
        'summary': {
            'logs_processed': len(log_reports),
            'state_counts': {
                state: sum(1 for report in log_reports if report['state'] == state)
                for state in STATES
            },
            'panic_records': sum(report.get('panic_count', 0) for report in log_reports),
            'unexpected_failure_events': sum(
                len(report.get('failure_events', [])) for report in log_reports
            ),
            'expected_event_records': sum(
                len(report.get('expected_events', [])) for report in log_reports
            ),
        },
        'metadata': metadata or {},
        'inputs': inputs,
        'logs': log_reports,
        'crash_groups': groups,
    }
    if len(log_reports) == 1:
        only = log_reports[0]
        for key in (
            'source_file', 'path', 'boot_outcome', 'runtime_outcome',
            'evidence_quality', 'failure_category', 'missing_metadata',
            'boot_evidence', 'panics', 'panic_count', 'failure_events',
            'expected_events', 'timeline', 'crash_records', 'hints', 'warnings',
            'input', 'detail',
        ):
            if key in only:
                payload[key] = only[key]
    return payload


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog='Exit codes: 0 NO_FAILURE_OBSERVED, 1 FAILURE_OBSERVED, '
               '2 INCOMPLETE_EVIDENCE, 3 MALFORMED_EVIDENCE, 4 UNSUPPORTED_FORMAT.',
    )
    parser.add_argument('--log', action='append', required=True,
                        help='Retained serial log path; repeat for multiple logs.')
    parser.add_argument('--target', help='Target configuration name (for example arm64_rtos_mmu_lite_smp_headless).')
    parser.add_argument('--arch', choices=['x86_64', 'aarch64', 'arm64', 'riscv64', 'arm32', 'riscv32'],
                        help='Target architecture metadata.')
    parser.add_argument('--profile', help='Execution profile metadata.')
    parser.add_argument('--commit', help='Git commit metadata for grouping.')
    parser.add_argument('--ci-run', help='CI run identifier metadata for grouping.')
    parser.add_argument('--contract', help='Optional boot contract YAML path.')
    parser.add_argument('--required-stages', help='Optional comma-separated structured boot stage override.')
    parser.add_argument('--output', help='Output directory for fault_report.json, fault_report.md and fault_summary.csv.')
    parser.add_argument('--max-bytes', type=int, default=DEFAULT_MAX_BYTES)
    parser.add_argument('--max-lines', type=int, default=DEFAULT_MAX_LINES)
    parser.add_argument('--max-line', type=int, default=DEFAULT_MAX_LINE)
    parser.add_argument('--json-out', help='Write the JSON report to this exact path as well.')
    parser.add_argument('--markdown-out', help='Write the Markdown report to this exact path as well.')
    parser.add_argument('--csv-out', help='Write the CSV summary to this exact path as well.')
    return parser


def main(argv: Optional[list[str]] = None) -> int:
    parser = _build_parser()
    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return int(exc.code) if isinstance(exc.code, int) else 2
    if args.max_bytes <= 0 or args.max_lines <= 0 or args.max_line <= 0:
        print('fault diagnostics error: size limits must be positive', file=sys.stderr)
        return STATE_EXIT_CODES[MALFORMED_EVIDENCE]
    required = None
    if args.required_stages:
        required = [item.strip() for item in args.required_stages.split(',') if item.strip()]
        unknown = [item for item in required if item not in boot_evidence.STAGES]
        if unknown:
            print(f'fault diagnostics error: unsupported stages: {", ".join(unknown)}',
                  file=sys.stderr)
            return STATE_EXIT_CODES[UNSUPPORTED_FORMAT]
    log_reports = []
    for raw_log in args.log:
        report = analyze_log(
            Path(raw_log),
            target=args.target,
            arch=args.arch,
            profile=args.profile,
            commit=args.commit,
            ci_run=args.ci_run,
            contract_path=args.contract,
            max_bytes=args.max_bytes,
            max_lines=args.max_lines,
            max_line=args.max_line,
            required_stages=required,
        )
        log_reports.append(report)
    payload = build_report_payload(
        log_reports, inputs=list(args.log),
        metadata={
            'target': args.target or 'unknown',
            'architecture': args.arch or 'unknown',
            'profile': args.profile or 'unknown',
            'commit': args.commit or 'unknown',
            'ci_run': args.ci_run or 'unknown',
        },
    )
    encoded_json = json.dumps(payload, indent=2, sort_keys=True) + '\n'
    encoded_md = format_markdown(payload)
    encoded_csv = format_csv(payload)
    outputs_written = []
    try:
        if args.output:
            out_dir = Path(args.output)
            out_dir.mkdir(parents=True, exist_ok=True)
            (out_dir / 'fault_report.json').write_text(encoded_json, encoding='utf-8')
            (out_dir / 'fault_report.md').write_text(encoded_md, encoding='utf-8')
            (out_dir / 'fault_summary.csv').write_text(encoded_csv, encoding='utf-8')
            outputs_written.extend([
                str(out_dir / 'fault_report.json'),
                str(out_dir / 'fault_report.md'),
                str(out_dir / 'fault_summary.csv'),
            ])
        if args.json_out:
            Path(args.json_out).parent.mkdir(parents=True, exist_ok=True)
            Path(args.json_out).write_text(encoded_json, encoding='utf-8')
            outputs_written.append(args.json_out)
        if args.markdown_out:
            Path(args.markdown_out).parent.mkdir(parents=True, exist_ok=True)
            Path(args.markdown_out).write_text(encoded_md, encoding='utf-8')
            outputs_written.append(args.markdown_out)
        if args.csv_out:
            Path(args.csv_out).parent.mkdir(parents=True, exist_ok=True)
            Path(args.csv_out).write_text(encoded_csv, encoding='utf-8')
            outputs_written.append(args.csv_out)
    except OSError as exc:
        print(f'fault diagnostics output error: {exc}', file=sys.stderr)
        return STATE_EXIT_CODES[INCOMPLETE_EVIDENCE]
    if not outputs_written:
        sys.stdout.write(encoded_md)
    else:
        for path in outputs_written:
            print(f'wrote {path}', file=sys.stderr)
    print(
        f"fault diagnostics: {payload['state']}; logs={len(log_reports)}; "
        f"panics={payload['summary']['panic_records']}",
        file=sys.stderr,
    )
    return STATE_EXIT_CODES.get(payload['state'], STATE_EXIT_CODES[INCOMPLETE_EVIDENCE])


if __name__ == '__main__':
    sys.exit(main())
