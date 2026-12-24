---
name: bharat-os-renode
description: Apply when running, debugging or adding targets under delivery/targets/renode/, changing tools/runners/runner_renode.py, or simulating microcontrollers, ECUs and SoC peripherals in Renode.
---

# Bharat-OS Renode Skill

Use Renode for microcontrollers, SoC peripherals and ECU workloads. Use QEMU (`bharat-os-qemu`) for full OS boots, SMP and service integration. Board manifests and linker layouts belong to `bharat-os-embedded-bsp`.

## Run

```bash
./nirmaan doctor --profile renode
python3 tools/build.py all --target-yaml delivery/targets/renode/arm64_renode_ecu_fan.yaml --smoke
```

The runner looks for Renode in `RENODE_PATH`, then on PATH, then in the standard install locations. If it finds none, the gate is `BLOCKED`.

## Judge the result

- `BOOT: kernel_main reached` is always required. Targets with `ecu` in their name must also emit the `[ECU_FAN]` scenario markers up to `SCENARIO_COMPLETE: PASS`. The lists are in `run_renode()`.
- Evidence is written to `build/evidence/<target>_evidence.json`; `boot.log` and the generated `renode_execution.resc` sit next to the run manifest.
- A Renode pass is simulation evidence. It never qualifies a physical board.

## Check the image before simulating

Validate the linked ELF against the board manifest. This catches an image linked into peripheral space, which in simulation looks like a hang:

```bash
python3 tools/board/validate.py --board stm32f407_discovery --elf build/arm32-iot-debug/kernel/kernel.elf
```

Without `--elf`, the validator checks the manifest only and reports the image checks as `NOT RUN`.

## Add a target

1. Confirm that Renode ships a platform: look in `platforms/boards/` and `platforms/cpus/` of the installation. If none matches, put a `.repl` file at `delivery/targets/renode/<machine>.repl`; the runner prefers it.
2. Add the board manifest first (`bharat-os-embedded-bsp`) and map its platform in `RENODE_PLATFORMS` in `tools/board/validate.py`.
3. Create the target YAML with `kind: renode_target` and `run.backend: renode`. Set `run.serial` to the UART name used in the `.repl` file.
4. Run it, and record the result with the Renode version.

## Diagnose a failure

- **Exits before the terminal connects**: run `$RENODE_PATH --disable-gui --console <path>/renode_execution.resc` and read the first error. Some board platforms download SVD files from `dl.antmicro.com` when they load, so an offline host fails here.
- **Connected but silent**: check the UART name, then the ELF entry point with the validator.
- **`Attempted ... write isn't supported`**: the peripheral model lacks that access. Fix the driver if the hardware forbids it too; otherwise record it as a model limitation.
