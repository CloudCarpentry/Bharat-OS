---
title: Offline RT CPU Reservation and Product Configuration Check
status: Active
owner: Kernel Working Group
last_updated: "2026-12-31"
tags:
  - dev
  - scheduler
  - real-time
  - configuration
see_also:
  - docs/adr/ADR-057-time-budgets.md
  - docs/architecture/kernel/scheduler/realtime.md
  - docs/architecture/kernel/scheduler/time-accounting.md
  - docs/reviews/BH-RT-ADMISSION-001C-system-time-and-accounting.md
  - docs/reviews/BH-RT-ADMISSION-001E-rt-config-audit.md
---

# Offline RT CPU reservation and product configuration check

`tools/verify/rt_config_check.py` is an offline configuration preflight tool.
It reads target YAML files through the existing Python build and product
authorities. It does not run CMake, compile code, start QEMU or Renode, use
hardware, or write target files.

The rules come from the current repository authorities:

- `CMakeLists.txt` and `core/kernel/include/bharat_config.h.in`
- `core/kernel/src/sched/cpu_partition.c` and `cpu_partition_validate.c`
- `core/kernel/src/sched/sched_budget.c` and `core/kernel/include/sched/sched.h`
- `core/kernel/src/init/bootstrap_launch.c`
- `tools/build/target_resolver.py`, `tools/build/switches.py`
- `tools/pack_resolver/facts.py` and `tools/build/service_graph.py`
- `tools/product/target_selector.py` and `tools/board/catalogue.py`
- `docs/adr/ADR-057-time-budgets.md`
- `docs/architecture/kernel/scheduler/realtime.md`
- `docs/architecture/kernel/scheduler/time-accounting.md`
- `docs/reviews/BH-RT-ADMISSION-001C-system-time-and-accounting.md`

This tool is a configuration preflight, not another scheduler, admission
algorithm, or boot verification framework.

## Commands

Check all discovered target YAML files:

```bash
python3 tools/verify/rt_config_check.py --all --strict
```

Check one target:

```bash
python3 tools/verify/rt_config_check.py \
  --target-yaml delivery/targets/qemu/arm64_rtos_mmu_lite_smp_budget_headless.yaml
```

Write deterministic reports to a directory:

```bash
python3 tools/verify/rt_config_check.py --all \
  --output-dir build/rt-config-check
```

`--target-yaml` can be repeated. `--repo-root` selects another checkout.
`--json` prints JSON to stdout when `--output-dir` is not given. Without
`--output-dir` or `--json`, the tool prints Markdown to stdout.

## Exit codes

| Condition | Exit code |
|---|---:|
| Report produced, no confirmed violation, or `--strict` not given | 0 |
| `--strict` and at least one confirmed violation | 1 |
| Command line or input error (for example missing target file) | 2 |

`--strict` fails only on confirmed violations. Advisory warnings and
unsupported or missing evidence are reported separately and do not fail the
strict exit code.

## What is extracted

For each target, the tool resolves the effective configuration through
`tools.build.target_resolver.resolve_yaml_target` and reads the raw target
mapping with the strict loader from `tools.pack_resolver.facts`. It records:

- architecture and board;
- YAML device profile and effective `BHARAT_DEVICE_PROFILE`;
- declared `execution_profile` and the effective GP/RT/MIX profile resolved by
  the `CMakeLists.txt` rule from `BHARAT_DEVICE_PROFILE`;
- memory model from `tools.pack_resolver.facts.target_memory_model`, using the
  effective CMake definitions;
- requested CPU count from `run.smp`, `required_online_cpus`, the documented
  `runner_qemu.py` default of one CPU for QEMU targets, `BHARAT_MAX_CORES` and
  `BHARAT_LOGICAL_CPU_COUNT`;
- strict budget policy from `BHARAT_SCHED_BUDGET_REQUIRED`;
- system period from `BHARAT_SCHED_SYSTEM_PERIOD_US`;
- per-CPU system reservation list from `BHARAT_SCHED_SYSTEM_BUDGET_US`;
- per-CPU time for threads that hold a lock from `BHARAT_SCHED_LOCK_BUDGET_US`;
- trusted boot modules from `BHARAT_SCHED_SYSTEM_MODULES`;
- userspace runtime model, root component and resolved service graph.

Each value carries a source: `explicit`, `pack`, `inherited_default`,
`derived_from_device_profile`, `not_configured`, or `unknown`. The tool uses
the documented defaults from CMake for strict policy (`OFF`), system period
(`10000` us), system and lock reservations (`0` for all CPUs), trusted modules
(`services/namesvc;services/process_manager`), and `BHARAT_MAX_CORES` (`8`).
It does not guess a board CPU count when the target provides none.

Both reservation lists follow the kernel rule: the last entry applies to all
later CPUs. For example, `"0;1000"` with four CPUs gives CPU 0 `0` and CPU 1
to CPU 3 `1000` us.

## Confirmed violations

Confirmed violations are checked against the current kernel and CMake rules:

| Code | Rule |
|---|---|
| `target_resolution_failed` | Existing target resolver or schema validation rejects the target. |
| `malformed_yaml` | Target YAML cannot be parsed. |
| `malformed_execution_profile` | `execution_profile` is not GP, RT, or MIX. |
| `execution_profile_mismatch` | Declared profile disagrees with the effective profile resolved from `BHARAT_DEVICE_PROFILE`. |
| `malformed_budget_required` | `BHARAT_SCHED_BUDGET_REQUIRED` is not ON/OFF. |
| `strict_budget_on_gp` | Strict enforcement is enabled on GP, which has no time budgets. |
| `system_reservation_on_gp` | Nonzero system reservation on GP. |
| `malformed_system_period` | Period is not a positive integer without leading zeros. |
| `system_period_out_of_range` | Period is outside 4000 to 10000000 microseconds. |
| `malformed_reservation_list` | Empty list, empty entry, negative value, or non-integer entry. |
| `reservation_not_below_period` | A reservation value is equal to or above the period. |
| `malformed_lock_reservation_list` | The same for the list of lock reservations. |
| `lock_reservation_not_below_period` | A lock reservation is equal to or above the period. |
| `lock_reservation_without_strict_policy` | Nonzero lock reservation while `BHARAT_SCHED_BUDGET_REQUIRED` is off. |
| `reservations_leave_no_time` | System and lock reservations of one CPU together reach the period. |
| `invalid_cpu_count` | Invalid `run.smp`, `required_online_cpus`, `BHARAT_MAX_CORES`, or logical CPU count. |
| `cpu_count_inconsistent` | Requested CPUs exceed `BHARAT_MAX_CORES`, required online CPUs exceed `run.smp`, or logical count exceeds the maximum. |
| `conflicting_memory_model` | More than one memory model switch is ON. |
| `malformed_memory_switch` | A memory model switch is neither ON nor OFF. |
| `unsupported_memory_model_for_arch` | `MMU_FULL` is selected for arm32 or riscv32. |
| `malformed_trusted_modules` | Empty entry in the trusted module list. |
| `unknown_trusted_module` | Trusted module name is not a boot module in `init_manifest.c`. |

## Advisory warnings and unsupported evidence

Advisory warnings and unsupported evidence are reported separately:

- `strict_budget_not_enabled`: an RT or MIX product does not enable
  `BHARAT_SCHED_BUDGET_REQUIRED`. This is a rollout warning, not a universal
  kernel-rule violation.
- `system_reservation_without_strict_policy`: system reservations are enabled
  while strict enforcement is off.
- `trusted_modules_ignored_without_strict_policy`: a trusted module list is set
  while `BHARAT_SCHED_BUDGET_REQUIRED` is off; the kernel ignores it.
- `trusted_module_not_in_target_services`: an explicitly declared trusted
  module is not in the resolved service graph of the target.
- `unused_reservation_entries`: the reservation list has more entries than the
  effective CPU count.
- `unused_lock_reservation_entries`: the same for the lock reservation list.
- `logical_cpu_count_differs_from_requested`: explicit logical CPU count
  differs from `run.smp`.
- `device_profile_mismatch`: YAML device profile and effective CMake device
  profile map to different execution profiles.
- `personality_profile_mismatch` and `unknown_personality_profile`: advisory
  metadata notes.
- `cpu_count_unknown`: the target has no `run.smp` and no documented default
  CPU count. The tool reports missing evidence and does not guess.
- `unknown_architecture`: architecture is missing or outside the five primary
  architectures.

## Reports

`--output-dir DIR` writes four deterministic files (paths use repository
relative POSIX paths, with no timestamps):

- `rt_config_report.json`: full machine-readable report with schema
  `bharat-os.rt-config-check.v1`, effective values and sources, findings,
  per-CPU capacity rows, statuses, summary and repository groupings.
- `rt_config_report.md`: human-readable report with summary, groupings,
  violations, advisories, unresolved evidence, target summary and per-CPU
  capacity table.
- `rt_config_summary.csv`: one row per target.
- `rt_config_cpus.csv`: one row per CPU with role, partition, reservation,
  unreserved capacity, percentage, source, warnings and missing evidence.

Each target status is `INVALID` when a confirmed violation exists,
`UNRESOLVED` when only unsupported or missing evidence exists, and `VALID`
otherwise (advisory warnings may still be present).

## Per-CPU capacity report and interpretation limits

Each per-CPU row contains CPU role and applicable partition, allowed scheduler
classes, configured system and lock reservations, unreserved capacity, reservation percentage,
reservation source, applicable warnings and missing evidence.

Unreserved capacity is the configured period minus the configured system and
lock reservations. The percentage counts both. It is **not** guaranteed real-time application execution time.
The report does not invent application demand, deadlines, interrupt
interference, or schedulability results.

A real-time program needs a time budget on its home CPU for its system calls,
and on each other CPU where it may compute and which takes real-time programs.
This tool does not assess application budgets or demand.

A valid static configuration does not prove real-time schedulability or
production qualification.
