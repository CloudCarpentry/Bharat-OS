# BH-BSP-006B — Real Embedded Board Build, Emulator Qualification and Toolchain Environment Preparation

Status: BLOCKED for runtime qualification

Parent issue: #1355

Branch: `freebuff/bh-bsp-006b`

Base commit: `b08be5c8fc1f8d633bbfc269fee20192c0661469` (`developer`)

## Scope

This review records the environment and qualification attempt. No kernel, scheduler, memory, capability, GUI, ABI, board manifest, or target policy code was changed. The only repository change is this review document.

## Environment evidence

Host:

- Distribution: Ubuntu 24.04.5 LTS
- Architecture: x86_64
- Kernel: Linux 4.19.0-gvisor
- User: `fb3613f0efa50fc610f5b199e1` (uid 56804782, group freebuff)
- Disk: approximately 10 GiB available on `/`, 7.9 GiB available on `/workspace`
- Python: 3.12.3 at `/usr/bin/python3`
- Package manager: apt 2.8.4

Permission restriction:

- `sudo -n true` failed with: `The "no new privileges" flag is set, which prevents sudo from running as root.`
- The container user is not root and cannot use `sudo`.
- `tools/environment/setup.sh` requires root or sudo on Linux and failed immediately at `sudo apt-get update -qq`.

Installer inspection:

- `bash tools/environment/setup.sh --dry-run` planned the canonical apt package set, including `cmake`, `ninja-build`, `clang`, `build-essential`, `lld`, `llvm`, Python modules, QEMU packages, and `opensbi`.
- It also planned the repository's QEMU 11.2 source build for ARM32 MPU support.
- `bash tools/environment/setup.sh` was run and exited with status 1 at `sudo apt-get update -qq`.

Doctor evidence:

- `./nirmaan doctor --json` wrote `build/fb3-evidence/environment-doctor.json`.
- Default profiles result: `BLOCKED`.
- Blocked default-profile tools: `cmake`, `ninja`, `clang`, `lld`, `llvm-objcopy`, `llvm-objdump`, `pycparser`, all QEMU executables, `qemu-arm32-mpu`, and `opensbi-riscv32`.
- Passing default-profile tools: `python`, `git`, `gcc`, `pyyaml`, `jsonschema`, `jinja2`, `pytest`.
- `./nirmaan doctor --profile linux`: `BLOCKED` for `aarch64-linux-gnu-gcc`, `arm-linux-gnueabihf-gcc`, and `riscv64-linux-gnu-gcc`.
- `./nirmaan doctor --profile renode`: `BLOCKED` because Renode is not installed.

Specific WP1 checks:

1. ARM32 QEMU `mps3-an536` support: BLOCKED. No `qemu-system-arm` executable exists, so the machine cannot be probed.
2. RISC-V 32 OpenSBI firmware: BLOCKED. `opensbi-riscv32-generic-fw_dynamic.bin` was not found.
3. QEMU executable paths: BLOCKED. No QEMU system executable is on PATH.
4. `/tmp/rootfs` wrapper references: No references to `/tmp/rootfs` were found in `tools`, `delivery`, or `quality`.
5. LLVM tools: BLOCKED. `clang`, `ld.lld`, `llvm-objcopy`, and `llvm-objdump` are not on PATH.

Host-side package action:

- `pycparser 3.12` was installed into the user Python environment with `python3 -m pip install --user --break-system-packages pycparser` so the ABI check could run.
- No compiler, linker, emulator, firmware, or Renode package was installed because installation requires root and the container prohibits privilege escalation.

## WP2-WP5 status

- WP2 x86_64 smoke build and boot: NOT RUN / BLOCKED. `clang`, `ld.lld`, `cmake`, `ninja`, and QEMU are unavailable.
- WP3 ARM32 MPU build, boot, and board qualification: NOT RUN / BLOCKED. `clang`, `qemu-system-arm`, and QEMU 9.0+ `mps3-an536` support are unavailable.
- WP4 RISC-V 32 MPU/PMP build, boot, and board qualification: NOT RUN / BLOCKED. `clang`, `qemu-system-riscv32`, and RV32 OpenSBI firmware are unavailable.
- WP5 Renode ECU demonstration: NOT RUN / BLOCKED. Renode is unavailable.

No build artifacts, serial logs, boot evidence, or board qualification JSON reports were generated. No runtime evidence was fabricated.

## WP6 status

No qualification-tooling defect was reproduced because the environment could not execute a build or emulator. No tooling code was changed.

## Host-side verification

| Gate | Command | Status | Evidence |
|---|---|---|---|
| Board manifests | `./nirmaan verify --all-boards` | PASS | Overall Board Manifest Validation: PASS |
| Board tests | `python3 -m pytest -q quality/tests/board` | FAIL (environment) | 36 passed, 1 failed, 6 skipped; failure is `FileNotFoundError: clang` in `test_compact_boot_handoff_layout_accounting` |
| Syscall ABI | `python3 tools/abi/syscall_abi.py --check` | PASS | Syscall ABI Check Passed cleanly |
| Environment doctor | `./nirmaan doctor --json` | BLOCKED | `build/fb3-evidence/environment-doctor.json` |
| Linters for this change | `python3 tools/agents/verify.py --changed-files docs/reviews/BH-BSP-006B.md --linters-only` | See verification run | Review document only |

## Deliverables

1. Working Linux toolchain environment: BLOCKED.
2. Machine-readable environment doctor evidence: `build/fb3-evidence/environment-doctor.json`.
3. ARM32 and RISC-V 32 build and boot evidence: NOT RUN / BLOCKED.
4. Board qualification JSON reports: NOT RUN / BLOCKED.
5. Renode demonstration evidence: NOT RUN / BLOCKED.
6. Focused tooling fixes: None required or applied.
7. Engineering review: `docs/reviews/BH-BSP-006B.md`.
8. PR: to be opened against `developer`, referencing #1355 without closing it.

## Diff hygiene

- No generated build artifacts were committed.
- No compiler, linker, emulator, firmware, or Renode binaries were committed.
- No kernel, scheduler, memory, capability, GUI, ABI, board manifest, target YAML, or product policy files were changed.
- Unrelated in-progress files from another task remain in the working tree and were not included in this change.

## Next steps

To complete BH-BSP-006B, run the task in an environment with root or preinstalled toolchains:

1. Install with `bash tools/environment/setup.sh`.
2. Install Linux and debug profiles with `bash tools/environment/setup.sh --profile linux --profile debug`.
3. Install Renode with `bash tools/environment/setup.sh --profile renode --with-renode` if needed.
4. Re-run `./nirmaan doctor`, `./nirmaan doctor --profile linux`, and `./nirmaan doctor --profile renode`.
5. Run the x86_64 smoke test, ARM32 MPU qualification, RISC-V 32 MPU/PMP qualification, and optional Renode ECU demonstration.
6. Record all resulting evidence and qualification JSON reports.