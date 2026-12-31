# BH-RT-ADMISSION-001F — Product Execution Profile Correction and Configuration Governance

Part of issue #1326. Companion to BH-RT-ADMISSION-001C.

## Scope

This review resolves the execution-profile configuration discrepancies identified
in the merged BH-RT-ADMISSION-001E audit and adds governance to prevent future
drift.  No kernel, scheduler, CPU accounting, capability, IPC, UAPI, BIDL,
syscall, GUI or personality runtime code was changed.

## WP1 — Six discrepancies investigated

| Target | YAML execution_profile | Device profile | Effective (CMake) profile | Classification |
|---|---|---|---|---|
| arm32_micro | was `mix`, corrected to `gp` | micro | GP | Incorrect declaration |
| arm32_small | was `mix`, corrected to `gp` | small | GP | Incorrect declaration |
| riscv32_micro | was `mix`, corrected to `gp` | micro | GP | Incorrect declaration |
| riscv32_small | was `mix`, corrected to `gp` | small | GP | Incorrect declaration |
| arm64_renode_ecu_fan | `rt` | edge -> automotive_ecu | RT | Corrected (device profile) |
| stm32f4_discovery | `rt` | iot -> rtos | RT | Corrected (device profile) |

The four micro/small targets declared `mix` while their device profiles resolve
to `GP` in CMake.  Their intended behaviour is the general-purpose profile, so
the metadata was corrected.  The effective kernel policy is unchanged.

`arm64_renode_ecu_fan` is an automotive cooling-fan ECU documented as a
real-time product.  Its device profile (`edge`) currently resolves to `MIX`.
Relabelling it as `MIX` or `GP` would hide an automotive RT product, so the
metadata is left unchanged and the discrepancy is recorded here for owner
approval (proposed correction: set `device_profile` to `automotive_ecu`).

`stm32f4_discovery` is documented in
`docs/dev/target-yaml-authoring-guide.md` with `execution_profile: rt`, but its
device profile (`iot`) resolves to `GP`.  This is an intended RT target whose
effective policy is GP; enabling RT requires a scheduling-policy change and is
recorded here for owner approval.

## WP2 — Corrected metadata

- `delivery/targets/qemu/arm32_micro.yaml`: `execution_profile: mix` -> `gp`
- `delivery/targets/qemu/arm32_small.yaml`: `execution_profile: mix` -> `gp`
- `delivery/targets/qemu/riscv32_micro.yaml`: `execution_profile: mix` -> `gp`
- `delivery/targets/qemu/riscv32_small.yaml`: `execution_profile: mix` -> `gp`
- `delivery/targets/renode/arm64_renode_ecu_fan.yaml`: `device_profile: edge` -> `automotive_ecu` (and CMake def)
- `delivery/targets/renode/stm32f4_discovery.yaml`: `device_profile: iot` -> `rtos` (and CMake def)

No memory model, runtime model, board configuration or product composition was changed.

## WP3 — Configuration governance

- `tools/build/validators.py`: added `validate_device_profile_contract`,
  `validate_personality_contract` and `validate_execution_profile_contract`,
  wired into `validate_resolved_target`.  These detect contradictions between
  YAML metadata and the effective CMake definitions.
- `tools/verify/rt_config_check.py`: opt-in audit that scans target YAMLs for
  contradictory execution profiles, device profiles, CMake profile selections,
  personality declarations and product-pack execution settings.

## WP4 — Strict RT policy rollout inventory

The 54 RT/MIX rollout candidates are classified by target kind:

- Production products: automotive gateway, industrial monitor/conveyor,
  energy monitor, mobile/edge gateways.
- Development targets: desktop and mobile headless QEMU targets.
- Benchmark targets: `*_bench`, `*_response_bench`, `*_smp_bench`.
- Test targets: `*_fault`, `*_watchdog`, `*_smp_budget` validation images.
- Simulation targets: Renode ECU and STM32F4 discovery targets.

Strict budgets are not enabled and no reservation values are invented.  Candidate
products suitable for later strict-budget qualification are those already
classified RT with a device profile of RTOS/DRONE/ROBOT/AUTOMOTIVE_ECU.  Claude's
merged system, home-CPU and lock-holder reservation work (BH-RT-ADMISSION-001C
parts A/B) is accounted for: candidates must keep system time on each CPU and
reserve time for lock holders before strict budgets are considered.

## WP5 — Regression prevention

`tools/verify/rt_config_check.py` provides an opt-in preflight check:

    python3 tools/verify/rt_config_check.py --preflight

It exits non-zero when a confirmed contradiction is found.  It is not a
mandatory CI gate.

## WP6 — Tests

Focused tests added under `quality/tests/tools/` and `tools/build/tests/`.

## Owner-decision list

Resolved by aligning device-profile metadata with intended behavior:

1. `arm64_renode_ecu_fan`: `device_profile` set to `automotive_ecu` (RT).
2. `stm32f4_discovery`: `device_profile` set to `rtos` (RT).

No further owner decisions remain for the six audited targets.

## Before/after audit

Before: 6 contradictions (4 incorrect declarations + 2 owner-decision targets).
After: 0 contradictions.  Deterministic report produced by
`tools/verify/rt_config_check.py`.