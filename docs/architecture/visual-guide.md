---
title: Bharat-OS Visual Architecture Guide
status: Active
owner: Architecture Working Group
last_updated: 2026-12-30
tags:
  - architecture
  - kernel
  - personalities
  - service-composition
  - product-profiles
see_also:
  - README.md
  - kernel/buec-unified-execution-core.md
  - syscall/README.md
  - hardware-capability-packs.md
  - ../roadmap/MASTER-PLATFORM-ROADMAP.md
---

# Bharat-OS visual architecture guide

Bharat-OS is a capability-based operating platform with one common kernel foundation and different product compositions. A tiny controller, a desktop, a Linux application and a network appliance do not need identical binaries, policies or service sets.

This guide explains the relationships between layers. It is **informative**, not a new architecture decision, ABI specification or maturity assessment. The [contract index](CONTRACTS.md), accepted ADRs and [implementation maturity registry](../../interface/contracts/implementation_maturity.json) remain authoritative.

## 1. Platform map: what belongs where?

![Target platform architecture: industry applications, capability packs, personalities, reusable services, kernel, hardware and delivery](../assets/architecture/platform-architecture.svg)

The platform-level map is a **target architecture**. In particular, a product box is a design direction rather than a shipped operating system.

| Layer | Responsibility | Source |
|---|---|---|
| Applications and experiences | Native UI, device demonstrations and product workloads | [experience](../../experience/) |
| Personalities and SDK | ABI translation, application libraries and native contracts | [personalities](../../core/personalities/), [interface](../../interface/) |
| Core services | Process and VM management, device ownership, networking, fault reporting and policy | [services](../../core/services/) |
| Reusable stacks | Protocols, middleware and domain-specific functionality | [stacks](../../core/stacks/) |
| Common kernel | Privilege enforcement, scheduling mechanisms, process/thread objects, IPC, memory protection and capability ownership | [kernel](../../core/kernel/) |
| Hardware adaptation | ISA traps and CPU control, HAL contracts, device drivers, board integration | [arch](../../core/arch/), [HAL](../../core/hal/), [drivers](../../core/drivers/) |
| Delivery and verification | Profiles, manifests, dependency resolution, builds, packaging and qualification | [delivery](../../delivery/), [tools](../../tools/), [quality](../../quality/) |

Not every library or ABI call is a system call. A library may finish a calculation locally, while access to protected resources crosses a kernel-authorized boundary. Driver placement varies today: the target is isolated user-space drivers where feasible, but the current [kernel build](../../core/kernel/CMakeLists.txt) still links transitional driver and personality code into the privileged image.

## 2. Inside the common kernel

![Per-core execution: unprivileged clients enter enabled ABI handlers, CPU-local schedulers own local resources, bounded requests coordinate owners, and HAL implements architecture-specific operations](../assets/architecture/per-core-execution.svg)

The diagram uses two CPUs for clarity. One-CPU images omit unnecessary remote machinery; SMP images scale the core-local model to the configured and discovered processors.

- **Local execution:** an eligible operation can run on the executing CPU. The scheduler maintains local execution entities and chooses runnable threads subject to policy and affinity constraints.
- **Resource authority:** a thread's current CPU and its program/resource home CPU need not be the same. Owner-controlled mutations require the appropriate local or remote authority path; do not mutate another CPU's run queue or capability objects directly.
- **Remote coordination:** bounded commands, replies and interrupt doorbells support selected cross-core operations. An owner validates authority before changing state. The exact transport and failure handling depend on the operation.
- **Memory:** all supported protection models enforce their own isolation contracts. Full MMU, MMU-Lite and MPU/PMP are not interchangeable; capabilities such as page-table mappings or copy-on-write cannot be assumed on every target.
- **Protection:** the kernel owns the permission checks and fault-safe usercopy for the operations that require them. Embedded handles from userspace must be checked after copying them into trusted memory.

### Implemented evidence versus target

The maturity registry records `PARTIAL` for these paths. The following examples are previously recorded evidence, not new tests executed for this guide.

| Subsystem | Recorded evidence | Remaining boundary |
|---|---|---|
| SMP scheduling and IPIs | Four-CPU QEMU targets (two on Cortex-R52 MPU), `SMP_SCHED_MASK`, `SMP_IPI_MASK`, `SMP_EXIT_MASK` and `SMP_MOVE_MASK` | Real hardware qualification and CPU recovery are not established. |
| Cross-core capability revocation | `SMP_CAP_MASK` plus stopped-CPU and host ownership tests | User-process mapping revocation under active use and actual IOMMU qualification are not established. |
| TLB invalidation | `SMP_TLB_MASK` covers kernel mappings | ARM64 uses hardware broadcast, RISC-V firmware remote fence, and x86-64 an interrupt/acknowledgment path. The legacy mock-tested message transport is not the runtime implementation. |
| uRPC fabric | Host ring/dispatch tests and per-CPU draining in QEMU | The maturity register records capability requests as production fabric traffic; do not infer that all cross-core work shares this transport. The old bootstrap channel is separate and incomplete. |
| VM management | `USER_INIT: VM_CLIENT_OK`, `OWN_SPACE_OK`, `LENT_SPACE_ENDED_OK` | Broader lifecycle orchestration remains partial. |

Read the [Unified Execution Core (BUEC)](kernel/buec-unified-execution-core.md), [kernel memory allocators](memory/kernel-memory-allocators.md), and [kernel source](../../core/kernel/) for the detailed mechanisms and design trade-offs.

### GP, RT and MIX: choose the execution policy, not a separate kernel

| Execution profile | Intended use | Important constraint |
|---|---|---|
| GP | Desktop, applications, background services, throughput-oriented networking | Fairness, latency and throughput need measurement under load. |
| RT | Time-sensitive control loops, watchdog and deterministic data acquisition | Bounded allocation alone does not prove deadlines; admission, budgets, interrupts and shared-resource interference must be qualified. |
| MIX | Robotics, AI plus control, complex vehicles, telecom | Reserve resources for time-sensitive work and constrain general-purpose interference. Affinity and reservations must be enforced, not merely requested. |

The [core kernel roadmap](../roadmap/CORE-KERNEL-ROADMAP.md) tracks remaining RT and mixed-criticality work. A GP or MIX selection is not a hard real-time guarantee.

## 3. Native, Linux, Android and Windows

![Unified execution core and personality paths](kernel/assets/buec-architecture.svg)

Native applications use Bharat-OS contracts directly. Foreign ABI handlers translate the requested semantics into common execution mechanisms; they do not boot a second Linux or Windows kernel. Compatibility programs run in user mode, but enabled compatibility handlers can run in the privileged kernel image today. Hypervisor guests are a distinct planned architecture with their own kernels.

| Interface | Example | Qualification boundary |
|---|---|---|
| Native | Capability-mediated IPC, process/thread start, memory objects | Native kernel mechanisms and service authority paths vary by profile. |
| Linux | Static programs, threads, fork/wait, offered-image exec, pipes, futexes, signals and groups | The registry records partial compatibility; ordinary files and shared libraries remain unsupported; copy-on-write is limited to enabled full-MMU targets. |
| Android | Linux-derived syscall translation and Binder-related contracts | Guarded subset; not a complete Android application/runtime environment. |
| Windows | NT status, handle and thread/wait translation | Partial; not full Win32 compatibility. |

The current kernel build includes the enabled personality objects; compatibility remains logically separated in [core/personalities](../../core/personalities/). See the [syscall and personality architecture](syscall/README.md) for dispatch paths, ABI authorities and security boundaries.

## 4. Core services: a policy example

A product's service graph is not one giant privileged driver. For example, the documented simulated conveyor separates sensing, decisions and actuator authorization:

```mermaid
flowchart LR
    H["Simulated device"] --> S["Sensor hub"]
    S --> C["Controller"]
    C --> A["Actuator manager"]
    A --> H
    K["Kernel: authorized IPC, time and isolation"] -.-> S
    K -.-> C
    K -.-> A
```

In the [sensor-to-actuator demonstration](services/sensor-to-actuator.md), the sensor hub checks samples, the controller chooses a command, and the actuator manager bounds the command and handles stale inputs. The simulated drive turns off on failure. This is evidence for a specific QEMU demonstration, not proof of a real machine's safety.

## 5. Product recipes and industry stacks

![Illustrative industry recipes: 12 examples of CPU, memory, execution profile and required driver/service combinations](../assets/architecture/industry-product-recipes.svg)

These recipes show **possible choices**, not validated pack manifests or guarantees of supported boards. Product selection is a combination of orthogonal settings:

- **Board and ISA:** CPU, RAM, interrupts, peripherals and boot protocol.
- **Memory:** Full MMU, MMU-Lite or MPU/PMP as supported by the board.
- **Execution:** GP, RT or MIX.
- **Personality:** native or the explicitly enabled compatibility interface.
- **Device/footprint/display:** constrain resource use and optional services/UI.
- **Capability pack:** selects facilities, drivers, services, applications, grants and acceptance criteria.

The examples for drones, automotive, robotics, medical devices or other safety-relevant systems are architecture directions only. Physical I/O validation, timing evidence, hazard analysis and applicable certification are separate work.

| More product examples | Dependencies to qualify |
|---|---|
| Advanced robotics | Camera/LiDAR, motor interfaces, time synchronization, isolated AI compute and safe-state control |
| Cellular modem / phone | Modem interface (AT/QMI/MBIM as appropriate), SIM, audio, network and telephony services |
| Wearables | Small display, low-power sensors, wireless, battery and wake management |
| Medical or measurement instruments | Sensor acquisition, accurate timestamps, fault reporting and domain-specific qualification |
| POS / retail | Display/input, secure communications, peripheral drivers and secure element where required |
| Agriculture / energy | Sensor/actuator drivers, field protocols, connectivity, persistent telemetry |

Track the evolving definitions in the [master platform roadmap](../roadmap/MASTER-PLATFORM-ROADMAP.md) and [hardware capability packs](hardware-capability-packs.md).

## 6. From product recipe to image

```mermaid
flowchart TD
    P["Pack manifest + target board + profiles"] --> R["Pack resolver: dependencies, grants, maturity, hardware"]
    R --> Q{"Resolution"}
    Q -->|REFUSED| X["Correct contradictory or unsupported configuration"]
    Q -->|BLOCKED| Y["Implement or qualify missing requirement"]
    Q -->|RESOLVED| B["Nirmaan: configure, build, link, package"]
    B --> V["Verify switches, linker map, modules and size budget"]
    V --> T["Run target smoke and acceptance checks"]
    T --> E["Evidence and pack report"]
    E --> H["Physical board qualification: separate step"]
```

A valid resolution is not runtime qualification. For a pack-linked build, artifact checks verify composition, and the smoke run must actually observe the acceptance markers. A simulation pass does not imply actual hardware qualification or certification.

For example, [industrial/monitor.yaml](../../delivery/packs/industrial/monitor.yaml) declares ARM64, MMU-Lite, RT, native, no display, one CPU, specific grants and an explicit resource budget. It excludes unrelated compatibility layers and drivers. Its [QEMU target](../../delivery/targets/qemu/arm64_industrial_monitor_headless.yaml) is a reproducible example:

```bash
python3 -m tools.pack_resolver resolve delivery/packs/industrial/monitor.yaml
./nirmaan run --target-yaml delivery/targets/qemu/arm64_industrial_monitor_headless.yaml --smoke
```

These are repository commands, not new execution evidence. See the [pack resolver documentation](hardware-capability-packs.md) and [image verification implementation](../../tools/pack_resolver/image.py).

## 7. Where to continue

| Goal | Reference |
|---|---|
| Implement kernel mechanisms | [Core kernel roadmap](../roadmap/CORE-KERNEL-ROADMAP.md) |
| Implement system services | [Core services roadmap](../roadmap/CORE-SERVICES-ROADMAP.md) |
| Add a device or board | [Driver roadmap](../roadmap/DRIVER-ROADMAP.md), [board roadmap](../roadmap/HARDWARE-BOARD-ROADMAP.md) |
| Build product images and installation tooling | [Product delivery roadmap](../roadmap/PRODUCT-DELIVERY-ROADMAP.md), [BUILD.md](../../BUILD.md) |
| Verify maturity instead of assuming support | [Maturity registry](../../interface/contracts/implementation_maturity.json), [evidence matrix](evidence-matrix.md) |
| Select an active development issue | [GitHub master backlog #1364](https://github.com/CloudCarpentry/Bharat-OS/issues/1364) (live planning; not an architectural authority) |

The SVGs in this guide are editable source diagrams. Keep their text alternatives, distinction between current and target, and profile qualifiers when updating them. No new ABI, ownership or policy decisions are introduced here.

## 8. Heterogeneous compute and HMEM

![Compute architecture](../assets/architecture/heterogeneous-compute-stack.svg)

![Compute capability tiers](../assets/architecture/heterogeneous-compute-tiers.svg)

![HMEM memory fabric](../assets/architecture/hmem-fabric.svg)

![Mixed-criticality robot example](../assets/architecture/heterogeneous-robot-scheduling.svg)

These diagrams describe proposed compositions. CPU instruction acceleration is separate from managed device jobs; advanced device DMA and GPU/NPU execution require real drivers and hardware evidence. See [compute architecture](compute/heterogeneous-compute-architecture.md) and [HMEM](compute/BHCF-001-heterogeneous-memory.md).

## 9. Timing and real-time event delivery

![Clock resolution is not response time](../assets/architecture/timing/clock-resolution-vs-latency.svg)

![Periodic tick versus deadline](../assets/architecture/timing/tick-vs-deadline.svg)

![Per-core timer engine](../assets/architecture/timing/per-core-deadline-engine.svg)

![Mixed-criticality timing](../assets/architecture/timing/mixed-criticality-timing.svg)

![Clock synchronization plane](../assets/architecture/timing/time-synchronization-plane.svg)

These are proposed deadline and synchronization designs; existing monotonic time and tickless idle are foundations, not guarantees. [Timing platform](kernel/timing/README.md) · [OS comparison](kernel/timing/os-timer-comparison.md) · [Time synchronization](services/time-synchronization.md) · [Roadmap](../roadmap/TIME-PRODUCTION-ROADMAP.md).
