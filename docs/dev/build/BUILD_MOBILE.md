---
title: Native Bharat Mobile OS Build and Run Guide
status: Active
owner: Mobile Working Group
last_updated: 2026-12-27
tags:
  - docs
  - dev
  - build
  - mobile
  - qemu
see_also:
  - ../../../BUILD.md
  - ../../architecture/mobile/README.md
  - ENV_PREP.md
---

# Native Bharat Mobile OS Build and Run Guide

The goal of Bharat Mobile OS is a **pure Bharat-OS smartphone environment** — not Android running on Bharat-OS and not a desktop simply resized to a phone-shaped window.

Native mobile targets (`*_mobile_gui.yaml` and `*_mobile_headless.yaml`) boot directly on the Bharat Microkernel (`BHARAT_DEVICE_PROFILE=MOBILE`, `BHARAT_PERSONALITY_PROFILE=NATIVE`) with capability-mediated native userland services (`mobile_telephony`, `device_power`, `display_broker`, `input_service`) and exclude the optional Android (`*_mobile_*_android.yaml`) and Linux (`*_mobile_*_linux.yaml`) compatibility personalities.

---

## Prerequisites

Ensure your development environment passes the Nirmaan doctor check before building:

```powershell
# Windows PowerShell
.\nirmaan.ps1 doctor
```

```bash
# Linux / WSL / macOS
./nirmaan doctor
```

If any compiler, emulator, or Python dependency is missing, see [ENV_PREP.md](ENV_PREP.md) and the root [BUILD.md](../../../BUILD.md).

---

## Quick Start (Windows PowerShell)

Run all commands from your Bharat-OS repository root in Windows PowerShell.

### 1. Update your repository

```powershell
git switch developer
git pull --ff-only origin developer
```

### 2. Build, package, and launch Native Mobile OS in QEMU

Start with the `x86_64` target on an x86_64 laptop. It builds, packages, and launches a QEMU graphical window using the configured **480 × 800 portrait display**.

**x86_64 — Recommended for x86_64 laptops**

```powershell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
```

**ARM64**

```powershell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_mobile_gui.yaml --interactive --gui
```

**RISC-V 64**

```powershell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv64_mobile_gui.yaml --interactive --gui
```

### 3. Run again without rebuilding

Once the build succeeds, relaunch the existing image directly:

```powershell
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
```

Replace the YAML path with `delivery/targets/qemu/arm64_mobile_gui.yaml` or `delivery/targets/qemu/riscv64_mobile_gui.yaml` for ARM64 or RISC-V 64.

### 4. Launch with four virtual CPU cores

After building, override the QEMU virtual CPU count with `--cpus 4`:

```powershell
.\nirmaan.ps1 run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui --cpus 4
```

---

## Quick Start (Linux / WSL / macOS)

```bash
# 1. Update your repository
git switch developer
git pull --ff-only origin developer

# 2. Build, package, and launch Native Mobile OS in QEMU
./nirmaan build --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui
./nirmaan build --target-yaml delivery/targets/qemu/arm64_mobile_gui.yaml --interactive --gui
./nirmaan build --target-yaml delivery/targets/qemu/riscv64_mobile_gui.yaml --interactive --gui

# 3. Relaunch without rebuilding
./nirmaan run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui

# 4. Launch with four virtual CPU cores
./nirmaan run --target-yaml delivery/targets/qemu/x86_64_mobile_gui.yaml --interactive --gui --cpus 4
```

---

## Native Mobile Target Matrix

All native mobile targets use `device_profile: mobile` and `personality_profile: native`.

### Graphical Portrait Targets (Tier 2 Display)

| Architecture | Target YAML | CMake Preset | Machine / RAM | Display & Input |
|---|---|---|---|---|
| `x86_64` | `delivery/targets/qemu/x86_64_mobile_gui.yaml` | `x86_64-dev` | `q35` / `512M` | `bochs-display` (`480x800`), VirtIO keyboard + tablet + multitouch |
| `arm64` | `delivery/targets/qemu/arm64_mobile_gui.yaml` | `arm64-mobile-release` | `virt` (`cortex-a72`) / `1024M` | `bochs-display` (`480x800`), VirtIO keyboard + tablet + multitouch |
| `riscv64` | `delivery/targets/qemu/riscv64_mobile_gui.yaml` | `riscv64-mobile-release` | `virt` / `512M` | `bochs-display` (`480x800`), VirtIO keyboard + tablet + multitouch |

### Headless Targets (Tier 0 — No Display Bloat)

| Architecture | Target YAML | CMake Preset | Machine / RAM | Mode |
|---|---|---|---|---|
| `x86_64` | `delivery/targets/qemu/x86_64_mobile_headless.yaml` | `x86_64-dev` | `q35` / `512M` | Serial-only (`BHARAT_BOOT_GUI=OFF`) |
| `arm64` | `delivery/targets/qemu/arm64_mobile_headless.yaml` | `arm64-mobile-release` | `virt` (`cortex-a72`) / `1024M` | Serial-only (`BHARAT_BOOT_GUI=OFF`) |
| `riscv64` | `delivery/targets/qemu/riscv64_mobile_headless.yaml` | `riscv64-mobile-release` | `virt` / `512M` | Serial-only (`BHARAT_BOOT_GUI=OFF`) |

---

## What Runs Inside the Native Mobile OS Image

In graphical mobile builds (`BHARAT_DEFAULT_INIT_PROFILE=MOBILE`), `init` starts independent native userland services over capability-checked kernel IPC:

- Core services: `namesvc`, `process_manager`, `vm_manager`, `devmgr`, `faultmgr`
- Display and input: `boot_displayd`, `display_broker`, `input_service`
- Mobile services: `mobile_telephony` (`"mobile.telephony"`) and `device_power` (`"system.device_power"`)
- Mobile shell: `gui_showcase` running the LVGL mobile UI (`BH_LAYOUT_PHONE`, `480 × 800` portrait), featuring the Anku mascot, launcher, Phone, Messages, Contacts, Connectivity, Power/Battery Settings, and System Info.

> [!NOTE]
> The interactive smartphone runtime, services, and LVGL mobile apps are integrated on `developer` (BH-MOB-WP-001 through BH-MOB-WP-004). In QEMU, cellular telephony (`sim_modem_v1`, `is_simulated = 1`) and battery/thermal telemetry use deterministic simulated backends; physical modem and PMIC drivers fail closed until real board support (such as PinePhone A64) is integrated. See [docs/architecture/mobile/README.md](../../architecture/mobile/README.md) for the hardware capability matrix and IPC contracts.

---

## Automated Mobile Verification & Smoke Testing

### Headless Mobile Smoke Tests

```powershell
# Windows PowerShell
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/x86_64_mobile_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/arm64_mobile_headless.yaml --smoke
.\nirmaan.ps1 build --target-yaml delivery/targets/qemu/riscv64_mobile_headless.yaml --smoke
```

### Real-Pixel & Touch/Click GUI Smoke Tests

```bash
# Linux / WSL / macOS (use `python` on Windows PowerShell)
python3 tools/test/qemu_mobile_e2e.py --arch all --timeout 90
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/x86_64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/arm64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/riscv64_mobile_gui.yaml --input --click 55 230
```

### Host Security & Runtime Tests

```bash
cmake --preset=host-test
cmake --build --preset=host-test --target test_mobile_runtime_wp003 test_mobile_security_wp003r
ctest --test-dir build/host-test -R "host_test_mobile_" --output-on-failure
```

### Profile Smoke Gate

```bash
python3 tools/agents/verify.py --profile-smoke mobile
```

---

## Related Documentation

- [BUILD.md](../../../BUILD.md) — Complete Bharat-OS build, run, test, and verification guide
- [docs/architecture/mobile/README.md](../../architecture/mobile/README.md) — Native Bharat Mobile OS architecture, SIM security model, IPC contracts, and hardware capability matrix
- [docs/dev/build/ENV_PREP.md](ENV_PREP.md) — Toolchain and emulator installation guide
