---
title: Syscall coverage inventory engine (BH-SC-COV-001)
status: Draft
owner: Personalities & Architecture Working Group
last_updated: 2026-12-31
tags:
- docs
- dev
- syscall
- abi
see_also:
- syscall-build-matrix.md
- native-syscall-abi-change.md
---
# Syscall coverage inventory engine (BH-SC-COV-001)

`tools/abi/syscall_coverage.py` builds a deterministic, source-driven inventory
of the Bharat-OS application interfaces:

- Native Bharat-OS.
- Linux x86_64, ARM64, RISC-V 64 and ARM32 EABI.
- Android shared Linux ABI.
- Windows local NT ABI table indices.
- BharatLibC POSIX source-level API contract.

The engine runs with Python only. It does not compile, run QEMU or Renode, fetch
anything, or change any ABI authority. The existing native manifest, ABI lock
and `tools/abi/syscall_abi.py --check` remain authoritative for native ABI
compatibility.

> **Roadmap input note:** The task referenced
> `docs/roadmap/PERSONALITY-SYSCALL-ROADMAP.md`,
> `docs/architecture/syscall/personality-syscall-catalogue.md` and
> `docs/architecture/syscall/syscall-family-implementation-map.md`. Those files
> are not present on the current `developer` branch, so the engine was built
> from the task requirements and existing checked-in contracts and sources.

## Usage

Linux / WSL (run from the repository root):

```bash
python3 tools/abi/syscall_coverage.py report --format json
python3 tools/abi/syscall_coverage.py report --format markdown
python3 tools/abi/syscall_coverage.py report --format json --output /tmp/syscall-coverage.json
python3 tools/abi/syscall_coverage.py check
python3 tools/abi/syscall_coverage.py check --baseline /tmp/previous.json
python3 tools/abi/syscall_coverage.py compare --before /tmp/old.json --after /tmp/new.json
python3 tools/abi/syscall_coverage.py report --format json --linux-uapi-baseline baseline.json
```

Windows PowerShell:

```powershell
python tools\abi\syscall_coverage.py report --format json
python tools\abi\syscall_coverage.py report --format markdown
python tools\abi\syscall_coverage.py report --format json --output .\syscall-coverage.json
python tools\abi\syscall_coverage.py check
python tools\abi\syscall_coverage.py check --baseline .\previous.json
python tools\abi\syscall_coverage.py compare --before .\old.json --after .\new.json
python tools\abi\syscall_coverage.py report --format json --linux-uapi-baseline .\baseline.json
```

`--repo-root <path>` selects another repository checkout. Without it the root
is found from the tool path.

### Exit codes

- `report`: `0` when the inventory is generated. Parse/input errors return `2`.
- `compare`: `0` when both inventories are identical, `1` when differences are
  reported, `2` on input errors.
- `check`: `0` when no parse, integrity or duplicate-registration issue exists
  and the optional baseline matches; `1` when any check fails; `2` on input
  errors.

`check` also invokes `python3 tools/abi/syscall_abi.py --check` when that tool
exists in the selected repository, so official native ABI lock enforcement is
reused and reported separately.

## What is extracted

| Interface | Source authority | Extraction rules |
|---|---|---|
| Native | `interface/contracts/abi/native_syscalls.json` (or `contracts/abi` alias), `core/personalities/native/native_syscall.c`, `core/kernel/src/personality/native/native_syscall_handlers.c` | Manifest numbers, names, handlers, ABI status, capability metadata and handler-definition evidence. Manifest status is interface stability, not semantic proof. |
| Linux | `core/personalities/compat/linux/linux_syscall.c` and `core/personalities/abi/linux/include/linux_syscall_numbers_*.h` | Four supported guest ABIs are parsed by evaluating the checked-in `#if`/`#elif` table selection and nested `#if` entries for each architecture. Number macros are resolved through aliases and integer expressions. Table holes are counted but not emitted as registrations. Header constants without a dispatch handler are emitted as `UNREGISTERED_CONSTANT`. ARM32 private guest numbers (`0xF0005`, `0xF0002`) are recorded as aliases of entry slots 450 and 451. RISC-V 32 is reported as `UNSUPPORTED` from repository evidence with no invented records. |
| Windows | `core/personalities/compat/windows/windows_syscall.c` and `core/personalities/abi/windows/include/nt_syscall_numbers.h` | Local NT ABI table indices and handlers are extracted. `win_sys_unsupported` entries are marked explicit unsupported/fallback and are not counted as named registered handlers. Every record states that the index is not an official Microsoft Windows syscall number. |
| Android | `core/personalities/compat/android/android_syscall.c`, `core/personalities/compat/linux/linux_compat.c` | The dispatcher is checked for `personality_linux_get_table()` reuse. Shared Linux registrations are not duplicated as Android registrations. Android runtime readiness and Binder IOCTL readiness remain separate coarse metadata (`interface/contracts/implementation_maturity.json` plus static source presence). |
| POSIX | `core/lib/bharatlibc/contracts/posix_subset_v1.yaml` and `core/lib/bharatlibc/src/` | Source APIs are emitted as `record_type: source_api`, never as raw syscalls. `implemented` entries are contract claims; stage-only entries are `CONTRACT_PLANNED`. Backend source definition presence is reported separately and does not prove semantics. |

The pure-Python preprocessor handles the constructs used by the checked-in
tables: object-like integer macros, aliases, integer/bitwise/shift expressions,
`defined`, `defined()`, `#if`, `#ifdef`, `#ifndef`, `#elif`, `#else`, `#endif`,
`#include "..."`, `#define` and `#undef`. `&&` and `||` short-circuit like the C
preprocessor for the purpose of not reporting unreachable unknown identifiers.
Function-like macros are not expanded as integers. Unknown macro identifiers in
entry expressions or active conditions are reported in `unresolved_macros` /
`unresolved_conditional_expressions` and the affected entry is not emitted.
Unsupported condition syntax (for example ternary or function-like calls)
raises a clear `CoverageParseError` and exits nonzero. The scanner fails closed
instead of guessing.

## Record fields and evidence honesty

Every record carries independent evidence fields:

- `source_evidence`: `PRESENT` when the registration or declaration is in the
  checked-in source; `UNKNOWN` if source evidence cannot be established.
- `semantic_evidence` / `semantic_status`: `UNKNOWN` by default. Registered
  handlers do not prove complete semantics. Only a direct
  `K_ERR_UNSUPPORTED` native handler body or an explicit Windows unsupported
  handler is marked explicitly unsupported.
- `build_evidence`, `execution_evidence`, `test_evidence`,
  `guest_execution_evidence`, `hardware_execution_evidence`: `NOT_RUN` unless
  attributable evidence exists. This tool runs no builds, tests or emulators.
  Coarse subsystem maturity from `implementation_maturity.json` is never
  expanded into per-syscall runtime coverage.
- `source_path`, `source_line`, `source_references`, `source_revision`.

Additional distinction fields include `registration_status`,
`architecture_condition`, `build_feature_condition`, `manifest_abi_status`,
`capability_metadata`, `table`, `number_expression` and
`guest_number_aliases`.

## Upstream Linux baseline

Without `--linux-uapi-baseline`, upstream Linux denominator coverage is
`BLOCKED` and no percentage is computed. A local offline baseline is accepted
as JSON with provenance:

```json
{
  "provenance": {
    "kind": "pinned-upstream-uapi",
    "source": "local pinned copy description",
    "revision": "identifier"
  },
  "architectures": {
    "x86_64": {"0": "read", "1": "write"},
    "arm64": ["read", "write"],
    "riscv64": [{"number": 63, "name": "read"}],
    "arm32": {"3": "read", "4": "write"}
  }
}
```

A supplied baseline without provenance or without an architecture mapping is
reported `BLOCKED`. Only a baseline marked with both `pinned` and `upstream` in
`provenance.kind` sets `trusted_upstream_denominator: true`; other supplied
baselines are reported as local baselines with provenance. Percentages are
computed only against the supplied baseline entries for that architecture.

## Observed inventory on this branch

Generated from source revision `eabdc42aab896579f1a8a4878b20355274d742a3`:

| Interface | Architecture | Registered entries | Notes |
|---|---|---:|---|
| native | all | 33 | 26 stable + 7 experimental manifest entries |
| linux | x86_64 | 80 | 253 table holes, 8 unregistered header constants |
| linux | arm64 | 63 | generic table; 287 holes, 10 unregistered constants |
| linux | riscv64 | 64 | generic table plus `riscv_flush_icache`; 286 holes, 9 unregistered constants |
| linux | arm32 | 90 | 362 holes; private aliases `set_tls`/`cacheflush` to slots 450/451 |
| linux | riscv32 | 0 | `UNSUPPORTED` per repository docs, no records |
| windows | all | 18 named + 1 fallback | 19 total local NT entries; 1 explicit fallback/unsupported |
| android | shared-linux-abi | 0 | shared Linux dispatcher, no duplicate registrations |
| posix | source | 31 source APIs | 12 implemented contract claims, 19 planned; not raw syscalls |

Observed checks on the same source: 0 duplicate active registrations, 0
unresolved macros, 0 unresolved conditional expressions, 0 integrity issues.
Upstream Linux denominator status: `BLOCKED`.

### Discrepancies with the existing syscall README

`docs/architecture/syscall/README.md` was not changed. Its summary table says:

- Linux x86_64: **79**; generated inventory finds **80** table entries.
- Linux ARM64 / RISC-V generic: **63**; generated inventory finds **63** for
  ARM64 and **64** for RISC-V 64 (`riscv_flush_icache` is RISC-V-only).
- Linux ARM32: **87**; generated inventory finds **90** table entries.
- Windows: **18** named entries plus unsupported fallback; generated inventory
  finds **19 total** (18 named registered + 1 explicit fallback/unsupported).
- POSIX source APIs are not listed in that syscall summary; the generated
  inventory reports **31** source APIs separately and explicitly excludes them
  from raw syscall totals.

These are reported as source inventory observations, not automatically as ABI
violations. The native manifest lock remains unchanged and
`tools/abi/syscall_abi.py --check` passes.

## Unresolved parsing cases and limitations

- No unresolved macros, conditions or duplicate registrations were found in the
  current checked-in source.
- The parser intentionally supports only the preprocessor and table constructs
  present in the checked-in tables. New constructs such as function-like macro
  expansion in numeric expressions, computed/generated headers, or arbitrary C
  expressions fail with a parse error instead of being guessed.
- Unregistered header constants are only classified per prefix
  (`LINUX_X86_64_SYS_`, `LINUX_GENERIC_SYS_`, `LINUX_ARM32_SYS_`,
  `WIN_SYS_NT_`). Other macros in the headers (for example errno or ABI
  metadata) are not syscall registrations.
- The Windows table is not architecture-keyed in checked-in source, so it is
  reported with architecture `all`.
- POSIX backend evidence is symbol-definition presence in BharatLibC sources;
  it does not prove semantics or runtime execution.
- No guest or hardware execution evidence is produced. QEMU and physical
  hardware qualification are separate evidence classes.
- Upstream Linux UAPI denominator coverage remains `BLOCKED` until a trusted
  pinned baseline is supplied offline.
- The tool is opt-in and no shared CI workflow or ABI authority was changed.

## Suggested integration plan

1. Review the generated inventory against the existing syscall README and
   compatibility matrices before changing any documentation claims.
2. Add a maintainer-approved optional CI job that runs
   `python3 -m pytest -q tools/abi/test_syscall_coverage.py`,
   `python3 tools/abi/syscall_coverage.py check`, and stores a JSON report as
   an artifact. Keep the job opt-in until reviewers accept the inventory.
3. Use `compare --before OLD.json --after NEW.json` on pull requests that touch
   personality dispatch tables; review changed numbers/handlers manually and
   use `syscall_abi.py --check` for the official native ABI lock gate.
4. Supply a reviewed, pinned offline Linux UAPI baseline per architecture when
   upstream denominator coverage is needed; keep provenance in the baseline.
5. Extend evidence mapping in a separate work package only where attributable
   per-syscall test and guest execution evidence is recorded.
