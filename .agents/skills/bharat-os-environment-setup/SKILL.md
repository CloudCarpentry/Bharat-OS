---
name: bharat-os-environment-setup
description: Apply when preparing a machine or cloud container for Bharat-OS, when a toolchain, emulator or Python module is missing or too old, when a gate is BLOCKED by the environment, or when changing tool versions in tools/environment/.
---

# Bharat-OS Environment Setup Skill

`tools/environment/toolchains.yaml` is the only place that lists host tools, minimum versions and package names. The doctor, both setup scripts and their tests read it.

## Procedure

1. Probe before building:
   ```bash
   ./nirmaan doctor                    # build, qemu, test and abi profiles
   ./nirmaan doctor --profile renode   # add when the task touches Renode targets
   ./nirmaan doctor --json             # attach to an evidence report
   ```
   Exit code 0 means every probe passed. On anything else, read the `fix:` line under each failed probe.

2. Install what is missing:

   | Host | Command |
   |---|---|
   | Linux, WSL2, cloud agent (apt) | `tools/environment/setup.sh` |
   | macOS (Homebrew) | `tools/environment/setup.sh` |
   | Native Windows | `.\tools\environment\setup.ps1` |

   Both accept a dry run (`--dry-run`, `-DryRun`). `setup.sh --with-renode` adds Renode.

3. Run the doctor again and report its verdict. A tool that cannot be installed makes the gates that need it `BLOCKED`, never `PASS` or `SKIPPED`.

## Known traps

- **RV32 firmware**: Debian and Ubuntu ship only the RV64 OpenSBI image with QEMU. Without the `opensbi` package, `qemu-system-riscv32` exits before the kernel starts, which looks like a boot failure.
- **ARM32 MPU is `BLOCKED`**: its board needs QEMU 9.0. Run `tools/environment/build_qemu_arm.sh` once (a few minutes); the runner and `verify.py` then find it. Do not report that target as "cannot run here" before you tried.
- **CI**: the QEMU jobs in `.github/workflows/` run on `ubuntu-26.04` and install with `setup.sh`, so a package belongs in `toolchains.yaml`, not in a workflow. Releases rename packages: write `new|old`. A headless runner has no screen, so a GUI target needs `--headless` there.
- **Two Pythons**: apt modules serve `/usr/bin/python3` only. If `python3` is another interpreter, install modules with that interpreter's pip. The doctor prints which one it checked.
- **Windows PATH**: the LLVM and QEMU installers do not add themselves to PATH. `setup.ps1` does so for its own session only.
- **WSL2**: keep the checkout in the Linux filesystem, not under `/mnt/c`, and use a separate `build/` from native Windows. CMake caches absolute paths.

## Changing a tool or version

- Add a tool only if a build, runner or test uses it, and name that user in `needed_by`.
- Raise or lower `min_version` only after a target has built and booted with that version. Quote it: YAML reads a bare `3.20` as `3.2`.
- Run `python3 -m pytest tools/environment/tests`.
