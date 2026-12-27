---
title: Environment Preparation for Build + Test + Run
status: Draft
owner: Documentation Working Group
last_updated: 2026-12-24
tags:
  - docs
  - dev
  - build
see_also:
  - README.md
---
# Environment Preparation for Build + Test + Run

`tools/environment/toolchains.yaml` lists every host tool, its minimum version, what needs it and its package name on each platform. The scripts below read that file, so this page does not repeat it.

## Set up

| Host | Command |
|---|---|
| Linux or WSL2 (Debian/Ubuntu) | `tools/environment/setup.sh` |
| macOS (Homebrew) | `tools/environment/setup.sh` |
| Native Windows (winget) | `.\tools\environment\setup.ps1` |
| Cloud agent (Codex, Claude Code, Jules) | `tools/environment/setup.sh` as the environment's setup script |

The ARM32 MPU targets need QEMU 9.0 or later. Where the distribution has an older one, such as Ubuntu 24.04 or Debian 12, `setup.sh` also runs `tools/environment/build_qemu_arm.sh`. It builds QEMU 10 for ARM32 only, once, in a few minutes, and installs it into `~/.local/opt/bharat-qemu` (or `$BHARAT_QEMU_DIR`). The tools find it there without a change to `PATH`, and the QEMU of the distribution stays as it is.

Useful options: `--dry-run` prints the install commands, `--profile NAME` installs one profile, and `--with-renode` adds Renode. On Windows the equivalents are `-DryRun` and `-Profiles build,qemu`; Renode is installed separately.

## Check

```bash
./nirmaan doctor          # build, qemu, test and abi profiles
./nirmaan doctor --all    # adds renode, lint and debug
./nirmaan doctor --json   # machine-readable, for evidence
```

The doctor runs each tool, compares versions, links a small program for all five architectures and looks for the RV32 OpenSBI firmware. It exits non-zero unless every probe passes, and prints a fix for each failure.

## Windows 11 with WSL2

Use WSL2 for the Linux toolchain, headless QEMU and host tests. Use native Windows for QEMU windows, Renode and Windows build validation. Keep a separate checkout for each: CMake caches absolute paths, and builds under `/mnt/c` are slow.

## What has been verified

| Path | Evidence, 2026-12-24 |
|---|---|
| `setup.sh` on Ubuntu 24.04 | Fresh minimal install (no Python): doctor went from BLOCKED to PASS, then the x86_64, ARM64 and RISC-V 64 canonical targets booted |
| Clang 14.0.6, 16.0.6, 18.1.3 | `x86_64_desktop_headless` built and booted with each |
| `setup.ps1` | Dry run under PowerShell 7.7 on Linux. NOT RUN on Windows |
| `setup.sh` on macOS | NOT RUN |
| `setup.sh --with-renode` download | NOT RUN. The runner was tested with Renode 1.16.1 installed another way |

## Next documents

- Build system details: `HOST_BUILD_TEST_RUN_GUIDE.md`
- x86_64 quickstart: `BUILD_X86_64.md`
- arm64 quickstart: `BUILD_ARM64.md`
- riscv64 quickstart: `BUILD_RISCV64.md`
- Build policy roadmap: `HOST_BUILD_TEST_RUN_PLAN.md`
