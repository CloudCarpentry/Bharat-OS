<p align="center"><img src="delivery/assets/branding/banner.gif" alt="Bharat-OS — Verified. Sovereign. Open." width="100%"/></p>

# Bharat-OS

**One capability-based operating platform, from small controllers to multicore systems.**

[![Gate 1 — PR fast](https://github.com/CloudCarpentry/Bharat-OS/actions/workflows/gate1-pr-fast.yml/badge.svg)](https://github.com/CloudCarpentry/Bharat-OS/actions/workflows/gate1-pr-fast.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue)](LICENSE)
[![Active development](https://img.shields.io/badge/Maturity-Active%20development-orange)](docs/architecture/implementation-maturity.md)

Bharat-OS is an open-source operating system built around a small, capability-based, per-core kernel. One source tree targets x86_64, ARM64, RISC-V 64, ARM32 and RISC-V 32, from a protected controller with a few MiB of RAM to a multicore desktop.

Programs receive explicit authority over resources, CPUs coordinate ownership through messages, and services decide product policy outside the privileged core wherever practical. A product is a selection of drivers, services and settings — not a separate kernel fork.

**Development status:** the evidence below is primarily from QEMU and host tests. It is not physical-board qualification, safety certification, or a claim of production readiness.

![Bharat desktop shell preview](docs/assets/architecture/desktop-ui-simulator.png)

*Desktop shell preview from the tested host UI simulator (Gate 1 [CI artifact run](https://github.com/CloudCarpentry/Bharat-OS/actions/runs/52820355906)), not a QEMU guest screenshot. The x86_64 guest has a separate automated screen and input test.*

## Try it

Linux / WSL, from the repository root:

```bash
bash tools/environment/setup.sh
./nirmaan doctor
./nirmaan build desktop-x86_64 --interactive --gui
```

Windows PowerShell, after installing the prerequisites in [BUILD.md](BUILD.md):

```powershell
.\nirmaan.ps1 doctor
.\nirmaan.ps1 build desktop-x86_64 --interactive --gui
```

For a headless smoke test, use the explicit target:

```bash
./nirmaan build --target-yaml delivery/targets/qemu/x86_64_desktop_headless.yaml --smoke
```

See [build, package, run and debug](BUILD.md) for toolchains, other architectures, memory footprints, mobile/GUI targets, and board-specific workflows.

## Why Bharat-OS?

![From product-specific stacks to a reusable platform](docs/assets/architecture/why-bharat-os.svg)

Instead of maintaining separate OS stacks for every product, compose a common kernel with the appropriate memory protection, scheduling, services, personalities and board integrations.

## Architecture

![Six BHARAT architectural principles](delivery/assets/branding/bharat-os-architecture-pillars.svg)

![Platform layers](docs/assets/architecture/platform-architecture.svg)

| Layer | Responsibility | Source |
|---|---|---|
| Applications | Desktop, terminal, demonstrations | [experience/](experience/) |
| Services and stacks | Names, process and VM policy, device services, protocols | [core/services/](core/services/), [core/stacks/](core/stacks/) |
| Personalities | Native and compatibility interfaces | [core/personalities/](core/personalities/) |
| Kernel | Scheduling, memory protection, capabilities and IPC | [core/kernel/](core/kernel/) |
| HAL and architecture | Timers, interrupts, CPU startup, protection | [core/hal/](core/hal/), [core/arch/](core/arch/) |
| Boards | Memory maps, devices and board bindings | [platform/](platform/) |

- **Bound authority:** capability rights are checked by the kernel. Delegation and revocation have explicit ownership rules, including cross-core coordination.
- **Per-core ownership:** each CPU owns its queues and local kernel state. Remote operations request changes from the owner. Threads may execute away from their home CPU; some operations run locally while ownership-sensitive changes are routed home.
- **Service policy:** display/input have userspace paths, while some drivers and enabled personality handlers still link into the kernel. The target is isolation where practical.

### Memory protection and scheduling

| Memory model | Purpose | QEMU coverage |
|---|---|---|
| Full MMU | Address spaces, demand paging and copy-on-write where enabled | x86_64, ARM64, RISC-V 64 |
| MMU-Lite | Address spaces with reduced VM features | All five architectures |
| MPU / PMP | Protected memory regions, no virtual-address translation | ARM32, RISC-V 32 |

| Execution profile | Purpose |
|---|---|
| GP | General-purpose workloads and load balancing |
| RT | Fixed priorities, time budgets and deadline monitoring |
| MIX | GP and RT coexist; composition and affinity can dedicate CPUs |

![Per-core execution and coordination](docs/assets/architecture/per-core-execution.svg)

### Timekeeping and hardware-adaptive scheduling

![Hardware-adaptive timing tiers](docs/assets/architecture/timing/timing-capability-tiers.svg)

Current monotonic time, per-core timer ticks, counter-based accounting and tickless idle are foundations. Sub-tick deadline scheduling, clock quality, RTC/NTP/PTP and physical timing guarantees are **planned**, not implied by nanosecond timestamps. See [timing architecture](docs/architecture/kernel/timing/README.md), [OS comparison](docs/architecture/kernel/timing/os-timer-comparison.md) and [timing roadmap](docs/roadmap/TIME-PRODUCTION-ROADMAP.md).

### Heterogeneous compute and HMEM — design direction

![Compute tiers H0 to H4](docs/assets/architecture/heterogeneous-compute-tiers.svg)

HMEM represents memory objects with explicit ownership, mapping rights, synchronization and lifetime rules. CPU instructions should use a direct supported SDK path; discrete devices need managed jobs, protection and a completion path. H0–H4 are **proposed composition tiers**, not five new kernel profiles or implemented GPU/NPU capabilities.

![HMEM memory fabric](docs/assets/architecture/hmem-fabric.svg)

Read the [visual architecture guide](docs/architecture/visual-guide.md), [heterogeneous compute architecture](docs/architecture/compute/heterogeneous-compute-architecture.md), [HMEM contract](docs/architecture/compute/BHCF-001-heterogeneous-memory.md) and [production roadmap](docs/roadmap/HMEM-PRODUCTION-ROADMAP.md).

## What works today

The table describes scoped QEMU or host evidence, not blanket feature maturity.

| Area | Demonstrated capability | Still missing / limited |
|---|---|---|
| SMP | Four CPUs on the five architecture families in applicable targets; two on Cortex-R52; thread migration and failure detection tests | Hardware qualification; failed-CPU recovery |
| Native programs | Threads, shared memory in supported profiles, resource limits, C runtime | General persistent filesystem and full libc coverage |
| Real time | Fixed priorities, time budgets, deadline monitoring and priority-inheritance mutexes | Board timing and proven worst-case bounds |
| Linux personality | Selected unmodified static programs, threads, fork/wait, exec from offered images, signals, pipes; COW in enabled profiles | General files, dynamic linking, complete Linux ABI; full RVV user-state support |
| Desktop | Windows, taskbar, terminal, monitor and screen/input smoke tests | Broad application ecosystem and hardware graphics |
| Fault handling | Watchdog and simulated conveyor fault response | Physical sensors, drives and safety validation |
| Industry packs | Resolver and scoped industrial monitor/conveyor boot examples | Remaining pack dependencies and end-to-end qualification |
| Small devices | RISC-V 32 protected 2.5 MiB RAM QEMU target; C-DAC ARIES v3.0 / THEJAS32 RV32IM 250 KiB SRAM Native RT cross-compile &amp; ISA validation | Testing on actual boards |
| Android / Windows | Partial interface foundations | Ordinary applications do not yet run |
| Accelerators | HMEM and accelerator job contracts, CPU-backed foundations | Actual GPU/NPU execution, complete DMA isolation and device-memory backends |

### Indigenous RISC-V silicon (C-DAC VEGA / THEJAS32 & SHAKTI)

![Bharat-OS indigenous RISC-V platform composition](docs/assets/architecture/indigenous-riscv-platforms.svg)

Bharat-OS composes a single kernel tree across indigenous Indian RISC-V platforms: **C-DAC ARIES v3.0 (THEJAS32 / VEGA ET1031 RV32IM)** via a 250 KiB SRAM-resident Machine-mode Native RT profile (`BHARAT_PROFILE_NONE` + `BHARAT_COMPACT_RT_PROFILE`, with BootROM reservation and 2 MiB non-XIP SPI flash), and **IIT Madras SHAKTI (E/C/I-Class RV64)** via `shakti-ref` presets and `shakti_sdk` compatibility shims. See [platform/boards/aries_v3/](platform/boards/aries_v3/README.md) and [SHAKTI integration plan](docs/architecture/SHAKTI_BHARAT_OS_IMPLEMENTATION_PLAN.md).

Linux targets exist for x86_64, ARM64, ARM32 and RISC-V 64; the PR-fast gate includes the first three. RISC-V 64 requires a verified scalar toolchain until complete vector-state support exists.

### Verification

[Gate 1](.github/workflows/gate1-pr-fast.yml) runs host and contract checks, five standard architecture targets, selected Linux targets, compact RV32 targets and x86_64 desktop picture/input acceptance. The [full build guide](BUILD.md) describes wider SMP, MMU-Lite and MPU qualification. A boot marker is not evidence of unrelated features.

<!-- START MATURITY TABLE -->

| Registered maturity | Areas |
|---|---:|
| PARTIAL | 26 |
| **Total** | **26** |

<!-- END MATURITY TABLE -->

The [maturity registry](interface/contracts/implementation_maturity.json) is authoritative. See the [generated evidence table and gate semantics](docs/architecture/implementation-maturity.md); a PARTIAL entry cannot be advertised as production-ready.

## Design decisions

| Decision | Benefit | Trade-off |
|---|---|---|
| Kernel enforces, services decide | Product-specific policy stays outside privileged code | IPC and service lifecycle cost |
| Per-core ownership | Clear ownership and fewer shared locks | Remote requests and replies |
| Explicit capabilities | Least authority; checked delegation | Rights setup and lifetime tracking |
| Time budgets with priority | Bound configured CPU consumption | Admission and budget policy required |
| Generated syscall ABI | Consistent numbers, arguments and validation | Compatibility review for changes |
| Fail closed for unsupported functions | No fabricated success | Profiles may refuse operations |

**Application interfaces:** [Native, Linux, Android, Windows and POSIX syscall architecture](docs/architecture/syscall/personality-syscall-support.md) · [current ABI catalogue](docs/architecture/syscall/personality-syscall-catalogue.md) · [planned compatibility work](docs/roadmap/PERSONALITY-SYSCALL-ROADMAP.md). Registered calls are not necessarily fully supported.


See the [ADRs](docs/adr/) for rationale, including [time budgets](docs/adr/ADR-057-time-budgets.md) and [priority inheritance](docs/adr/ADR-058-priority-inheritance.md).

## Status and planned product directions

Near-term priorities are physical-board qualification, persistent storage and files, wider Linux coverage, production device management, hardware-backed heterogeneous compute with isolation, and signed updates with recovery.

![Industry product compositions](docs/assets/architecture/industry-product-recipes.svg)

Industrial automation, automotive, energy, agriculture, mobile, semiconductor, AI, telecom/RAN, networking and server products require different qualified components. Vehicles, aircraft and medical systems additionally require application-specific safety analysis and certification; these are long-term directions, not certified offerings.

## Repository and contributing

- [Build guide](BUILD.md) · [Visual architecture](docs/architecture/visual-guide.md) · [Master roadmap](docs/roadmap/MASTER-PLATFORM-ROADMAP.md)
- [Core kernel roadmap](docs/roadmap/CORE-KERNEL-ROADMAP.md) · [Hardware board roadmap](docs/roadmap/HARDWARE-BOARD-ROADMAP.md) · [Product delivery](docs/roadmap/PRODUCT-DELIVERY-ROADMAP.md)
- [Targets](delivery/targets/) · [Packs](delivery/packs/) · [SDK and contracts](interface/) · [Tests](quality/)
- [Contributing](CONTRIBUTING.md) · [Agent guidance](AGENTS.md) · [MIT license](LICENSE)

**Verified. Sovereign. Open.** Build the platform once; compose products from qualified components.
