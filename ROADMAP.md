<p align="center">
  <img src="delivery/assets/branding/banner.png" alt="Bharat-OS: the B logo with a processor in it, the words Verified. Sovereign. Open., and Anku, the elephant mascot" width="100%" />
</p>

# Bharat-OS Convergence & Hardening Roadmap

**Repository Baseline**: Commit `3041933a` (October 14, 2026)  
**Constitutional Authority**: [AGENTS.md](AGENTS.md)  
**Machine-Readable Maturity**: [interface/contracts/implementation_maturity.json](interface/contracts/implementation_maturity.json)

---

## 1. Architectural Strategy & Ground Rules

Bharat-OS has progressed substantially beyond early scaffolding. ARM32 MPU/RV32 PMP, MMU-Lite hardening, HMEM, capability revocation, Linux compatibility shims, Android/Binder personality, devmgr, TLB shootdown protocols, and PMM per-core caches (`pmm_pcache`) now exist in the tree.

**Strategic Principle**:
> **Stop treating obsolete "missing feature" roadmaps as authoritative. Focus entirely on runtime proof, hardening, failure semantics, and removing architectural drift.**

Milestones require the **Three-Part Truth Standard** defined in [`bharat-os-runtime-truth`](.agents/skills/bharat-os-runtime-truth/SKILL.md):
1. **Source Truth**: Mechanism in correct layer (`core/kernel/`), policy in services (`core/services/`).
2. **Build Truth**: Fully wired into CMake and active target configurations.
3. **Execution Truth**: Production authority adapters installed, automated regression tests pass, and canonical QEMU runtime markers are observed.

---

## 2. Active Engineering Backlog

For the detailed Native/Linux/Android/Windows/POSIX syscall compatibility backlog, see the [multi-personality syscall delivery roadmap](docs/roadmap/PERSONALITY-SYSCALL-ROADMAP.md). It adds proposed work packages without changing the status of existing tasks.

### P0 Wave: Runtime Blockers & Architectural Invariants

| Ticket ID | Priority | Subsystem | Description & Acceptance Criteria | Status |
|---|---|---|---|---|
| **`BH-AGENT-P0-005`** | P0 | Tooling / Agents | Consolidate agent skills into canonical `.agents/skills/`, mirror to `.claude/skills` & `.github/skills`, streamline `AGENTS.md` into 4 pillars. | **DONE** |
| **`BH-TRUTH-P0-006`** | P0 | Tooling / Truth | Build `tools/agents/context_pack.py`, `context_map.yaml`, `verify.py`, and `check_agent_config.py`. | **DONE** |
| **`BH-EMBED-LINK-P0-001`** | P0 | Platform / BSP | **Unified Embedded Board Support & Linker Framework**: Declarative board manifests (`platform/boards/`), templated linker scripts, pre-execution MMIO collision avoidance, and automated qualification (`tools/board/validate.py`). Eliminates `0x40010000` STM32 MMIO clash and `0x80200000` RV32 OpenSBI clash. | **DONE** |
| **`BH-IPC-P0-002`** | P0 | Kernel IPC / Syscall ABI | **Authenticated IPC Receive Envelope & Provenance Attestation**: Kernel-authenticated 96-byte receive envelope (`bh_ipc_receive_envelope_v1_t`), dual-selector dispatch in Syscall 9 (`endpoint_receive`), kernel provenance capture (`sender_pid`, `sender_process_id`, `sender_cspace_id`, `sender_owner_core`), single capability role mapping (`reply_send_cap` vs `authority_cap`), fault-safe copyout rollback, and boot selftest (`ktest_ipc_envelope`). 100% qualified across all 5 QEMU architectures. | **DONE** |
| **`BH-SMP-P0-001`** | P0 | Tooling / SMP | **Honest SMP Gate**: SMP self-test and evidence report only observed CPUs; four-CPU targets build, boot and fail until all CPUs are online. | **DONE** |
| **`BH-SMP-P0-002`** | P0 | Arch / Boot | **Secondary CPU Startup**: ARM64 PSCI, then RISC-V 64 SBI HSM, then x86_64 INIT/SIPI. Each `*_desktop_smp_headless` target reports online mask `F`. Done on all three, with MMU and MMU-Lite, on RISC-V 32 with MMU-Lite and MPU, on ARM32 with MMU-Lite, and on two Cortex-R52 cores with an MPU. | **DONE** |
| **`BH-SMP-P0-003`** | P0 | IPI / Messaging | **One Working Cross-Core Transport**: working IPIs on each 64-bit architecture and a drained mk fabric, replacing the bootstrap rings and MM mailboxes. | QUEUED |
| **`BH-SMP-P0-004`** | P0 | TLB / Cap / Sched | **Cross-Core Protocols on Real CPUs**: TLB shootdown, capability revocation and thread migration over that transport, each with a four-CPU stress test. Kernel thread migration, TLB invalidation, and capability sharing and revocation work on ARM64, x86_64 and RISC-V for every memory model they support (`verify.py --smp-smoke`). A revoke also removes the memory and DMA mappings made through the capability. A program runs on every CPU and returns to its home CPU for system calls that use what its home owns. Its launcher can choose any CPU as its home. | **IN PROGRESS** |
| **`BH-DK-P0-001`** | P0 | Kernel / SMP | **Failure-Aware Distributed Operations**: every wait for another CPU has a limit, a CPU that stops answering is noticed, and moves, capability requests, TLB flushes and process clean-up are taken back or kept until they can be completed. Tested on the host and by stopping a CPU in QEMU, with MMU, MMU-Lite and MPU. A CPU that dies is not recovered, and nothing ran on real hardware. | **IN PROGRESS** |
| **`BH-EMBED-BOOT-P0-002`** | P0 | Arch / Boot | **Bare-Metal Thumb-2 & RV32 MCU Startup & Traps**: Implement native Cortex-M reset handler, vector table wiring, and RV32 M-mode trap dispatch. | QUEUED |
| **`BH-VM-P0-001`** | P0 | `vm_manager` | **Native VM Authority Adapter**: Implement `core/services/vm_manager/kernel_adapter.c`. Bind `vm_manager` to canonical kernel VM mechanisms (`aspace -> region -> vm_object`). It serves authenticated clients (`USER_INIT: VM_CLIENT_OK` in QEMU), which can lend it their own address space (`USER_INIT: OWN_SPACE_OK`). File mappings are missing. | **IN PROGRESS** |
| **`BH-RUNTIME-P0-002`** | P0 | Service Runtime | **Boot Lifecycle Gate**: Init -> namesvc -> processmgr -> vmmgr -> servicemgr E2E boot proof emitting all readiness markers. | QUEUED |
| **`BH-SCHED-P0-003`** | P0 | Scheduler / Time | **Monotonic Bounded Waits**: Replace iteration-counter loop `sched_wait_remote_cmd_ack(..., timeout_loops)` with monotonic HAL time (`bh_ktime_now()`). | QUEUED |
| **`BH-CAP-P0-004`** | P0 | Capabilities | **IPC Authorization Coverage**: Implement static/runtime coverage linter verifying every IPC dispatch operation enforces capability authority. | QUEUED |
| **`BH-PERF-P0-001`** | P0 | Performance / IPC | **Multikernel Concurrency & Latency Proof**: Measure local fast path vs shared-memory fast path vs cross-core control path costs under multi-core load. Eliminate synchronization bottlenecks and verify ADR-039 three-tier concurrency model. An idle system is measured in QEMU on five targets (`docs/architecture/kernel/smp-performance-baseline.md`). Revokes have a local fast path, and thread moves no longer wait for ticks. System calls that use nothing of the program's home, such as reading the clock, run where the program computes. Load is measured on four CPUs. An interrupt from another CPU no longer ends the turn of the running thread for nothing, so a message does not wait a whole time slice next to a program that computes. Each CPU has its own stock of small objects, so `kmalloc()` rarely waits for a lock. Revokes find copies on other CPUs without searching every table. Open: real hardware is not measured. | **IN PROGRESS** |

---

### P1 Wave: Concurrency Hardening & Profile Proof

| Ticket ID | Priority | Subsystem | Description & Acceptance Criteria | Status |
|---|---|---|---|---|
| **`BH-TLB-P1-001`** | P1 | TLB / MM | Decouple TLB shootdown from scheduler `g_active_core_count` to ensure strict layer boundary. | PLANNED |
| **`BH-PROC-P1-002`** | P1 | `process_manager` | Real ELF filesystem -> process -> VM -> scheduler E2E verification under QEMU. | PLANNED |
| **`BH-CAP-P1-003`** | P1 | Capabilities | Deep/wide revocation, generation rollover, retry, and replay saturation stress matrix. | PLANNED |
| **`BH-CAP-P1-010`** | P1 | Capabilities | **Capability Slots per Process**: a process starts with 20 slots in one page and gets 25 more whenever they are used up, up to 1,020 (220 on MPU-only builds). See `docs/architecture/kernel/capabilities/cspace.md`. The pages count towards the memory limit of the process (`BH-VM-P1-012`). | IN_PROGRESS |
| **`BH-VM-P1-011`** | P1 | Memory | **Shared Memory Between Programs**: two programs map the same memory, on any CPU, and wait for each other in it. Closing the capability ends the access and the waits, with MMU, MMU-Lite and MPU. Tested in every headless QEMU target. See `docs/architecture/memory/shared-memory.md`. Not done: use by Linux and Android programs. | IN_PROGRESS |
| **`BH-VM-P1-012`** | P1 | Memory | **Limits per Program**: a program pays for its image, stacks, shared memory, address spaces, page tables and capability tables, and stops at the limit that its creator set, with MMU, MMU-Lite and MPU. The endpoints and threads that it creates and the programs that it starts are limited too. See `docs/architecture/memory/memory-limits.md`. Not done: limits on DMA and HMEM buffers, and for a group of programs. | IN_PROGRESS |
| **`BH-VM-P1-013`** | P1 | Memory | **Demand Paging of Private Memory**: a program reserves memory and pays for a page when it is first touched, on any CPU (`USER_INIT: PRIVATE_MEMORY_OK` in QEMU). MMU-Lite allocates it all at once, and an MPU build uses a memory object instead. See `docs/architecture/memory/demand-paging.md`. Not done: file mappings, shared memory on demand, stacks on demand, writing pages to disk. | IN_PROGRESS |
| **`BH-SCHED-P1-014`** | P1 | Scheduler | **Several Threads per Program**: a program starts more threads on any CPU, they go on when its first thread leaves, and its launcher can read how it ended, with MMU, MMU-Lite and MPU (`USER_INIT: THREADS_OK` and `RT_PROGRAMS: THREADS` in QEMU). See `docs/architecture/kernel/tasks-threads/program-threads.md`. They wait for each other without computing, and have a pointer to data of their own. Not done: `_Thread_local` variables, waiting for a word that two programs share. | IN_PROGRESS |
| **`BH-LIBC-P1-016`** | P1 | Userspace | **C Library of Native Programs**: one library with strings, numbers, sorting, `malloc`, `printf` and `exit`, compared with glibc on the build machine and run by a program on every CPU (`USER_INIT: LIBC_OK` and `RT_PROGRAMS: LIBC` in QEMU). See `docs/architecture/c-library-model.md`, also for Linux and Android. Not done: files, time of day, `_Thread_local` variables, `math.h`. | IN_PROGRESS |
| **`BH-PERF-P1-015`** | P1 | Performance | **Close the Gap to Linux**: measured in the same emulator, see "Compared With Linux" in `docs/architecture/kernel/smp-performance-baseline.md`. Done: idle CPUs stop their timer (`docs/architecture/kernel/scheduler/idle-cpus.md`). Simple system calls take half the time on x86_64 and messages 13 to 28 percent less, because the kernel no longer saves vector registers on every entry and looks up capabilities once. Messages of a program away from home take about a tenth of the time, because each CPU keeps checked copies of endpoint capabilities, and a message with its answer needs 2 system calls instead of 8, because one call sends and waits. Between two programs on one CPU it now takes about as long as a pipe in Linux. Between two CPUs a message carries its capabilities along, so that the receiver need not ask for them, which saves a quarter of the time. Waking a thread on another CPU is cheaper too, which saves another third, so that a message between two CPUs also takes about as long as a pipe. Next: moving a thread, which takes twice as long as in Linux, then the Linux personality against Linux. | IN_PROGRESS |
| **`BH-PMM-P1-004`** | P1 | PMM | Per-core magazine (`pmm_pcache`) and remote-free queue saturation & failure testing under heavy multi-core load. | PLANNED |
| **`BH-NET-P1-005`** | P1 | `netmgr` | Replace remaining polling scaffolding with genuinely event-driven receive dispatch. | PLANNED |
| **`BH-LINUX-P1-006`** | P1 | Personalities | **Run Linux Programs**: an unmodified static program with the GNU C library starts, prints and ends on every CPU of x86_64, ARM64, ARM32 and RISC-V 64 (`x86_64_desktop_headless_linux`, `arm64_`, `riscv64_` and `arm32_edge_headless_linux` in QEMU), and runs several threads. See `docs/architecture/personalities/linux/running-linux-programs.md`. Next: files, signals, and the speed against Linux. Also planned: RISC-V 32, and a test suite of real programs for epoll, eventfd, timerfd, futex and pipes. | IN_PROGRESS |
| **`BH-ANDROID-P1-007`** | P1 | Personalities | Android personality & Binder IPC end-to-end verification. | PLANNED |
| **`BH-EDGE32-P1-008`** | P1 | Arch (32-bit) | ARM32 MPU and RISC-V 32 PMP fault isolation, privilege boundary, and negative test matrix. RISC-V 32 enforces protection with the PMP and a boot test proves it. ARM32 does the same on the Cortex-R52 (`arm32_rtos_mpu_headless`). Not run on real hardware. | **IN PROGRESS** |
| **`BH-GUI-P1-009`** | P1 | UI / Experience | ADR-035 display tier conformance (Tier 0 Headless to Tier 3 Composited Desktop) and input stream validation across Desktop, Mobile, and Automotive profiles. | PLANNED |

---

### P2 Wave: Scaffold Elimination & Cleanliness

| Ticket ID | Priority | Subsystem | Description & Acceptance Criteria | Status |
|---|---|---|---|---|
| **`BH-SVC-P2-001`** | P2 | `coremgr` | Replace dummy endpoint handle with runtime-created capability endpoint. | BACKLOG |
| **`BH-SVC-P2-002`** | P2 | `faultmgr` | Connect stub fault manager to supervisor and coremgr. | BACKLOG |
| **`BH-SVC-P2-003`** | P2 | `memmgr` | Implement fault queue and COW memory policy in userland after VM authority stabilizes. | BACKLOG |
| **`BH-LINT-P2-004`** | P2 | Lint / Quality | Establish baseline linter for mid-file includes, naming conventions, and stale TODO tracking. | BACKLOG |

### Industry Packs

One kernel, and one file for each product that says what its image has
([hardware-capability-packs.md](docs/architecture/hardware-capability-packs.md)).

| Ticket ID | Priority | Subsystem | Description & Acceptance Criteria | Status |
|---|---|---|---|---|
| **`BH-DOM-001`** | P1 | Tooling / Delivery | **Pack Resolver**: pack format, list of parts and `tools/pack_resolver/`. Wrong packs are refused with all reasons, unfinished parts block, the same inputs give the same file, security cannot be left out. Sample packs for six industries, one of them `RESOLVED`. | **DONE** |
| **`BH-PACK-P1-001`** | P1 | Tooling / Delivery | **A Pack Builds and Boots**: a target file names a pack; the industrial monitor (ARM64, MMU-Lite) boots with exactly the listed services, and excluded parts are proven absent from the kernel file. | **DONE** in QEMU: `arm64_industrial_monitor_headless`, 64 MiB of RAM, 21 parts absent, kernel in 1.7 MiB since `BH-PACK-P1-002` |
| **`BH-PACK-P1-002`** | P1 | Kernel | **Smaller Kernel**: tables sized for the CPUs and features of the target; a single-CPU RISC-V 32 or ARM32 kernel starts in 4 MiB of RAM or less. | **DONE** in QEMU for the CPUs: `riscv32_rtos_mpu_small_headless` passes the real-time boot test in 3.75 MiB; tables for features (trace, console, interrupts) still have one size |
| **`BH-PACK-P1-003`** | P1 | Tooling / Delivery | **Stricter Pack Builds**: wrong switch values and damaged build files are errors, dependencies are checked to the end, kinds of problems are separate, applications need acceptance tests, and the report has an inventory, the size of each part and the RAM of kernel, programs and stacks. | **DONE**, except DMA memory, which the kernel does not report yet |
| **`BH-DOM-002`** | P1 | Scheduler | **Guaranteed Execution Time**: a program gets its time in every period and cannot take more. | BACKLOG |
| **`BH-SAFE-001`** | P0 | Kernel / Safety | **Watchdog and Supervision**: silent programs are found and restarted a limited number of times, a failed critical program leads to the safe state, only the first program can use the watchdog, and builds without it do not have its code ([watchdog-and-supervision.md](docs/architecture/kernel/watchdog-and-supervision.md)). | **DONE** in QEMU for the static runtime: a watchdog device restarts a kernel that hangs (ARM64 MMU-Lite, RISC-V 32 MPU). No real hardware |
| **`BH-DOM-003`** to `005` | P1 | Services | **Sensor to Actuator**: sensor service, controller and actuator service with time limits and a latched safe state, supervised by `BH-SAFE-001` ([sensor-to-actuator.md](docs/architecture/services/sensor-to-actuator.md)). | **DONE** in QEMU for a simulated conveyor belt on ARM64 MMU-Lite. No real hardware, no other memory model, no certification. |

### Software Supply-Chain & SBOM Roadmap

`FB-007` establishes a standalone, read-only repository-level third-party license and dependency inventory (`tools/verify/license_inventory.py`) as the first step toward full software supply-chain management. A repository-level inventory does not yet represent the exact set of components compiled into a specific OS image, nor does it establish legal license compliance.

| Ticket ID | Priority | Subsystem | Description & Acceptance Criteria | Status |
|---|---|---|---|---|
| **`FB-007`** | P2 | Tooling / Verify | **Basic Dependency and License Inventory**: Standalone, offline, read-only scanner (`tools/verify/license_inventory.py`) that dynamically discovers third-party components, collects license files and SHA-256 digests, extracts local vs. upstream metadata, and emits deterministic `text`/`json`/`markdown` reports without legal compliance claims. | **IN PROGRESS** |
| **`FB-007A`** | P2 | Tooling / Verify | **SPDX or CycloneDX SBOM Generation**: Emit standard machine-readable SPDX / CycloneDX SBOM documents from verified dependency metadata. | **DONE** for repository-level SPDX 2.3 JSON (`tools/verify/generate_sbom.py`) with automated tests, schema validation, and documentation ([review](docs/reviews/fb-007a-sbom-generator-review-2026-12-29.md)). CycloneDX and per-image SBOM remain future work (`FB-007E`). |
| **`FB-007B`** | P2 | Tooling / Verify | **Dependency Source Checksum Verification**: Verify vendored archive and source tree checksums against recorded upstream digests (replacing placeholder hashes). | **DONE** for repository-level offline archive checksum and vendored-tree comparison (`tools/verify/source_provenance.py`), with verified LVGL 9.5.0 and TF-PSA-Crypto 1.2.0 metadata, offline fixture tests, and review ([review](docs/reviews/fb-007c-vendor-provenance-review-2026-12-29.md)). Offline verification still cannot prove upstream publication or revision authenticity (`UPSTREAM_REVISION_NOT_VERIFIED`). |
| **`FB-007C`** | P2 | Tooling / Verify | **Third-Party Patch Provenance Tracking**: Structured tracking of local patches applied on top of vendored upstream releases. | **DONE** for structured local patch records in `SOURCE.json`, optional patch-file SHA-256 verification, modified/added/missing/excluded file reporting, and vendored-tree comparison ([review](docs/reviews/fb-007c-vendor-provenance-review-2026-12-29.md)). Existing embedded patches have no standalone patch files. |
| **`FB-007D`** | P2 | Tooling / Verify | **Offline Dependency Vulnerability Report Ingestion**: Ingest offline vulnerability advisories/feeds against discovered component versions and revisions. | **DONE** for deterministic offline OSV JSON assessment (`tools/verify/vulnerability_report.py`) with verified identity/SemVer/event matching, review statuses, synthetic-fixture tests, and genuine OSV evidence ([review](docs/reviews/FB-007D-VULNERABILITY-ASSESSMENT.md)). `ECOSYSTEM` ordering and `GIT` ancestry remain review-only without authoritative offline proof; no automatic remediation. |
| **`FB-007E`** | P1 (pre-release) | Tooling / Delivery | **Build-Profile-Specific SBOM**: Generate per-profile SBOMs reflecting only the components actually compiled into each modular OS image. | **IMPLEMENTED (tooling; real product verification BLOCKED)**: deterministic offline product-specific SPDX 2.3 SBOM and evidence report (`tools/verify/generate_product_sbom.py`) with evidence-based inclusion classifications, artifact/component mapping, consistency checks, FB-007D integration and focused TF-PSA-Crypto 1.2.0 report, 23 synthetic tests covering all 18 required cases, and contrasting x86_64 GUI / ARM32 MPU-only headless synthetic profiles ([review](docs/reviews/FB-007E-PRODUCT-SBOM.md), [guide](docs/guides/product-sbom.md)). Real product verification is BLOCKED: no cmake/ninja/clang/lld/QEMU toolchains or genuine product build outputs; synthetic fixtures are clearly labelled and are not genuine inclusion evidence. No mandatory release gate added; builder/resolver automatic third-party attribution needs a separate integration PR. |
| **`FB-007F`** | P1 (pre-distribution) | Tooling / Delivery | **Release License and Attribution Package Generation**: Assemble release-matched license texts, attribution notices, artifact checksums, provenance reports, and test evidence for every release artifact. | **IMPLEMENTED (tooling; real product verification BLOCKED)**: deterministic offline release evidence bundle and standalone verifier (`tools/verify/generate_release_bundle.py`, `tools/verify/verify_release_bundle.py`) with required bundle layout, SHA-256 sums, manifest consistency, qualification gates, strict mode, deterministic ZIP, TF-PSA-Crypto 1.2.0 advisory preservation, 30 synthetic tests and review ([review](docs/reviews/FB-007F-RELEASE-EVIDENCE.md), [guide](docs/guides/release-evidence.md)). Real product verification is BLOCKED: no cmake/ninja/clang/lld/QEMU toolchains or genuine product build outputs; synthetic fixtures are clearly labelled and are not genuine release evidence. |
| **`FB-007G`** | P1 (pre-release) | Tooling / Delivery | **Real Product SBOM and Release Evidence Qualification**: Run the product SBOM and release bundle verifier against genuine x86_64 GUI and RV32 MPU headless builds, verify SHA/provenance, exclusion proofs and advisory tracking, and add only bounded automation where existing interfaces suffice. | **IMPLEMENTED (real target qualification; full strict release evidence still PARTIAL/BLOCKED)**: target-bound product manifests (`tools/product/manifest.py`), bounded qualification runner (`tools/verify/qualify_product_evidence.py`), real x86_64 and RV32 builds/bundles with verifier integrity PASS, RV32 QEMU smoke PASS, x86 GUI QEMU BLOCKED by environment, exclusion proofs for LVGL/TF-PSA-Crypto and TF-PSA-Crypto 1.2.0 advisory preserved without suppression ([review](docs/reviews/FB-007G-REAL-PRODUCT-EVIDENCE.md), [guide](docs/guides/product-qualification.md)). Strict release gates remain honestly PARTIAL/BLOCKED; no signing, publishing or real hardware testing. |

#### Why Build-Profile-Specific SBOM Matters (`FB-007E`)

Because Bharat-OS is modular, different target configurations compile in different software components:

| OS Configuration | Inventory Should Eventually Reflect |
|---|---|
| **Desktop** | GUI libraries, networking, filesystem, and enabled services |
| **Tiny embedded** | Minimal runtime and selected drivers |
| **Automotive ECU** | Selected real-time services and communications components |
| **Medical device** | Enabled device services and security libraries |
| **Industrial IoT** | Protocol stacks and hardware-specific libraries |

Eventually, every Bharat-OS release artifact should ship with a matching Software Bill of Materials (SBOM), artifact checksum, dependency provenance report, and executable test evidence.

---

## 3. Multi-Industry Platform Development Roadmap

Beyond the active P0/P1/P2 convergence backlog above, the long-term **One Kernel, Many Products** platform programme — covering reusable kernel mechanisms, core services, drivers, reference hardware boards, Nirmaan product delivery, and 11 industry verticals — lives under [`docs/roadmap/`](docs/roadmap/MASTER-PLATFORM-ROADMAP.md):

- **Master Platform Programme**: [`docs/roadmap/MASTER-PLATFORM-ROADMAP.md`](docs/roadmap/MASTER-PLATFORM-ROADMAP.md) (Target Architecture, 10 configuration dimensions, L0–L6 qualification ladder, M1–M12 workstreams, parallel agent ownership)
- **Core Platform Roadmaps**:
  - [`docs/roadmap/CORE-KERNEL-ROADMAP.md`](docs/roadmap/CORE-KERNEL-ROADMAP.md) (`BH-KRN-001`..`015`, mixed-criticality scheduler)
  - [`docs/roadmap/CORE-SERVICES-ROADMAP.md`](docs/roadmap/CORE-SERVICES-ROADMAP.md) (20 reusable userland services)
  - [`docs/roadmap/DRIVER-ROADMAP.md`](docs/roadmap/DRIVER-ROADMAP.md) (16 reusable driver families)
  - [`docs/roadmap/HARDWARE-BOARD-ROADMAP.md`](docs/roadmap/HARDWARE-BOARD-ROADMAP.md) (`BH-BSP-001`..`010`, reference board candidates)
  - [`docs/roadmap/PRODUCT-DELIVERY-ROADMAP.md`](docs/roadmap/PRODUCT-DELIVERY-ROADMAP.md) (`BH-DEL-001`..`016`, 8-stage Nirmaan pipeline; `BH-DEL-001` board/pack CLI, `BH-DEL-002` `nirmaan product {plan,build,verify}`, and `BH-DEL-003A` dry-run RAW/SD-card image layout planner implemented)
- **Industry Verticals** (`docs/roadmap/industries/`): [Desktop & Mobile](docs/roadmap/industries/desktop-mobile.md) · [Android](docs/roadmap/industries/android.md) · [Industrial](docs/roadmap/industries/industrial.md) · [Automotive](docs/roadmap/industries/automotive.md) · [Drone](docs/roadmap/industries/drone.md) · [Robotics](docs/roadmap/industries/robotics.md) · [AI Compute](docs/roadmap/industries/ai-compute.md) · [Cloud Hypervisor](docs/roadmap/industries/cloud-hypervisor.md) · [Networking](docs/roadmap/industries/networking.md) · [Telecom & RAN](docs/roadmap/industries/telecom-ran.md) · [Smart TV & Additional Sectors](docs/roadmap/industries/multimedia-tv.md)

---

## 4. Mandatory Qualification Matrix

Every ticket moving from PLANNED to DONE must pass:
```bash
# 1. Agent configuration and layer reference linters
python3 tools/agents/verify.py --changed-files <files>

# 2. Syscall ABI lock check (if ABI touched)
python3 tools/abi/syscall_abi.py --check

# 3. Canonical 5-Target QEMU Smoke Matrix Gate
python3 tools/run_qemu_matrix.py --headless --smoke --all-arch
```
