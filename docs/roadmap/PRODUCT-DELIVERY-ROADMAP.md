---
title: Bharat-OS Product Delivery, Packaging & Nirmaan Roadmap
status: Proposed
owner: Build & Delivery Working Group
last_updated: 2026-12-30
tags:
  - roadmap
  - nirmaan
  - delivery
  - packaging
  - sbom
  - ota
see_also:
  - MASTER-PLATFORM-ROADMAP.md
  - HARDWARE-BOARD-ROADMAP.md
  - ../architecture/hardware-capability-packs.md
  - ../../BUILD.md
---

# Build, Installation, Image Creation & Publishing Roadmap

Bharat-OS must deliver **bootable, installable, signed, and verifiable products** for every target board — not merely a raw `kernel.elf`.

---

## 1. Eight-Stage Product Delivery Pipeline

![Nirmaan 8-Stage Build, Image & Delivery Pipeline](../assets/roadmap/nirmaan-delivery-pipeline.svg)

<details>
<summary>Mermaid diagram (text fallback)</summary>

```mermaid
flowchart TD
  S1["1. Select product (Board + profile + arch + industry pack)"]
  S2["2. Resolve dependencies (Kernel, services, drivers, capability policy)"]
  S3["3. Configure and build (Toolchain, memory map, binaries, libraries)"]
  S4["4. Create bootable image (Firmware, bootloader, FS, apps, metadata)"]
  S5["5. Verify product (Emulator, resource budgets, security, HW tests)"]
  S6["6. Sign and publish (Checksums, SBOM, release notes, signed manifests)"]
  S7["7. Install or deploy (USB, SD, JTAG, flash, VM, network)"]
  S8["8. Manage lifecycle (Updates, rollback, diagnostics, recovery)"]
  S1 --> S2 --> S3 --> S4 --> S5 --> S6 --> S7 --> S8
```

</details>

---

## 2. Target Image Formats by Device Class

| Device Class | Required Delivery Formats |
|---|---|
| x86 desktop | Bootable ISO, UEFI disk image, USB installer |
| ARM64 SBC | SD-card image, eMMC image |
| RISC-V SBC | Board-specific SD or flash image |
| Embedded MCU | ELF, BIN, HEX, optionally UF2 |
| Automotive ECU | Signed firmware package and flash manifest |
| Smart TV | Board-specific disk or flash image |
| Virtual server | RAW, QCOW2, optionally VMDK |
| Cloud deployment | VM images and machine-readable image metadata |
| IoT | Compact signed firmware and update bundle |
| Industrial controller | Recovery image and product configuration |

---

## 3. Nirmaan CLI Evolution

### Already Implemented Commands
```bash
./nirmaan doctor
./nirmaan targets
./nirmaan verify --all-boards
./nirmaan test board
./nirmaan board list
./nirmaan board list --arch arm64 --format json
./nirmaan board info qemu-virt-arm64
./nirmaan board validate stm32f407_discovery
./nirmaan pack list
./nirmaan pack info industrial/monitor
./nirmaan pack validate industrial/monitor --board qemu-virt-arm64
./nirmaan product plan --pack industrial/monitor --board qemu-virt-arm64
./nirmaan product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke
./nirmaan product verify --manifest build/arm64-edge/manifests/product-manifest.json
./nirmaan resolve --pack delivery/packs/industrial/monitor.yaml
python3 -m tools.pack_resolver check
```

### Proposed Target Product-Delivery CLI
> The commands below are **target CLI designs** (not yet implemented):

```bash
./nirmaan image create --format sdcard
./nirmaan image verify
./nirmaan flash --dry-run
./nirmaan sbom generate
./nirmaan release prepare
./nirmaan release publish
```

> **Flashing Safety Rule**: Any flashing backend must verify the exact connected target device, display proposed memory writes, and require explicit confirmation before destructive operations.

---

## 4. Target Hardware Capability Pack Layout

Expand the existing `delivery/packs/` catalogue rather than inventing a second configuration system:

```text
delivery/
├── packs/
│   ├── components.yaml
│   ├── desktop/        mobile/         industrial/     automotive/
│   ├── drone/          robotics/       ai_compute/     cloud/
│   ├── network/        telecom/        media/          medical/
│   ├── energy/         agriculture/    semiconductor/
├── targets/
│   ├── qemu/           renode/         hardware/
├── images/
├── manifests/
├── security/
└── releases/
```

Every pack declares supported architectures/boards, memory & execution profiles, required kernel facilities, drivers, services, protocols, applications, capability grants, resource budgets, acceptance criteria, explicitly excluded components, and qualification status.

---

## 5. Delivery & Installer Work Packages

| Work Package | Development Scope | Priority |
|---|---|---|
| `BH-DEL-001` | Board catalogue and board-pack compatibility checker | P0 |
| `BH-DEL-002` | Reproducible output and image manifests | P0 |
| `BH-DEL-003` | RAW, SD card, and embedded image generators | P1 |
| `BH-DEL-003A` | Deterministic dry-run RAW and SD-card image layout planner and validator (implemented; no image writer and no real board layout declarations yet, so real hardware plans are BLOCKED). See [image layout guide](../guides/image-layout-planning.md). | P1 |
| `BH-DEL-004` | x86 bootable ISO generation | P1 |
| `BH-DEL-005` | Flashing backend framework and dry-run | P1 |
| `BH-DEL-006` | OpenOCD, DFU, fastboot, and SD imaging backends | P1 |
| `BH-DEL-007` | Native desktop graphical installer | P2 |
| `BH-DEL-008` | Headless industrial provisioning tool | P1 |
| `BH-DEL-009` | Cloud VM image generation | P2 |
| `BH-DEL-010` | Signed manifest and artifact verification | P1 |
| `BH-DEL-011` | SBOM and dependency/license reports (FB-007E/F/G implemented; real-target qualification run on x86_64 GUI and RV32 MPU headless, strict release gates still PARTIAL/BLOCKED — see [FB-007G review](../reviews/FB-007G-REAL-PRODUCT-EVIDENCE.md)) | P1 |
| `BH-DEL-012` | OTA updates and rollback | P1 |
| `BH-DEL-013` | Recovery firmware and recovery partition | P1 |
| `BH-DEL-014` | CI release publishing pipeline | P1 |
| `BH-DEL-015` | Public hardware compatibility catalogue | P1 |
| `BH-DEL-016` | GUI installer and board-flashing app for Windows/Linux | P2 |
