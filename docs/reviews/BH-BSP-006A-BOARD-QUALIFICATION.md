# BH-BSP-006A Implementation Report: Automated Reference Board Qualification

## 1. Scope

Added a focused board qualification runner and CLI integration without modifying kernel, architecture, memory management, drivers, bootloaders, board hardware definitions, or benchmark runners.

Changed files:

- `tools/board/qualify.py` (new): bounded qualification pipeline, dynamic board/target discovery, architecture/simulator filtering, manifest/target/build/artifact checks, QEMU/Renode detection and version recording, firmware checks, serial capture, canonical boot-contract marker classification, deterministic JSON report and readable summary.
- `tools/nirmaan/commands/board.py`: added `nirmaan board qualify` subcommand using `tools/board/qualify.py`.
- `quality/tests/board/test_board_qualify.py` (new): 21 synthetic-fixture regression tests covering discovery, unsupported boards, unknown simulators, missing firmware, missing/stale artifacts, wrong architecture, checksum mismatch, missing boot markers, timeout, unexpected exit, successful partial qualification, deterministic JSON, and failure/blocked status propagation.
- `docs/boards/BOARD-QUALIFICATION.md` (new): Linux/WSL and Windows PowerShell usage, prerequisites, options, check semantics, report example, observed host evidence and limitations.
- `docs/boards/examples/qualification-report-blocked.json` (new): actual machine-readable report generated on the development host.
- `docs/reviews/BH-BSP-006A-BOARD-QUALIFICATION.md` (new): this report.

Related issues/references: #1355, #1320, #1374. Issue claiming could not be performed from this environment because the `gh` CLI and GitHub token are not available; no repository or issue state was modified outside this PR.

## 2. Architecture

- Reuses existing authorities: `tools/board/catalogue.py` for board discovery/aliases, `tools/board/validate.py` for board manifests, `tools/build/target_resolver.py` + `tools/build/validators.py` for target composition, `tools/build/paths.py` for build directories, `tools/product/manifest.py` for ELF architecture/SHA-256 expectations and toolchain versions, `tools/run/emulator.py` for QEMU candidate discovery, `tools/run/runner_qemu.py::build_qemu_command` for the QEMU command line, `tools/runners/runner_renode.py` for Renode detection/execution, and `quality/contracts/boot/headless_boot_contract.yaml` for canonical markers.
- Does not create a competing board catalogue, build system, or emulator runner.
- Records ten independent checks with explicit `PASS`, `FAIL`, `BLOCKED`, and `NOT_RUN` statuses. Missing prerequisites never produce `PASS`; downstream checks are `NOT_RUN` with the blocking reason.
- JSON reports omit timestamps and durations, sort keys/lists deterministically, and keep serial logs as separate relative-path artifacts.
- Emulator evidence is labelled `EMULATOR_ONLY_NOT_PHYSICAL_HARDWARE` at the report and target level. No emulator result is promoted to physical hardware qualification.

## 3. Security and trust boundaries

- No kernel, capability, syscall, memory-management, DMA, or driver code was modified.
- No permanent OS configuration options or mandatory CI gates were added.
- Reports are evidence-only: a PASS requires the specific check to have executed against real manifests/artifacts or observed canonical markers; boot markers are not interpreted as proof of timer, interrupt, or device-specific functionality.
- Synthetic unit fixtures are clearly labelled and test runner logic only; they do not qualify real boards.

## 4. Verification Evidence

| Gate / Command | Result | Evidence / Blocker |
|---|---|---|
| `python3 -m pytest -q quality/tests/board` | PASS | 39 passed (18 existing + 21 new qualification tests) |
| `python3 tools/nirmaan/cli.py board qualify --all --format json` | BLOCKED | 9 boards and 91 targets discovered; all 91 `BLOCKED` at `build_verification` because no build outputs existed |
| `python3 tools/nirmaan/cli.py board qualify --arch arm32 --simulator qemu --target arm32_rtos_mpu_headless` | BLOCKED | `target_composition` PASS; `build_verification` BLOCKED: missing `build/arm32-qemu-mpu-headless/manifests/build-manifest.json`; downstream `NOT_RUN` |
| `python3 tools/nirmaan/cli.py board qualify --arch riscv32 --simulator qemu --target riscv32_rtos_mpu_headless` | BLOCKED | `target_composition` PASS; `build_verification` BLOCKED: missing `build/riscv32-qemu-mmu-lite-headless/manifests/build-manifest.json`; downstream `NOT_RUN` |
| `python3 tools/build.py build --target-yaml delivery/targets/qemu/arm32_rtos_mpu_headless.yaml` | FAIL | CMake configure failed: `clang` not found as C/ASM compiler on this host |
| `qemu-system-arm --version` | BLOCKED | Wrapper at `~/.local/bin/qemu-system-arm` points to missing `/tmp/rootfs/usr/bin/qemu-system-arm` |
| `which clang ld.lld` / Renode detection | BLOCKED | `clang` and `ld.lld` absent; Renode executable not found |
| Emulator boot / timer / interrupt / device runtime evidence | NOT_RUN | Blocked by missing toolchain/build outputs and unusable QEMU wrapper; no boot log or runtime evidence is claimed |
| `python3 tools/agents/verify.py --changed-files <files> --linters-only` | see completion run | Executed before final report |
| `python3 tools/abi/syscall_abi.py --check` | PASS | No syscall/ABI files changed; run reported success |

Physical hardware qualification remains `NOT_RUN` for all boards.

## 5. Documentation

- Added user-facing usage and prerequisites for Linux/WSL/macOS and Windows PowerShell in `docs/boards/BOARD-QUALIFICATION.md`.
- Added a deterministic JSON report format section and a real blocked example at `docs/boards/examples/qualification-report-blocked.json`.
- Documented known limitations, especially the distinction between manifest validity, build/artifact validity, emulator launch, kernel boot, console readiness, timer/interrupt evidence, and device-specific runtime evidence.

## 6. Diff Hygiene

- No generated headers, generated syscall tables, third-party files, kernel/arch/driver/bootloader files, or unrelated source files were modified.
- Build directories and serial/evidence outputs under `build/` are ignored by repository rules and are not committed.
- Tests use `tmp_path` synthetic fixtures only.
