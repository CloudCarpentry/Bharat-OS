---
name: bharat-os-qemu
description: Apply when choosing a QEMU target, running or debugging a QEMU boot, interpreting boot markers or evidence JSON, changing tools/run/runner_qemu.py, or editing the headless boot contract.
---

# Bharat-OS QEMU Skill

This skill covers running and diagnosing QEMU boots. Which gates a change must pass is defined in `bharat-os-validation`.

## Choose a target

Take the first row that fits the change. All paths are under `delivery/targets/qemu/`.

| Change touches | Target |
|---|---|
| Generic kernel, services, IPC | The five canonical targets: `tools/run_qemu_matrix.py --headless --smoke --all-arch` |
| One architecture | The same command with `--arch <arch>` in place of `--all-arch` |
| Cross-core, TLB, scheduler migration | `*_smp_headless.yaml`; `python3 tools/agents/verify.py --smp-smoke` runs all of them |
| Timeouts, retries and clean-up between CPUs | `*_smp_fault_headless.yaml`, in which one CPU stops for some seconds |
| MPU or PMP, static runtime | `arm32_rtos_mpu_headless.yaml` (QEMU 9.0 or later, see `tools/environment/build_qemu_arm.sh`), `riscv32_rtos_mpu_headless.yaml` |
| MMU-Lite on 64-bit | `<arch>_rtos_mmu_lite_headless.yaml` |
| Display or input | `<arch>_desktop_gui.yaml`; see `bharat-os-gui-experience` |

Microcontrollers and ECU workloads run under Renode: see `bharat-os-renode`.

## Run

```bash
./nirmaan verify --target delivery/targets/qemu/<target>.yaml        # composition only, nothing runs
./nirmaan build --target-yaml delivery/targets/qemu/<target>.yaml --smoke
```

## Judge the result

- The pass criteria are the `required` and `forbidden` markers for the target in `quality/contracts/boot/headless_boot_contract.yaml`. A target without an entry falls back to the single marker `BOOT: kernel_main reached`, which proves kernel entry and nothing more.
- The run writes `build/evidence/<target>_evidence.json` with the git SHA, QEMU version, markers and `final_classification`. The guest log is at its `log_artifact_path`.
- Check that `git_sha` in the evidence matches the commit you are reporting on. Evidence from an earlier run stays on disk when a later build fails.
- `BOOT_MEMORY_MODEL` names the hardware backend. 64-bit MMU-Lite builds print `MMU`: they use the MMU with the advanced memory features compiled out.
- The RV32 MMU-Lite and MPU targets share one build directory. Never run them at the same time.
- A target with `protocol: elf_direct` gets no `-kernel`. It names its own `loader` devices in `extra_args`, where `{boot_artifact}` and `{init_module}` stand for the built files.
- A successful compile is not a boot, and serial markers do not prove that a GUI is visible or accepts input.

## Diagnose a failure

1. **Build error**: no QEMU line was printed. Fix the first compiler error; the emulator is not involved.
2. **QEMU exits at once with no guest output**: usually the environment. `Unable to find the RISC-V BIOS` means RV32 OpenSBI is missing. Run `./nirmaan doctor`.
3. **Forbidden marker**: start at the first one in the log. Later faults are often consequences.
4. **Timeout with markers missing**: the last marker observed bounds the failure. Find the next expected marker in the contract and read the code that emits it.
5. **Inspect live**: copy the command printed after `[Run] Executing:`, add `-s -S`, then connect with `gdb-multiarch build/<preset>/kernel/kernel.elf -ex 'target remote :1234'`.
6. **CPU exceptions**: add `-d int,guest_errors -D build/qemu.log` to the same command.

## Prohibited

- Removing a required marker or adding an exception to a forbidden one to get a pass.
- Raising the timeout before showing that the guest is still making progress.
- Substituting one target for another in a report.
