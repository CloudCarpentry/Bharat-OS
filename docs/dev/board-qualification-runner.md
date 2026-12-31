# Board Qualification Runner (BH-BSP-006A)

`tools/board/qualify.py` is a lightweight, hardware-independent qualification
runner. It reuses the existing board catalogue, target resolver, boot contract,
QEMU command builder, Renode helpers and build artifact layout. It does not add
a new board catalogue, build system or emulator runner.

The runner separates the result of each stage:

1. `manifest_validation` — `platform/boards/<board>/board.yaml` through `BoardValidator`.
2. `target_composition` — target YAML through `resolve_yaml_target` and `validate_resolved_target`.
3. `build_verification` — expected build artifact exists, is not empty and is newer than the target and board manifest.
4. `artifact_verification` — path, size, SHA-256 and ELF architecture.
5. `emulator_launch` — simulator, firmware preconditions and process start.
6. `kernel_boot` — required kernel boot markers from the canonical contract.
7. `console_readiness` — serial console bytes were captured.
8. `timer_evidence` — required timer markers from the canonical contract.
9. `interrupt_evidence` — required interrupt markers from the canonical contract.
10. `device_runtime_evidence` — remaining canonical runtime/device markers.

Every check reports one of `PASS`, `FAIL`, `BLOCKED` or `NOT_RUN`. A check that
did not execute is never `PASS`. A boot marker is not proof of timer, interrupt
or peripheral functionality. All output is marked `scope: emulator` and
`hardware_qualified: false`; emulator evidence never qualifies physical
hardware.

## Prerequisites

- Python 3 with `pyyaml` and `jsonschema` (the existing repository dependencies).
- A built target artifact, plus the packaged `init_module.bin` when the target
  `run.extra_args` contains `{init_module}`.
- QEMU for the target architecture, or Renode. For Cortex-R52 `mps3-an536`, QEMU
  9.0 or later is needed. Use `nirmaan doctor` to check the host.
- RISC-V 32 targets that do not pass `-bios none` need the OpenSBI firmware at
  `/usr/lib/riscv32-linux-gnu/opensbi/generic/fw_dynamic.bin`.

Build a target before qualification:

```bash
./nirmaan build --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml
./nirmaan verify --target delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml
```

## Usage (Linux / WSL)

Standalone command:

```bash
# Qualify one board; picks a deterministic headless target YAML.
python3 tools/board/qualify.py --board mps3-an536 --report build/board-qualification/mps3.json

# Qualify an explicit target and capture the serial console under build/board-qualification/logs/.
python3 tools/board/qualify.py \
  --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml \
  --timeout 60 \
  --report build/board-qualification/riscv32.json \
  --format json

# Verify a known artifact checksum and architecture.
python3 tools/board/qualify.py \
  --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml \
  --artifact build/arm32-qemu-mpu-headless/kernel/kernel.elf \
  --expected-sha256 <sha256>

# Enumerate all discovered boards and attempt one headless target for each.
python3 tools/board/qualify.py --all --simulator qemu --report build/board-qualification/all.json
```

Nirmaan CLI:

```bash
./nirmaan board qualify --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --format text
./nirmaan board qualify --board stm32f407_discovery --simulator renode --format json
```

Exit codes: `0` all attempted results are `PASS`, `1` at least one `FAIL`,
`2` no `FAIL` but at least one `BLOCKED` or invalid selection.

## Usage (Windows PowerShell)

```powershell
python tools\board\qualify.py --board stm32f407_discovery --simulator renode `
  --report build\board-qualification\stm32f4.json

python tools\board\qualify.py `
  --target-yaml delivery\targets\qemu\riscv32_rtos_mpu_headless.yaml `
  --timeout 60 --report build\board-qualification\riscv32.json --format json

.\nirmaan.ps1 board qualify --target-yaml delivery\targets\qemu\riscv32_rtos_mpu_headless.yaml
```

Set `RENODE_PATH` to `Renode.exe` if Renode is not on `PATH`.

## Options

| Option | Meaning |
|---|---|
| `--board ID` | Board identifier or alias from `nirmaan board list`; repeatable. |
| `--target-yaml PATH` | Explicit target YAML; repeatable. |
| `--all` | Qualify one deterministic headless target for every discovered board. |
| `--arch ARCH` | Filter discovered boards or selected results by architecture. |
| `--simulator qemu\|renode` | Filter by simulator backend. |
| `--timeout SEC` | Bounded execution timeout. The default comes from the boot contract (minimum 60 s). |
| `--artifact PATH` | Override the build artifact path. |
| `--expected-sha256 HEX` | Fail artifact verification when the SHA-256 differs. |
| `--contract-path PATH` | Use a different boot contract YAML. |
| `--log-dir DIR` | Directory for serial console logs and Renode scripts. |
| `--report PATH` | Write deterministic JSON evidence (sorted keys, no timestamps). |
| `--format text\|json` | Readable summary or JSON on stdout. |

## Report example

The full machine-readable sample from this task is in
`docs/reviews/BH-BSP-006A-board-qualification.json`. A reduced example:

```json
{
  "schema_version": "1.0.0",
  "tool": "bharat-board-qualifier",
  "scope": "emulator",
  "hardware_qualified": false,
  "hardware_qualification": "NOT_RUN",
  "discovered_board_count": 9,
  "results": [
    {
      "board_id": "mps3-an536",
      "target_name": "arm32_rtos_mpu_headless",
      "architecture": "arm32",
      "simulator": "qemu",
      "overall": "BLOCKED",
      "hardware_qualified": false,
      "checks": [
        {"id": "target_composition", "status": "PASS", "detail": "..."},
        {"id": "build_verification", "status": "BLOCKED", "detail": "build artifact not found: ..."},
        {"id": "emulator_launch", "status": "BLOCKED", "detail": "...; qemu-system-arm not found on PATH or BHARAT_QEMU_DIR"},
        {"id": "kernel_boot", "status": "NOT_RUN", "detail": "not executed: emulator launch was blocked"}
      ]
    }
  ]
}
```

## Known limitations

- The runner does not compile or package; build the target first. A missing
  artifact is `BLOCKED`, never `PASS`.
- Staleness uses file modification times against the target YAML and the board
  manifest. It does not inspect the compiler or source-file graph.
- A `raw_bin` artifact has a recorded size and SHA-256, but its architecture
  cannot be read from an ELF header, so the architecture check is `NOT_RUN`.
- A target-backed board without a `platform/boards` manifest reports manifest
  validation as `NOT_RUN` with that reason.
- Timer, interrupt and device evidence come only from the canonical boot contract
  markers for the target. A contract without such markers gives `NOT_RUN`.
- Renode evidence uses the existing platform description and serial terminal. It
  still does not prove physical peripheral behavior.
- No physical hardware is touched. Physical board bring-up and safety
  certification remain separate work.
- No permanent OS configuration option or mandatory CI gate is added.
