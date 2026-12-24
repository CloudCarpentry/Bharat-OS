---
title: Agent Framework Audit (AI-FW-01)
status: Active
owner: Build & Verification Working Group
last_updated: 2026-12-24
tags:
  - docs
  - ai-agents
  - audit
see_also:
  - docs/ai-agents/README.md
  - docs/dev/AI_AGENT_WORKFLOW.md
  - docs/dev/build/ENV_PREP.md
---
# Agent Framework Audit (AI-FW-01)

Audited `developer` at `59aa841` on 2026-12-24, on Ubuntu 24.04 with Clang 18.1.3, QEMU 8.2.2 and Renode 1.16.1. Every result below comes from a command that was run.

## Summary

The structure is sound: skills, context map, sync and the Nirmaan CLI all exist and work together. The weak point was evidence. Several tools reported success without checking anything, which hid real breakage on `developer`. This change fixes the tools. The product defects in the next table are still open.

## Gate results on `developer`

| Gate | Result | Detail |
|---|---|---|
| x86_64, ARM64, RISC-V 64 headless smoke | PASS | 17 of 17 contract markers each |
| ARM32, RISC-V 32 headless smoke | **FAIL** | Do not compile (D1) |
| Renode `arm64_renode_ecu_fan` | FAIL, now PASS | Runner bug, fixed here (F1) |
| Renode `stm32f4_discovery` | **FAIL** | Does not compile (D1), then links into MMIO (D2) |
| Host CTest suite | **FAIL** | 32 of 119 failed: 24 not built, 8 crashed or aborted (D3) |
| Python tool tests | **FAIL** | 5 of 310 failed; the same 5 fail after this change (D4) |
| Layer references, as run by Gate 1 | **FAIL** | 12 violations outside the baseline (D5) |
| Syscall ABI, placement, display tiers, HAL direction | PASS | |
| GitHub Actions gates 1 to 4 | NOT RUN | GitHub lists 10 workflow runs in total, all Copilot jobs. No gate has a recorded run |

## Open product defects

| ID | Defect | Evidence |
|---|---|---|
| D1 (fixed after the audit) | All 32-bit kernels failed to compile. `capability.h:15` defined `phys_addr_t` as `uintptr_t`, `mm.h:16` as `uint64_t` | `capability.h` now uses `uint64_t`; ARM32 and RISC-V 32 pass all 17 markers |
| D2 | The STM32F4 image links at `0x40010000`, inside APB2 peripheral space. `core/kernel/CMakeLists.txt` always uses `linker_arm32.ld`, and nothing calls `tools/board/linker_generator.py` during a build. The October 2026 board review lists this as resolved | `validate.py --board stm32f407_discovery --elf <kernel.elf>` fails on the entry point |
| D3 (fixed after the audit) | 32 of 119 host tests failed: 24 did not build and 8 crashed or aborted. Two of the causes were kernel bugs: `vm_space_create` left fields uninitialised, and the demand-fault path compared `VM_PROT_*` values with capability right bits | `ctest` in `build/host-test` without the preset: 119 of 119 pass. Four of the five D4 tests are fixed too; the fifth depends on D5 |
| D4 | `test_check_layer_references`, `test_check_placement`, `test_check_boot_log` (2) and `test_packager` fail. `test_check_placement` tests an unreadable file, so running as root may explain that one | `pytest tools quality` |
| D5 | 12 new layer violations in `core/arch`, `core/boot`, `core/kernel`, `core/lib` and `core/personalities` | `check_layer_references.py --strict` with the baseline |
| D6 | ARM64 and RISC-V 64 print `vm_manager: FAILED error=0xffffffff` and still pass, because the boot contract neither requires `VM_MANAGER_READY` nor forbids the failure | Smoke logs |
| D7 | `arm32_micro.yaml` does not resolve: `app_payload` is unsupported on runtime `FULL` | `nirmaan verify --target` |
| D8 | `riscv64_hmem_demo` is documented and mapped, but has no target file | `nirmaan build riscv64_hmem_demo` |

## Framework defects fixed in this change

| ID | Was | Now |
|---|---|---|
| F1 | The Renode runner inherited stdin. At EOF, as in CI and agent shells, Renode quit before connecting | Holds a pipe open; covered by a regression test |
| F2 | `nirmaan doctor` printed "Ready." and exited 0 with nothing installed | Runs every tool, checks versions, exits non-zero |
| F3 | `verify.py` reported "PASSED cleanly" when target gates were BLOCKED or timed out | Exit 0 pass, 1 fail, 2 blocked |
| F4 | `verify.py` ran the layer check in a mode that lists violations and exits 0 | Runs the Gate 1 command, so it fails until D5 is resolved |
| F5 | Board validation printed `[PASS]` for a skipped ELF check, "verified" for Renode files it never looked for, and "Image ready" with no image | Reports `NOT RUN`, and looks for the files. Two of the mapped paths do not exist in Renode 1.16.1 |
| F6 | The real-board and Unicorn runners printed "successful (stub)" and exited 0 | Exit 2, BLOCKED |
| F7 | A test for ECU evidence compared a hardcoded PASS with itself | Runs the runner against a fake Renode, for a pass and a failure |
| F8 | In `context_map.yaml`, 13 of 20 areas named a test that does not exist, and 19 named a runtime marker that no source emits | Corrected; `check_agent_config.py` now rejects both |
| F9 | `context_pack.py` called areas with no maturity record `VERIFIED_OR_CORE` | `UNDECLARED` |
| F10 | `nirmaan verify --target` accepted any string | Resolves and validates the target |
| F11 | The task router omitted three skills, and two shortcuts (`drone-arm64`, `robot-riscv64`) had no target | Skills routed and linted; shortcuts removed |

## Skills: overlap check

The original 17 are kept. Three are added because no existing skill covered the work:

| New skill | Nearest existing skill | Why it is separate |
|---|---|---|
| `bharat-os-environment-setup` | `nirmaan` | Installing and diagnosing tools, before any build |
| `bharat-os-qemu` | `validation` | Choosing targets and debugging boots; `validation` defines which gates apply |
| `bharat-os-renode` | `embedded-bsp` | Running simulations; `embedded-bsp` covers manifests and linkers |

Of the other proposed skills, these overlap today and should start as sections of the existing one: `scheduler` and `ipc-urpc` (`distributed-kernel`), `hmem` and `dma-iommu` (`memory-model`), `cmake` (`kernel-config`), `linker-memory-layout` (`embedded-bsp`), and `debugging` (`qemu`, `renode`). The per-architecture skills need content that does not exist yet.

`tools/codex/setup_and_test_qemu_5arch.sh` also installs packages. It works and is unchanged, but it could call `setup.sh` instead.

## Suggested order for what follows

1. D3 and D5, so that the gates can pass and mean something.
2. D6 and D2, which are cases of a green result over a real failure.
3. Find out why the GitHub Actions gates have no runs.
4. AI-FW-02, scoped `AGENTS.md` files and rules, checked against the linters that already enforce them.
