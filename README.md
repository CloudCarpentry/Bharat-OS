<p align="center">
  <img
    src="delivery/assets/branding/banner.gif"
    alt="Bharat-OS: the B logo with a processor in it, the words Verified. Sovereign. Open., and Anku, the elephant mascot"
    width="100%"
  />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Architecture-RISC--V%20%2864%2F32%29%20%7C%20ARM%20%2864%2F32%29%20%7C%20x86__64-blueviolet" alt="Architectures">
  <img src="https://img.shields.io/badge/License-MIT-blue" alt="License">
  <img src="https://img.shields.io/badge/Maturity-Active%20Development-orange" alt="Maturity">
  <img src="https://img.shields.io/badge/QEMU%20Matrix-5%2F5%20Arch%20Passing-brightgreen" alt="QEMU Matrix">
</p>

<p align="center">
  <strong>A capability-secure, composable operating platform for software-defined edge systems.</strong>
</p>

<p align="center">
  <em>Build the operating platform once. Compose the product many times.</em>
</p>

---

## 🧭 Why Bharat-OS?

Computing at the edge is changing. Modern systems increasingly combine CPUs, GPUs, NPUs, high-speed networking, sensors, real-time workloads, and continuously updated software.

Building these products today often requires stitching together a legacy OS or RTOS, proprietary vendor BSPs, separate accelerator runtimes, security components, isolated networking stacks, telemetry agents, update systems, and hundreds of product-specific patches:

```text
Linux / RTOS
   +
vendor BSP
   +
vendor GPU runtime
   +
vendor NPU runtime
   +
security daemon
   +
network services
   +
OTA mechanism
   +
custom process supervisor
   +
custom telemetry
   +
product-specific scheduler tuning
   +
hundreds of device-specific patches
```

Bharat-OS explores a different model: **make the operating platform itself reusable.**

Instead of creating separate, unrelated device-specific forks, Bharat-OS aims to reduce integration complexity through a strict capability-based architecture.

We distinguish between our **architectural design goals** and the **current implementation state** today:

- **Architecture-specific code separated from HAL and common kernel logic**
  - *Goal:* Clean boundaries for multi-arch portability.
  - *Reality:* Strong alignment implemented today across x86_64, ARM64, and RISC-V 64/32 platforms in `core/arch/` and `core/hal/`.
- **Hardware-adaptive capability discovery**
  - *Goal:* Unified discovery of CPU features without hardcoded assumptions.
  - *Reality:* Implemented and runtime-verified across architectures to populate feature matrices.
- **Capability-based security**
  - *Goal:* Complete, system-wide, fail-closed capability enforcement across all async IPC and system calls.
  - *Reality:* The foundational capability model (c-nodes, capabilities, revocation) is implemented and test-verified, but strict end-to-end enforcement across all service boundaries remains in active hardening (currently partial).
- **Per-core kernel architecture and cross-core communication**
  - *Goal:* No cross-core mutable locks. State manipulated via lockless URPC channels.
  - *Reality:* The primitive URPC messaging foundations and per-CPU state structures are implemented and baseline verified; reliability hardening is ongoing.
- **Configurable GP, RT and MIX execution profiles**
  - *Goal:* A single codebase adapting scheduler/mode policies per product profile.
  - *Reality:* Foundation for profiles exists, but dynamic tuning/RT strictness is still in development.
- **Native system calls and userspace service contracts**
  - *Goal:* All system calls defined through generated metadata contracts.
  - *Reality:* The unified metadata-driven syscall dispatch (`native_syscalls.json`) and cross-arch trap handlers are fully implemented and act as the baseline security perimeter.
- **Device and accelerator abstraction**
  - *Goal:* Unified capability-safe queues for PCIe devices, NPUs, and GPUs.
  - *Reality:* The baseline control plane and `accelmgr` event loop exist, but physical end-to-end hardware acceleration pipelines are scaffolds awaiting production drivers.
- **Manifest-driven service initialization**
  - *Goal:* Declarative, unprivileged dependency startup without hardcoded init sequences.
  - *Reality:* The foundational `init` process loading modules via declarative payloads is implemented; full supervisory and lifecycle recovery depths are partially implemented.
- **Platform and device profiles**
  - *Goal:* Explicit profiles determining boot-time capabilities.
  - *Reality:* Baseline implemented; configurations dynamically choose isolation rules (e.g. MMU-FULL vs MMU-LITE).
- **Multi-architecture build and delivery tooling**
  - *Goal:* Simple one-command developer workflow.
  - *Reality:* Implemented. The `nirmaan` build CLI successfully orchestrates 5-architecture builds and emulations today.
- **Unified observability and diagnostics**
  - *Goal:* Integrated telemetry without disjoint agents.
  - *Reality:* Baseline shell and text-logging exists; comprehensive distributed tracing is partial.

The goal is not to write a separate OS fork for every new device. **The goal is one stable architectural foundation from which many distinct products can be composed.** Note: Bharat-OS is in active development; it does not currently replace all vendor BSPs, GPU/NPU runtimes, Linux compatibility stacks, or OTA solutions unless explicitly verified in our evidence matrix.

<p align="center">
  <img
    src="docs/assets/architecture/platform-architecture.svg"
    alt="Bharat-OS Target Architecture: One Kernel, Many Products"
    width="92%"
  />
</p>

See the [Multi-Industry Platform Development Roadmap](docs/roadmap/MASTER-PLATFORM-ROADMAP.md) and the active convergence backlog in [ROADMAP.md](ROADMAP.md) for the complete platform, hardware board, Nirmaan delivery, and industry pack plans.

---

## 🛡️ The BHARAT Architecture

The core of Bharat-OS is built upon six foundational pillars that form the BHARAT acronym:

<p align="center">
  <img
    src="delivery/assets/branding/bharat-os-architecture-pillars.svg"
    alt="The six BHARAT architecture principles"
    width="100%"
  />
</p>

### B — Bound Authority
Access is capability-mediated. Every operation's authority explicitly identifies the target object, specific rights, scope, and lifetime rather than depending on ambient or broad supervisor privilege.
*(Note: Complete, system-wide capability enforcement across all async IPC paths is an ongoing target architecture under active hardening; our transitional image currently uses boot-time configurations as we close these gates.)*

### H — Heterogeneous Compute
Bharat-OS is designed to treat CPUs, GPUs, NPUs, DSPs, high-speed NICs, and domain accelerators as first-class managed compute resources rather than opaque peripherals.

The architecture separates heterogeneous compute across four layers:

* **Kernel:** Provides deterministic mechanisms for capability enforcement, queue/fence primitives, memory isolation, DMA/IOMMU integration, IPC/uRPC, and fault containment.
* **Drivers:** Implement device-specific queue, register, interrupt, and data-movement mechanisms behind stable hardware contracts.
* **Services:** Manage accelerator admission, placement, scheduling policy, health, failover, power, and thermal governance.
* **Runtime:** Selects execution backends and handles higher-level workload and graph execution outside the kernel.

**Current implementation status:** Bharat-OS already contains accelerator-specific capability types, neutral job/fence contracts, backend-dispatch infrastructure, accelerator-memory primitives, virtual accelerator scaffolding, and `accelmgr`/telemetry service contracts. End-to-end hardware accelerator execution and policy orchestration remain under active implementation and validation.

### A — Architecture Independent
Stable, unified HAL and trap boundaries separate common operating mechanisms from ISA-specific and SoC-specific implementations across 64-bit and 32-bit platforms:

```text
                                Bharat-OS Core
                                      │
                                  Unified HAL
                  ┌───────────────┬───┴───┬───────────────┐
                  │               │       │               │
               RISC-V            ARM    x86-64          Memory
             (64 / 32)        (64 / 32)                Models
                  │               │       │          ┌────┴────┐
                  │               │       │      MMU-Full   MMU-Lite / MPU
                  └───────────────┼───────┘     (64-bit)       (32-bit)
                                  │
                          Platform / Board BSP
```

### R — Resource Ownership
Mutable kernel and platform resources must have explicit single-cpu owners. Cross-core state manipulation and scheduling actions are strictly coordinated through fixed-size, allocation-free, by-value command rings (uRPC/MPSC) rather than arbitrary remote lock mutations:

```text
CPU 0                     CPU 1
┌─────────────┐          ┌─────────────┐
│ Runqueue 0  │          │ Runqueue 1  │
│ CPU0 owns   │          │ CPU1 owns   │
└──────┬──────┘          └──────┬──────┘
       │                         │
       └──── commands / uRPC ────┘
```
*(Note: Per-core scheduler ownership, bounded TLB shootdown hardening, and PMM ownership are P0 architectural invariants actively being locked and verified in our current roadmap to guarantee fault isolation.)*

### A — Adaptive Profiles
A single architectural foundation allows you to select and load different unprivileged services, power-management policies, and protocol stacks for different product classes without contaminating the core build or spawning divergent kernel source forks.

### T — Trusted Lifecycle
Product trust extends far beyond secure boot. Continuous runtime health telemetry, fault containment, secure unprivileged updates (A/B rollbacks), and long-term security maintenance are integrated directly into the platform architecture to ensure edge devices remain securely operable for years.

---

## 🏗️ How Bharat-OS Is Architecturally Different

Unlike monolithic kernels that run massive driver and networking frameworks in supervisor mode, or basic RTOS models that lack rigid domain boundaries, Bharat-OS enforces a strict multi-layer separation between mechanism and policy:

1. **Hardware / ISA (`core/arch/`):** Deep, architecture-specific logic handling traps, low-level bootstrapping, and exception routing (e.g., `x86_64`, `arm64`, `riscv64`).
2. **Architecture-specific implementation:** Adapting the CPU features to internal Bharat-OS models.
3. **Hardware Abstraction Layer (HAL):** Unified contracts ensuring the core kernel never deals with architecture-specific registers directly.
4. **Core Kernel (`core/kernel/`):** An ultra-minimal mechanism substrate. Capability enforcement, IPC/uRPC messaging, scheduling primitives, and hardware capability discovery belong strictly here. It *enforces* rules but *avoids* making product policies.
5. **Native Kernel Contracts (`interface/`):** Metadata-driven boundaries (like `native_syscalls.json`) mapping safe user-space requests to kernel dispatchers without manual marshaling logic.
6. **Userspace Services and SDKs (`core/services/`, `core/stacks/`):** This is where policy lives. Network protocol stacks, service lifecycle orchestration (`namesvc`, `init`, `servicemgr`), device backends, and storage drivers operate cleanly isolated from the kernel.
7. **Applications and Product Experiences (`experience/`):** Final workloads, GUIs, and diagnostic shells utilizing the SDK interfaces.

*Note on Local Dispatch:* Not every functional call must trap down through the HAL. Architecture-independent libraries can, and often do, use appropriate local dispatch abstractions without incurring kernel or HAL overhead for logical operations.

---

## 📦 One Core. Many Products.

Bharat-OS is designed for efficient, profile-driven composition. Different unprivileged policies, protocol stacks, and services are composed over a stable, unified kernel mechanism foundation:

<p align="center">
  <img
    src="delivery/assets/branding/bharat-os-product-composition.svg"
    alt="Bharat-OS product composition model"
    width="100%"
  />
</p>

| Profile | Focus & Initial Emphasis |
|---|---|
| **Bharat Edge** | Secure edge gateways, unprivileged AI inference, connectivity, and continuous health telemetry. |
| **Bharat Network** | Unprivileged routing, secure high-throughput storage, isolated network protocol paths. |
| **Bharat Industrial** | Deterministic robotic execution, unprivileged sensor/actuator polling, industrial controllers. |
| **Bharat AI** | Safe unprivileged CPU/GPU/NPU orchestration, model-graph isolation, unprivileged compute backends. |
| **Bharat Safety (Future)** | Planned high-assurance profiles targeting specialized functional safety models. |
| **Bharat Automotive (Future)** | Planned profile targeting mixed-criticality unprivileged automotive domain isolation. |

*Note: Profiles denote strategic product and design directions. Code-level composition is configured via build-time preset configurations; check the current project status for available platform components.*

---

## 🏛️ Platform Architecture

Bharat-OS defines a strict, layered architectural model where policies move upward and hardware details are cleanly isolated below:

<p align="center">
  <img
    src="delivery/assets/branding/bharat-os-platform-stack.svg"
    alt="Bharat-OS layered platform architecture"
    width="100%"
  />
</p>

1. **Applications & Domain Workloads:** Unprivileged, isolated domain applications and user services.
2. **Personalities:** Expose compatibility or domain interfaces (such as Native, Linux, or Android runtimes) unprivileged in user space, isolating guest environments from kernel internals.
3. **Stacks:** Reusable platform middleware and protocol stacks (Network, Storage, Vehicle, Media, AI).
4. **Services:** Core unprivileged platform services managing system-wide policy, security, devices, telemetry, and power decisions.
5. **Minimal Kernel:** Ring-0 core strictly containing mechanism-focused scheduling, memory isolation, capability validation, and IPC/uRPC primitives.
6. **HAL & Hardware Contracts:** Clean abstractions separating common kernel execution from ISA and platform differences (RISC-V, ARM64, x86_64).

---

## 🟢 Engineering Maturity — Evidence, Not Claims

We enforce strict, evidence-based governance to ensure that code, build graphs, and documentation derive from the same single source of truth. Below is the component maturity status mapped to verified source code:

### Maturity Legend
* **Implemented and runtime-verified:** Works end-to-end on target or in QEMU with observable runtime state.
* **Implemented and test-verified:** Works in host unit tests or focused subsystem tests.
* **Implemented but runtime-unverified:** Code exists and compiles into target, but full end-to-end validation across the system boundary isn't currently proven.
* **Partial:** Functional pieces exist, but significant components or security gates are missing.
* **Planned:** Architectural intent only.

<!-- START MATURITY TABLE -->
| Capability / Architectural Feature | Implementation Status | Primary Source Code Location | Test or Runtime Evidence | Known Limitations |
|---|---|---|---|---|
| **5-Architecture Boot Support** | Implemented and runtime-verified | `core/arch/`, `core/hal/` | `tools/run_qemu_matrix.py` | Full matrix verified (x86_64, arm64, riscv64, arm32, riscv32). |
| **Unified 12-Byte Usercopy & Exception Table** | Implemented and test-verified | `core/arch/x86/x86_64/usercopy.c` | Host-based and unit tests. | ARM/RISC-V parity validation. |
| **Metadata-Driven ABI Boundaries** | Implemented and test-verified | `tools/abi/syscall_abi.py`, `interface/contracts/` | Tested during CI; ABI lock enforced. | None. |
| **32-Bit Memory Models (MMU-Lite / MPU)** | Implemented and runtime-verified | `core/kernel/` | Runtime boot validation. | Fail-closed MMU_FULL rejection on 32-bit. |
| **Hardware-adaptive capability discovery** | Implemented and runtime-verified | `core/kernel/` | Feature matrices populate across archs. | Deep accelerator topology ongoing. |
| **Capability-based security** | Partial | `core/kernel/include/capability.h` | `test_cap_*` runtime tests pass. | End-to-end IPC fail-closed validation partial. |
| **Network Manager (`netmgr`)** | Partial | `core/services/netmgr` | Initialization logged. | Production blocking receive missing. |
| **Process Manager (`process_mgr`)** | Implemented but runtime-unverified | `core/services/process_manager` | Bootstrap payload packaged. | Dynamic real ELF loading missing. |
| **Virtual Memory Manager (`vm_mgr`)** | Starts in QEMU | `core/services/vm_manager` | Clients create, map, protect, query and end address spaces (`USER_INIT: VM_CLIENT_OK`), and lend the service their own address space to map memory into it (`USER_INIT: OWN_SPACE_OK`), also when they end meanwhile (`USER_INIT: LENT_SPACE_ENDED_OK`). | On-demand orchestration missing. |
| **Accelerator Substrate & Compute Control Plane** | Partial | `core/services/device/accelmgr` | Service declared during boot. | End-to-end hardware backend pipelines missing. |
| **Manifest-driven service initialization** | Partial | `core/services/core/init` | Discovers/reserves payloads (`namesvc`, etc.). | Subsequent daemon boot chain (e.g. `namesvc`) currently fails in some environments. |

*See `docs/architecture/evidence-matrix.md` for extended details and capabilities.*
<!-- END MATURITY TABLE -->

---

## 🎨 Architecture Reality: Current, Transitional and Target

To maintain complete architectural honesty, our engineering layers are explicitly mapped across our transitional state, target state, and native syscall boundaries.

### 1. Current Implementation (TRANSITIONAL)
*This represents today's runtime reality. High-level subsystems are statically linked into the kernel executable for bring-up, but remain modular to prepare for full unprivileged separation.*

```mermaid
graph TD
    classDef baseline fill:#311b92,stroke:#7c4dff,stroke-width:2px,color:#fff;
    classDef transitional fill:#ff6f00,stroke:#ffb300,stroke-width:2px,color:#fff;
    classDef userspace fill:#01579b,stroke:#03a9f4,stroke-width:2px,color:#fff;

    subgraph Userspace ["User Space (Applications)"]
        App1["App / Shell"]:::userspace
        App2["Diag App"]:::userspace
    end

    subgraph TrapGate ["Syscall Trap / IPC Boundary"]
        Trap["Architecture Trap Handler"]:::baseline
        Gate["Syscall Gate & Policy Check"]:::baseline
    end

    subgraph KernelImage ["Transitional Bharat-OS Kernel (kernel.elf)"]
        direction TB
        subgraph CoreMech ["Core Mechanisms [BASELINE]"]
            Sched["Scheduler (RMS/EDF/GP)"]:::baseline
            MM["VMM & PMM Memory Protection"]:::baseline
            CapTable["Capability Model & CNodes"]:::baseline
            IPCMsg["Async IPC & Messaging"]:::baseline
        end
        subgraph TransServices ["Transitional In-Kernel Services [TRANSITIONAL]"]
            SubsysMgr["Subsystem Manager"]:::transitional
            Drivers["In-Kernel Drivers (Serial, VirtIO)"]:::transitional
        end
    end

    Userspace -->|Software Interrupt / Syscall Trap| Trap
    Trap --> Gate
    Gate --> CoreMech
    Gate --> TransServices
```

### 2. Target Architecture (TARGET)
*This represents our production architectural goal: a minimal microkernel with unprivileged user-space driver isolation and capability-mediated services.*

```mermaid
graph TD
    classDef target fill:#004d40,stroke:#00bfa5,stroke-width:2px,color:#fff;
    classDef boundary fill:#455a64,stroke:#90a4ae,stroke-width:2px,color:#fff;
    classDef unpriv fill:#01579b,stroke:#03a9f4,stroke-width:2px,color:#fff;

    subgraph Userspace ["Unprivileged User Domains"]
        App["Applications / Personalities"]:::unpriv
        Pol["Policy Managers"]:::unpriv
        subgraph UnprivDrivers ["User-Space Drivers [TARGET]"]
            UD1["Network Drivers"]:::target
            UD2["Storage Drivers"]:::target
        end
    end

    subgraph CapBoundary ["Capability + IPC Mediated Boundary"]
        CapIPC["Capability Checks & IPC Messages"]:::boundary
    end

    subgraph Microkernel ["Minimal Bharat-OS Microkernel [TARGET]"]
        direction LR
        S["Scheduling Mechanisms"]:::target
        M["Memory Isolation (MMU/MPU)"]:::target
        C["Central Capability Validation"]:::target
        I["IPC & uRPC Primitives"]:::target
    end

    Userspace --> CapBoundary
    CapBoundary --> Microkernel
```

### 3. Syscall Trust Boundary (NATIVE SYSCALL BOUNDARY)
*Our metadata-driven syscall dispatch enforces a strict security perimeter, incorporating contract verification and fault-safe user-copying.*

```mermaid
flowchart LR
    classDef step fill:#311b92,stroke:#7c4dff,stroke-width:2px,color:#fff;
    classDef authority fill:#004d40,stroke:#00bfa5,stroke-width:2px,color:#fff;

    A["User / SDK"]:::step --> B["Arch Trap"]:::step
    B --> C["Register Extraction"]:::step
    C --> D["Generated ABI Metadata"]:::step
    D --> E["Profile / Personality Gate"]:::step
    E --> F["Argument Marshalling"]:::step
    F --> G["Capability Validation"]:::step
    G --> H["Fault-safe Usercopy"]:::step
    H --> I["Kernel Handler"]:::step
    I --> J["Stable ABI Status"]:::step

    D -. "native_syscalls.json" .-> K["ABI Authority"]:::authority
    K -. "lock + CI" .-> D
```

---

## 🏷️ Device Profiles & Deep Use-Cases

Bharat-OS targets specific, profile-driven execution models. While functional safety certifiability (Automotive ADAS, Aerospace, Medical) is a long-term architectural destination, our current practical engineering focus is on unprivileged secure edge, network, and AI appliances:

* **Autonomous Driving & ADAS:** [ADAS Use-case](docs/vision/adas-autonomous-driving.md)
* **Industrial & Robotic Controllers:** [Industrial Use-case](docs/use-cases/industrial-control.md)
* **Aerospace Flight Computers:** [Aerospace Use-case](docs/use-cases/aerospace-systems.md)
* **Digital Cockpit & Infotainment:** [Digital Cockpit Use-case](docs/use-cases/digital-cockpit-infotainment.md)
* **Gateway ECUs:** [Gateway Use-case](docs/use-cases/gateway-ecus.md)
* **AI-Driven Resource Management:** [AI-Driven Scheduling](docs/research/ai-driven-resource-management.md)

### One Design on Every Display

The same logo, colours and icons cover devices from a sensor without a display to a desktop. **`[TARGET]`** This is the design, not a photo of running screens. [ADR-035](docs/adr/ADR-035-tiered-display-and-kernel-zero-bloat-policy.md) defines the four display tiers.

<p align="center">
  <img src="docs/assets/architecture/display-tiers.svg" alt="Four display tiers: a chip without a display, a small one-colour screen, a touch panel with battery and system status, and a desktop with a window" width="100%" />
</p>

---

## 🗂️ Repository Directory Map

Bharat-OS utilizes a structured, zone-based repository organization. All components reside in explicit functional zones:

```text
├── core/                    # Kernel and core runtime mechanisms
│   ├── arch/                # Architecture-specific trap, boot, and GPR memory helpers
│   ├── boot/                # Boot adapters (FDT, UEFI, Multiboot2, OpenSBI)
│   ├── hal/                 # Hardware Abstraction Layer (CPU, Timer, Interrupts)
│   ├── kernel/              # Minimal microkernel mechanisms (MM, Sched, Cap, Trap)
│   ├── lib/                 # Standalone core helper libraries (base string, status)
│   ├── drivers/             # Modular device driver registry and transitional drivers
│   ├── services/            # Unprivileged core platform services (network, storage)
│   ├── stacks/              # Reusable protocol stacks (CAN, network, UI, vehicle)
│   └── personalities/       # Target compatibility personalities (Native, Linux, Android)
├── interface/               # Unified contracts, SDK headers, and UAPI
│   ├── contracts/           # Single-source-of-truth metadata (native_syscalls.json)
│   ├── include/             # Stable public headers (rights, syscall numbers)
│   └── sdk/                 # SDK runtime bindings and interfaces
├── experience/              # User-space applications and demonstration workloads
│   └── user/                # Interactive shells, diagnostics, and SDK sample apps
├── quality/                 # Test suites, static configurations, and benchmarking
│   └── tests/               # Broad end-to-end, host-based, and unit tests
├── delivery/                # Target configurations and release packaging
│   ├── status/              # Components maturity manifest (components.yaml)
│   └── targets/             # QEMU configurations, maturity matrices, and presets
└── tools/                   # Build orchestrators, ABI checkers, and validators
```

---

## 🚀 Build & Run Quick Start

We provide fully standardized wrapper scripts for WSL/Linux, macOS, and Windows.

### Prerequisites (WSL/Linux/Ubuntu)
```bash
sudo apt update && sudo apt install -y \
  python3 cmake ninja-build clang lld llvm qemu-system-x86 qemu-system-misc
```

### Daily Build Recipes (WSL/Linux/macOS)
We provide the `nirmaan` Developer CLI for everyday tasks.

```bash
# Check environment dependencies and toolchains
./nirmaan doctor

# List available shortcut targets
./nirmaan targets

# Build and Run x86_64 in headless QEMU
./nirmaan build desktop-x86_64 --mode development
./nirmaan run desktop-x86_64

# Run a self-validating demo with qualification evidence
./nirmaan demo arm32_mmu_lite_headless

# Run the complete 5-architecture platform test matrix (x86_64, arm64, riscv64, arm32, riscv32)
python3 tools/run_qemu_matrix.py --headless --smoke --all-arch
```

### Reproducible Architectural Demos
You can run our verifiable test targets locally to inspect the runtime state:

1. **High Memory Desktop Demo (`x86_64_hmem_demo`)**
   ```bash
   ./nirmaan demo x86_64_hmem_demo
   ```
   *Expectation:* You will observe the kernel boot, discover topology, run early self-tests, jump to user space, and unpack the root payload. Note: The demo currently reaches userspace bootstrap safely, but `namesvc` initialization stops during early user lifecycle as unprivileged services are under active hardening.

2. **GUI Desktop Demo (`x86_64_desktop_gui`)**
   ```bash
   ./nirmaan demo x86_64_desktop_gui
   ```
   *Expectation:* Requires `pyyaml` and `jsonschema` (`pip install pyyaml jsonschema`). This target boots the QEMU visual frame buffer. While the GUI has been reported working locally during development, automated QA acceptance of observable GUI milestones is pending.

---

## 🤖 Autonomous AI Agent Framework

Bharat-OS employs an authoritative, multi-platform coding agent constitution centered on **`.agents/skills/` as the single canonical source of truth**:

- **Repository Constitution**: [AGENTS.md](AGENTS.md) (4 pillars: Architectural Constitution, Absolute Prohibitions, Skill Routing Table, Definition of Done).
- **Supported Agent Runtimes**: Google Antigravity, Google Jules, GitHub Copilot, Claude (Code & Dev), Cursor, and Gemini.
- **Subsystem Context Pack**: Agents run `python3 tools/agents/context_pack.py --area <area>` to retrieve 40-line targeted context instead of reading hundreds of source files.

### 15 Canonical Domain Skills
1. `bharat-os-task-router` (Task classification & context packing)
2. `bharat-os-kernel-architecture` (Mechanisms vs policy, boundaries)
3. `bharat-os-distributed-kernel` (Cross-core, monotonic deadlines, wire structs)
4. `bharat-os-memory-model` (MMU_FULL, MMU_LITE, MPU/PMP, pcache)
5. `bharat-os-capability-security` (Capability checks, anti-TOCTOU usercopy)
6. `bharat-os-service-runtime` (Production authority adapters, runtime markers)
7. `bharat-os-gui-experience` (Display tiers ADR-035, input stream ADR-034, GUI smoke)
8. `bharat-os-host-testing` (Fast CTest test suites, mock HAL)
9. `bharat-os-kernel-config` (`bharat_config.h.in` template authority)
10. `bharat-os-syscall-abi` (Syscall manifest, ABI lock verification)
11. `bharat-os-personality` (Linux & Android compatibility shims)
12. `bharat-os-validation` (5-target QEMU matrix, empirical evidence)
13. `bharat-os-runtime-truth` (`implementation_maturity.json` ground truth)
14. `bharat-os-architecture-docs` (ADR lifecycle, CONTRACTS.md sync)
15. `bharat-os-review` (Pre-merge PR audit checklist)

---

## 📱 Multi-Architecture & Device Profile Verification

Bharat-OS targets diverse device profiles across 5 hardware architectures (x86_64, ARM64, RISC-V 64, ARM32, RISC-V 32). Run qualification gates via `tools/agents/verify.py`:

```bash
# 1. Static Linters & Contract Checks
python3 tools/agents/verify.py --linters-only

# 2. Host Unit & Integration Tests (Fast Feedback)
python3 tools/agents/verify.py --host-tests

# 3. Canonical 5-Target Headless QEMU Smoke Matrix
python3 tools/agents/verify.py --matrix-only

# 4. Multi-Architecture GUI Smoke Matrix (Desktop & Mobile)
python3 tools/agents/verify.py --gui-smoke

# 5. Device Profile Qualification Gates
python3 tools/agents/verify.py --profile-smoke mobile      # ARM64 & RV64 Mobile Headless + Touch GUI
python3 tools/agents/verify.py --profile-smoke automotive  # ARM64 Automotive ECU Headless
python3 tools/agents/verify.py --profile-smoke drone       # ARM32 MPU & RV32 PMP RTOS / Edge
```

---

## 🛡️ Research & Verification References

- **Formal Verification Foundations:** See [Verification Scope](docs/architecture/verification-scope.md) and [ADR on ML Isolation](docs/adr/ADR-005-ml-stays-out-of-ring-0.md).
- **Exception Table Specification:** Read [Exception Table Contract](docs/architecture/exception-table-contract.md).
- **Project Structure Status:** Read [Project Structure Migration Status](docs/dev/project-structure-migration-status.md).

---

## 🤝 Contributing / License

To get started quickly, check out the authoritative architectural guides that explain how our folder structures and abstractions operate:
1. [**Folder Structure & Code Boundaries:**](docs/architecture/folder_structure.md) Where arch-specific code, HAL, common kernel, and userspace SDKs belong.
2. [**Repository Code Map:**](docs/architecture/repository-code-map.md) Connecting architecture documents directly to source code logic.
3. [**Hardware Abstraction Baseline:**](docs/architecture/hardware-abstraction-and-drivers-baseline.md) Learning how HAL and device abstractions map.

Ensure you adhere to architectural boundaries before contributing. For information on how to contribute to the project, please refer to our [Contributing Guide](CONTRIBUTING.md).

This project is licensed under the [MIT License](LICENSE). All brand and visual assets are licensed under [CC BY 4.0](delivery/assets/branding/brand-guide.md#asset-license).

<p align="center">
  <img src="delivery/assets/branding/mascots/anku-ready.svg" alt="Anku, the Bharat-OS elephant, waves with its trunk" width="140" />
</p>
