# Board Qualification Runner (BH-BSP-006A)

`nirmaan board qualify` runs a bounded, reproducible qualification pipeline on top of the existing board catalogue (`tools/board/catalogue.py`), target resolver (`tools/build/target_resolver.py`), boot contract (`quality/contracts/boot/headless_boot_contract.yaml`), build/run manifests, and emulator discovery (`tools/run/emulator.py`, `tools/runners/runner_renode.py`).

It does **not** create a second board catalogue, build system, or emulator runner. It verifies existing outputs and records explicit evidence. Emulator evidence is always marked `EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE`; it is never physical hardware qualification.

## Prerequisites

- Python 3.9 or newer, with `pyyaml` and `jsonschema`.
- A configured build tree and packaged run manifest for the selected target (from the normal `nirmaan build` / `tools/build.py` pipeline).
- The target cross-toolchain (`clang`, `ld.lld`, `llvm-objcopy` and host build tools as listed in `tools/environment/toolchains.yaml`).
- For QEMU targets: a working `qemu-system-<arch>` binary on `PATH` or under `$BHARAT_QEMU_DIR/bin`, with the target machine available. For OpenSBI payload targets, the firmware file must exist or be passed with `--firmware`.
- For Renode targets: a Renode executable via `RENODE_PATH`, `PATH`, or the standard install locations.

## Usage

### Linux / WSL / macOS

```bash
# Enumerate and qualify one representative configuration at a time.
./nirmaan board qualify --arch arm32 --simulator qemu \
  --target arm32_rtos_mpu_headless --format text \
  --report build/evidence/bh-bsp-006a-arm32.json

./nirmaan board qualify --arch riscv32 --simulator qemu \
  --target riscv32_rtos_mpu_headless --format json \
  --report build/evidence/bh-bsp-006a-riscv32.json

# Qualify every dynamically discovered simulator target.
./nirmaan board qualify --all --format json \
  --report build/evidence/bh-bsp-006a-all-boards.json

# Verify an explicit artifact and expected SHA-256.
./nirmaan board qualify --target arm32_rtos_mpu_headless \
  --artifact build/arm32-qemu-mpu-headless/kernel/kernel.elf \
  --expected-sha256 <sha256> --timeout 30

# Standalone form (same arguments).
python3 tools/board/qualify.py --board stm32f407_discovery --format text
```

### Windows PowerShell

```powershell
.\nirmaan.ps1 board qualify --arch arm32 --simulator qemu `
  --target arm32_rtos_mpu_headless --format text `
  --report build/evidence/bh-bsp-006a-arm32.json

.\nirmaan.ps1 board qualify --arch riscv32 --simulator qemu `
  --target riscv32_rtos_mpu_headless --format json `
  --report build/evidence/bh-bsp-006a-riscv32.json

.\nirmaan.ps1 board qualify --all --format json `
  --report build/evidence/bh-bsp-006a-all-boards.json

python tools/board/qualify.py --board stm32f407_discovery --format text
```

## Options

| Option | Meaning |
|---|---|
| `--board ID` | Qualify discovered targets for a board id or alias. Unknown boards are rejected. |
| `--arch ARCH` | Filter targets by architecture (`arm32`, `arm64`, `riscv32`, `riscv64`, `x86_64`). |
| `--simulator NAME` | Filter targets by `run.backend` (`qemu`, `renode`). An unmatched/unknown simulator returns an error. |
| `--target NAME_OR_YAML` | Qualify an explicit target name or YAML path; repeatable. |
| `--all` | Qualify every dynamically discovered simulator target. |
| `--artifact PATH` | Verify an explicit artifact instead of the run manifest `boot_artifact`. |
| `--expected-sha256 HEX` | Require the verified artifact to match this SHA-256. |
| `--firmware PATH` | OpenSBI firmware path for `opensbi_payload` targets that do not pass `-bios`. |
| `--timeout SEC` | Bounded emulator timeout, greater than 0 and at most 300 seconds. Defaults to the boot-contract timeout. |
| `--report PATH` | Write the deterministic JSON report to this path. |
| `--log-dir PATH` | Directory for captured serial console logs. Default: `build/evidence/board-qualification/`. |
| `--format text\|json` | Readable summary or deterministic JSON on stdout. |

Exit codes: `0` when every selected target is `PASS` (a `partial` PASS is allowed when a check is explicitly `NOT_RUN`), `1` on `FAIL` or selection error, `3` on `BLOCKED` with no `FAIL`.

## Checks and statuses

Every target reports ten separate checks in a fixed order. Statuses are only `PASS`, `FAIL`, `BLOCKED`, or `NOT_RUN`. An unexecuted check is never `PASS`.

| Check | What it proves |
|---|---|
| `manifest_validation` | `platform/boards/<board>/board.yaml` passes `BoardValidator`. Target-backed virtual boards with no manifest are `NOT_RUN`. |
| `target_composition` | The target YAML resolves and passes `validate_resolved_target` (boot/run/arch contracts). |
| `build_verification` | `build/<preset>/manifests/build-manifest.json` and `run-manifest.json` exist, match the target, and are not older than the target YAML. Missing build outputs are `BLOCKED`; stale/mismatched outputs are `FAIL`. |
| `artifact_verification` | Boot artifact path exists, size is non-zero and within flash where applicable, SHA-256 is recorded/checked, and the ELF class/machine matches the target architecture. |
| `emulator_launch` | Simulator is supported, the binary is runnable, the machine exists, required OpenSBI firmware is present, and the bounded process launched. |
| `kernel_boot` | Canonical boot/handoff markers from the boot contract are observed on the serial console. |
| `console_readiness` | Canonical console/runtime-ready markers from the boot contract are observed and serial output was captured. |
| `timer_evidence` | Canonical timer markers (for example `RT_TIMER: ACTIVE`) are observed. `NOT_RUN` when the target contract has none. |
| `interrupt_evidence` | Canonical interrupt markers (for example `RT_IRQ: ACTIVE`) are observed. `NOT_RUN` when the target contract has none. |
| `device_runtime_evidence` | Canonical device-specific runtime markers (for example ECU, conveyor, energy, watchdog, Linux program) are observed. `NOT_RUN` when the target contract has none. |

An existing boot marker is never used as evidence for timer, interrupt, or device-specific functionality. A target is `PASS` with `"partial": true` when no check failed or was blocked but at least one check is `NOT_RUN`; this is not full qualification.

## Report format

Reports contain no timestamps or durations, so repeated runs with the same inputs and logs produce byte-identical JSON. Serial console logs are written separately and referenced by relative path.

```json
{
  "schema_version": "1.0.0",
  "kind": "board_qualification",
  "evidence_scope": "EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE",
  "discovered_boards": [
    {
      "board_id": "mps3-an536",
      "architectures": ["arm32"],
      "supported_memory_models": ["MPU_ONLY"],
      "supported_simulators": ["qemu"],
      "manifest_path": null,
      "simulated": true,
      "qualification_status": "EMULATOR_VERIFIED",
      "target_configs": ["delivery/targets/qemu/arm32_rtos_mpu_headless.yaml"]
    }
  ],
  "tools": {"python": "3.12.3", "cmake": "3.x", "ninja": "1.x", "clang": null, "lld": null, "renode": {"detected": false}},
  "selection": {"arch": "arm32", "simulator": "qemu", "board": null, "targets": ["arm32_rtos_mpu_headless"], "all": false},
  "summary": {"PASS": 0, "FAIL": 0, "BLOCKED": 1, "NOT_RUN": 0},
  "targets": [
    {
      "target_name": "arm32_rtos_mpu_headless",
      "target_yaml": "delivery/targets/qemu/arm32_rtos_mpu_headless.yaml",
      "board_id": "mps3-an536",
      "architecture": "arm32",
      "simulator": "qemu",
      "evidence_scope": "EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE",
      "status": "BLOCKED",
      "partial": false,
      "artifacts": [],
      "serial_capture": null,
      "checks": [
        {"name": "manifest_validation", "status": "NOT_RUN", "detail": "Board 'mps3-an536' has no platform/boards manifest (target-backed virtual board)."},
        {"name": "target_composition", "status": "PASS", "detail": "arm32_rtos_mpu_headless: arch=arm32 board=mps3-an536 boot=elf_direct/elf simulator=qemu"},
        {"name": "build_verification", "status": "BLOCKED", "detail": "Missing build outputs: build/arm32-qemu-mpu-headless/manifests/build-manifest.json does not exist; run build for delivery/targets/qemu/arm32_rtos_mpu_headless.yaml first."},
        {"name": "artifact_verification", "status": "NOT_RUN", "detail": "not attempted: build outputs are missing or stale"}
      ]
    }
  ]
}
```

A full blocked example generated on this host is at [docs/boards/examples/qualification-report-blocked.json](examples/qualification-report-blocked.json).

## Observed execution evidence on the development host

Commands were run against the repository with the real board catalogue and target YAMLs:

- `python3 tools/nirmaan/cli.py board qualify --all --format json`: discovered 9 boards and 91 simulator targets; all 91 were `BLOCKED` at `build_verification` because no build outputs existed. Evidence scope remained `EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE`.
- `arm32_rtos_mpu_headless`: `target_composition` `PASS`; `build_verification` `BLOCKED` (missing `build/arm32-qemu-mpu-headless/manifests/build-manifest.json`); later checks `NOT_RUN`.
- `riscv32_rtos_mpu_headless`: `target_composition` `PASS`; `build_verification` `BLOCKED` (missing `build/riscv32-qemu-mmu-lite-headless/manifests/build-manifest.json`); later checks `NOT_RUN`.
- A real build attempt (`python3 tools/build.py build --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml`) failed at CMake configure because `clang` is not installed on this host (`CMAKE_C_COMPILER`/`CMAKE_ASM_COMPILER: clang ... not found`).
- `qemu-system-arm --version` failed because the `~/.local/bin` QEMU wrapper points at `/tmp/rootfs/usr/bin/qemu-system-arm`, which does not exist on this host. `ld.lld` is also absent; Renode is not installed.
- No emulator boot log, timer, interrupt, or device-runtime evidence was produced on this host. None is claimed.

## Known limitations and follow-up

- The runner verifies existing build outputs; it does not run a build. Build-stage blockers are reported with the exact missing manifest path and expected command.
- Renode execution delegates to the existing `tools/runners/runner_renode.py`; the runner's availability/version detection is tested, but a real Renode boot was not executed on this host.
- Device-specific runtime evidence is only reported when the canonical boot contract for the target demands a device-specific marker. Targets without such markers report `NOT_RUN`, by design.
- The runner never promotes emulator evidence to physical hardware qualification and does not claim QEMU/Renode results for boards that were not executed.
- Unit tests use synthetic fixtures only. They prove runner logic, not kernel, board, or toolchain correctness.
- Follow-up: run the two representative configurations on a host with the cross-toolchain, a working QEMU with `mps3-an536` support (QEMU 9.0+), and OpenSBI when required; then attach the resulting JSON and serial logs.
