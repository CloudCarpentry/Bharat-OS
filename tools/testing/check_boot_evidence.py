#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert bounded Bharat serial-log evidence into deterministic boot evidence.

The checker reads retained serial logs only. It never invents a failure category
from a missing marker and never treats a later runtime panic as a successful
boot. Existing CLI flags, JSON keys and exit codes are preserved:
0 satisfied, 1 positive failure, 2 malformed evidence, 3 required marker
missing, 4 unsupported configuration, 5 tool failure.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Iterable

STAGES = [
    'BOOT_KERNEL_ENTRY',
    'BOOT_PLATFORM_READY',
    'BOOT_MEMORY_READY',
    'BOOT_SCHEDULER_READY',
    'BOOT_INIT_MODULE_FOUND',
    'BOOT_INIT_ELF_VALIDATED',
    'BOOT_INIT_SEGMENTS_MAPPED',
    'BOOT_INIT_STACK_READY',
    'BOOT_INIT_THREAD_CREATED',
    'BOOT_INIT_THREAD_ENQUEUED',
    'BOOT_USER_ENTRY_PREPARED',
    'BOOT_USER_ENTRY_ATTEMPTED',
    'BOOT_USERSPACE_REACHED',
    'BOOT_SERVICE_HANDOFF',
    'BOOT_COMPLETE',
]
RESULTS = {'STARTED', 'SUCCEEDED', 'FAILED', 'SKIPPED'}
PAT = re.compile(
    r'^\[BH-DIAG\] BOOT_STAGE stage=([A-Z0-9_]+) status=([A-Z]+)'
    r'(?: timestamp_ns=([0-9]+))?$'
)
FAIL_PAT = [
    (re.compile(r'\bmodule not found\b', re.I), 'MODULE_NOT_FOUND'),
    (re.compile(r'\bELF invalid\b', re.I), 'ELF_INVALID'),
    (re.compile(r'\bpage fault\b', re.I), 'PAGE_FAULT'),
    (re.compile(r'\bgeneral protection fault\b', re.I), 'GENERAL_PROTECTION_FAULT'),
    (re.compile(r'\billegal instruction\b', re.I), 'ILLEGAL_INSTRUCTION'),
    (re.compile(r'================\s*KERNEL PANIC\s*================', re.I), 'PANIC'),
    (re.compile(r'(?m)(?:^|\s)(?:\[\s*PANIC\s*\]|PANIC:|KERNEL PANIC\b|kernel_panic\b)', re.I), 'PANIC'),
    (re.compile(r'(?m)(?:^|\s)panic\s*(?:\(|:|$)', re.I), 'PANIC'),
    (re.compile(r'\bboot timeout\b', re.I), 'BOOT_TIMEOUT'),
    (re.compile(r'\bBOOT_FAIL:', re.I), 'BOOT_FAIL'),
    (re.compile(r'\bRT_SUPERVISOR_ERROR:', re.I), 'RT_SUPERVISOR_ERROR'),
    (re.compile(r'\bUSER_EXCEPTION:', re.I), 'USER_EXCEPTION'),
    (re.compile(r'\bSystem halted\.', re.I), 'SYSTEM_HALTED'),
]
MAX_LINE = 4096
MAX_EVIDENCE = 128
MAX_LINES = 1_000_000

# A completed boot must account for every ordered stage. A target whose probe
# does not apply emits status=SKIPPED for that stage instead of omitting it.
MANDATORY_STAGES = tuple(STAGES)


def detect_fatal_line(line: str) -> str | None:
    """Return the first verified fatal category on a serial line, or None."""
    for pattern, category in FAIL_PAT:
        if pattern.search(line):
            return category
    return None


def _normalize_required(required_stages: Iterable[str] | None) -> tuple[str, ...]:
    if required_stages is None:
        return MANDATORY_STAGES
    selected = tuple(stage for stage in required_stages if stage in STAGES)
    return selected


def _parse_lines(
    lines: Iterable[str],
    arch: str,
    profile: str,
    *,
    required_stages: Iterable[str] | None = None,
    max_lines: int = MAX_LINES,
) -> tuple[dict, int]:
    states = {s: 'NOT_OBSERVED' for s in STAGES}
    stage_lines: dict[str, int] = {}
    raw: list[dict] = []
    warnings: list[str] = []
    malformed = False
    truncated = False
    order = -1
    failure = 'NONE'
    first_failed: str | None = None
    first_failed_line: int | None = None
    failure_line: int | None = None
    complete_line: int | None = None
    runtime_failure_category: str | None = None
    boot_failure_category: str | None = None
    failed_stage_lines: list[dict] = []
    structured_count = 0
    line_count = 0
    last_line_unterminated = False

    for no, raw_line in enumerate(lines, 1):
        if no > max_lines:
            warnings.append(f'input truncated at {max_lines} lines')
            truncated = True
            break
        line_count = no
        unterminated = not raw_line.endswith(('\n', '\r'))
        last_line_unterminated = unterminated
        if unterminated and no == 1:
            # A single-line input still parses normally; only truncated markers
            # are rejected below.
            pass
        if len(raw_line.rstrip('\r\n')) > MAX_LINE:
            truncated = True
            warnings.append(f'line {no}: line exceeded {MAX_LINE} characters and was truncated')
        line = raw_line.rstrip('\r\n')[:MAX_LINE]

        m = PAT.fullmatch(line)
        if m:
            structured_count += 1
            stage, status, ts = m.groups()
            if stage not in states:
                warnings.append(f'line {no}: unknown future stage {stage}')
                continue
            if status not in RESULTS:
                malformed = True
                warnings.append(f'line {no}: invalid stage status')
                continue
            idx = STAGES.index(stage)
            if stage in stage_lines:
                malformed = True
                warnings.append(f'line {no}: duplicate marker {stage}')
            if idx < order:
                malformed = True
                warnings.append(f'line {no}: out-of-order marker {stage}')
            order = max(order, idx)
            stage_lines[stage] = no
            states[stage] = status
            if status == 'FAILED':
                failed_stage_lines.append({'stage': stage, 'line': no})
                if first_failed is None:
                    first_failed = stage
                    first_failed_line = no
                if boot_failure_category is None:
                    boot_failure_category = 'STAGE_FAILED'
            if stage == 'BOOT_COMPLETE' and status == 'SUCCEEDED':
                complete_line = no
                if first_failed is not None:
                    warnings.append(
                        f'line {no}: BOOT_COMPLETE follows failed stage {first_failed}'
                    )
            if len(raw) < MAX_EVIDENCE:
                raw.append({'line': no, 'text': line})
        elif line.startswith('[BH-DIAG] BOOT_STAGE'):
            malformed = True
            warnings.append(f'line {no}: malformed structured marker')
            if len(raw) < MAX_EVIDENCE:
                raw.append({'line': no, 'text': line})
        elif (
            last_line_unterminated
            and line.startswith('[BH-DIAG]')
            and '[BH-DIAG] BOOT_STAGE'.startswith(line)
            and line != '[BH-DIAG]'
        ):
            # A marker cut off by log truncation must not look like clean text.
            malformed = True
            truncated = True
            warnings.append(f'line {no}: truncated structured marker at end of input')

        category = detect_fatal_line(line)
        if category is not None:
            if failure == 'NONE':
                failure = category
                failure_line = no
                if len(raw) < MAX_EVIDENCE:
                    raw.append({'line': no, 'text': line[:MAX_LINE]})
            if complete_line is not None and no > complete_line and runtime_failure_category is None:
                runtime_failure_category = category
                warnings.append(
                    f'line {no}: runtime failure {category} after BOOT_COMPLETE'
                )

    if first_failed and failure == 'NONE':
        failure = 'UNKNOWN'
        failure_line = first_failed_line

    required = _normalize_required(required_stages)
    missing_stages = [
        stage for stage in required
        if states.get(stage) == 'NOT_OBSERVED'
    ]
    complete = states['BOOT_COMPLETE'] == 'SUCCEEDED'
    has_positive_failure = (
        first_failed is not None
        or failure != 'NONE'
        or runtime_failure_category is not None
    )
    if complete and missing_stages:
        warnings.append(
            'BOOT_COMPLETE observed without mandatory stages: '
            + ', '.join(missing_stages)
        )
    if truncated and complete:
        warnings.append('BOOT_COMPLETE observed in truncated evidence')

    succeeded = (
        complete
        and not malformed
        and not has_positive_failure
        and not missing_stages
        and not truncated
    )
    if malformed:
        result = 'malformed'
    elif succeeded:
        result = 'succeeded'
    elif has_positive_failure:
        result = 'failed'
    else:
        result = 'incomplete'

    if succeeded:
        code = 0
    elif malformed:
        code = 2
    elif has_positive_failure:
        code = 1
    else:
        code = 3

    last = next((s for s in reversed(STAGES) if states[s] == 'SUCCEEDED'), None)
    pre_complete_failure = first_failed is not None or (
        failure != 'NONE' and runtime_failure_category is None
    )
    if complete and not missing_stages and not truncated and not pre_complete_failure:
        boot_outcome = 'succeeded'
    elif pre_complete_failure:
        boot_outcome = 'failed'
    else:
        boot_outcome = 'incomplete'
    # A panic after a complete boot leaves the boot outcome successful, but the
    # runtime outcome failed. A panic before completion is a boot failure.
    if runtime_failure_category is not None or pre_complete_failure:
        runtime_outcome = 'failed'
    elif boot_outcome == 'succeeded':
        runtime_outcome = 'healthy'
    else:
        runtime_outcome = 'unknown'

    if succeeded:
        failure_category = 'NONE'
    elif runtime_failure_category is not None:
        failure_category = runtime_failure_category
    elif failure != 'NONE':
        failure_category = failure
    elif first_failed is not None:
        failure_category = f'STAGE_FAILED:{first_failed}'
    elif malformed:
        failure_category = 'MALFORMED_EVIDENCE'
    else:
        failure_category = 'EVIDENCE_INCOMPLETE'

    evidence_quality = (
        'malformed' if malformed else
        'truncated' if truncated else
        'complete' if succeeded else
        'incomplete'
    )

    report = {
        'schema_version': 1,
        'architecture': arch,
        'profile': profile,
        'result': result,
        'boot_outcome': boot_outcome,
        'runtime_outcome': runtime_outcome,
        'evidence_quality': evidence_quality,
        'last_successful_stage': last,
        'first_failed_stage': first_failed,
        'first_failed_line': first_failed_line,
        'failure_line': failure_line,
        'failure_category': failure_category,
        'failure_evidence': 'positive' if has_positive_failure else 'missing',
        'failed_stages': failed_stage_lines,
        'missing_mandatory_stages': missing_stages,
        'required_stages': list(required),
        'structured_marker_count': structured_count,
        'line_count': line_count,
        'raw_evidence_lines': raw[:MAX_EVIDENCE],
        'stages': [
            {'stage': s, 'result': states[s],
             **({'line': stage_lines[s]} if s in stage_lines else {})}
            for s in STAGES
        ],
        'warnings': warnings,
    }
    return report, code


def parse(path, arch, profile, *, required_stages=None):
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        return _parse_lines(f, arch, profile, required_stages=required_stages)


def main():
    p = argparse.ArgumentParser(
        description=__doc__,
        epilog='Exit codes: 0 satisfied, 1 failure, 2 malformed, 3 missing marker, '
               '4 unsupported configuration, 5 internal failure.',
    )
    p.add_argument('--log', required=True)
    p.add_argument('--arch', required=True,
                   choices=['x86_64', 'aarch64', 'riscv64', 'arm32', 'riscv32'])
    p.add_argument('--profile', required=True)
    p.add_argument('--json-out')
    p.add_argument(
        '--required-stages',
        help='Comma-separated stage names required for completion (default: the full ordered contract).',
    )
    a = p.parse_args()
    required = None
    if a.required_stages:
        required = [item.strip() for item in a.required_stages.split(',') if item.strip()]
        unknown = [item for item in required if item not in STAGES]
        if unknown:
            print(f'boot evidence error: unsupported stages: {", ".join(unknown)}',
                  file=sys.stderr)
            return 4
    try:
        report, code = parse(a.log, a.arch, a.profile, required_stages=required)
        encoded = json.dumps(report, indent=2, sort_keys=True) + '\n'
        print(
            f"boot evidence: {report['result']}; last={report['last_successful_stage']}; "
            f"failure={report['failure_category']}",
            file=sys.stderr,
        )
    except (OSError, UnicodeError) as e:
        print(f'boot evidence error: {e}', file=sys.stderr)
        return 5
    if a.json_out:
        try:
            with open(a.json_out, 'w', encoding='utf-8') as f:
                f.write(encoded)
        except OSError as e:
            print(f'boot evidence output error: {e}', file=sys.stderr)
            return 5
    else:
        sys.stdout.write(encoded)
    return code


if __name__ == '__main__':
    sys.exit(main())
