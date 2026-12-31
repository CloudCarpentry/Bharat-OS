# BH-BSP-006A — Board Qualification Runner Review

**Issue:** #1355 (reference: #1320, #1374)  
**Branch:** `freebuff/bh-bsp-006a-board-qualification`  
**Scope:** board qualification tooling and documentation only. No kernel, arch, driver, bootloader, benchmark or board definition files changed.

## Deliverables

- `tools/board/qualify.py` — bounded qualification runner over existing board catalogue, target resolver, boot contract, QEMU command builder, Renode helpers and artifact layout.
- `tools/nirmaan/commands/board.py` — adds `nirmaan board qualify`; existing `list`, `info` and `validate` commands are unchanged.
- `quality/tests/board/test_board_qualify.py` — synthetic-fixture regression tests (labelled synthetic).
- `docs/dev/board-qualification-runner.md` — Linux/WSL and PowerShell usage, options, report example and limitations.
- `docs/reviews/BH-BSP-006A-board-qualification.json` — actual deterministic JSON evidence produced by the runner in this environment.

## Check separation

The runner records separate statuses for manifest validation, target composition,
build verification, artifact verification, emulator launch, kernel boot,
console readiness, timer evidence, interrupt evidence and device/runtime
evidence. Unexecuted checks stay `NOT_RUN` or `BLOCKED`. The report always has
`scope: "emulator"` and `hardware_qualified: false`.

## Representative board acceptance (actual run)

Command:

```bash
python3 tools/board/qualify.py \
  --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml \
  --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml \
  --report docs/reviews/BH-BSP-006A-board-qualification.json --format text
```

Observed summary: `attempted=2 pass=0 fail=0 blocked=2 not_run=0`, exit code `2`.

| Board | Target | Result | Exact blocker |
|---|---|---|---|
| `mps3-an536` | `arm32_rtos_mpu_headless` | BLOCKED | `build/arm32-qemu-mpu-headless/kernel/kernel.elf` missing; `qemu-system-arm` not found on PATH or `BHARAT_QEMU_DIR` |
| `virt` | `riscv32_rtos_mpu_headless` | BLOCKED | `build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf` missing; `qemu-system-riscv32` not found on PATH or `BHARAT_QEMU_DIR` |

Both targets passed target composition. Kernel boot, console readiness, timer,
interrupt and device checks are `NOT_RUN`; no boot log or runtime evidence was
manufactured.

All discovered boards (`python3 tools/board/qualify.py --all --format json`):
9 boards attempted, 9 `BLOCKED`, 0 `PASS`, 0 `FAIL`; exit code `2`.
This environment also lacks `clang`, `cmake`, `ninja` and build artifacts, so
building the two representative targets was not possible here.

## Tests and checks

| Check | Command | Result |
|---|---|---|
| Board qualification tests | `python3 -m pytest quality/tests/board/test_board_qualify.py -q` | PASS (16 passed) |
| Existing board tests | `python3 -m pytest quality/tests/board/test_board_catalogue.py quality/tests/board/test_board_validate.py -q` | PASS (11 passed) |
| Nirmaan CLI path | `python3 tools/nirmaan/cli.py board qualify --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml --format json` | PASS dispatch; report `BLOCKED`, exit code 2 |
| Real emulator boot of either representative target | `qemu-system-arm` / `qemu-system-riscv32` + built artifacts | BLOCKED (tools and artifacts absent) |

## Limitations and follow-up

- A host with QEMU/Renode and built artifacts must run the same commands to
  collect actual `PASS` runtime evidence.
- Cortex-R52 `mps3-an536` needs QEMU 9.0 or later (or `tools/environment/build_qemu_arm.sh`).
- Artifact freshness uses target/manifest modification times; source-level build
  provenance is not modelled.
- Physical hardware qualification and safety certification are out of scope and
  are never claimed.
