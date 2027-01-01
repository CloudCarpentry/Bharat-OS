---
title: Runtime implementation maturity contract
status: Draft
owner: Team
last_updated: '2024-01-01'
tags:
- doc
see_also:
- none
---
# Runtime implementation maturity contract

`interface/contracts/implementation_maturity.json` is the build authority for whether linked
runtime areas are `REAL`, `PARTIAL`, `TEST_ONLY`, `STUB`, or `UNSUPPORTED`. The classification is
about implementation truth, not planned architecture. Source paths and short evidence make each
registration reviewable. The JSON schema defines the registration format.

Before configuring or linking, `tools/build.py` runs `tools/check_implementation_maturity.py`.
Targets declare their maturity policy profile explicitly; legacy targets fall back to the preset name.
`RELEASE` and `HARDENED` profiles reject every `STUB` and `TEST_ONLY` declaration. Other profiles
also reject those declarations unless their target YAML explicitly lists the maturity under
`implementation_maturity.allow`. Production ignores allowances. `PARTIAL` and `UNSUPPORTED` are
reported truthfully but are not prohibited by this initial policy.

The gate is fail-closed: malformed manifests, unknown maturity values, duplicate IDs, and missing
declared source paths are errors. It deliberately does not scan arbitrary `return 0` statements;
the manifest is authoritative and source auditing is supporting evidence only.

## Initial synthetic-success audit

The following synthetic-success implementations were found during PROD-P0-FAST-001:

| Area | Discovered behavior | Resolution |
|---|---|---|
| Process-manager default authority | Fabricated process ID `4200`, VM-space ID `9900`, main-thread ID `1100`, and returned success from create/start/terminate/reap operations without a kernel operation. | Classified `STUB`; all default authority operations now return `BHARAT_IPC_STATUS_ERR_UNSUPPORTED` without publishing fabricated output. |
| VM-manager default authority | Fabricated space ID `9911`, fabricated a mapped 4 KiB query result, and returned success from create/destroy/map/unmap/protect without a VM operation. | Classified `STUB`; all default authority operations now return `BHARAT_IPC_STATUS_ERR_UNSUPPORTED` without publishing fabricated output. |
| Filesystem layout helpers | Desktop, tiny-IoT, Android, and Linux layout initialization currently returns success without creating the documented mounts. | Classified as part of the `PARTIAL` filesystem service; unchanged because callers may currently use these helpers as optional layout templates. |
| Filesystem service request path | The request handler constructs a synthetic read and `main` exits instead of serving requests; the default device ID falls back to synthetic ID `42`. | Classified `PARTIAL`; unchanged because implementing the service/backend is out of scope. |
| devmgr service | Initialization and event loop do no device-management work, then `main` returns success. | Classified `STUB`; unchanged because changing process exit semantics requires service-runtime integration. |

Compatibility/personality placeholders are registered in the manifest. No compatibility service was
implemented by this change.

The `x86_64_desktop_gui` and `x86_64_desktop_headless` targets are explicitly
`DEVELOPMENT` targets and allow registered `STUB` implementations so that x86
integration can be exercised in QEMU consistently with the Arm64 and RISC-V64
development targets. This allowance does not change implementation truth and
cannot satisfy a `RELEASE` or `HARDENED` gate; those profiles remain fail-closed
until the registered authority and service implementations are replaced and
reclassified with evidence.

## Current registry evidence

Generated from the registry; historical audit above describes its original findings.

<!-- START MATURITY TABLE -->

| Registered area | Maturity | Source paths | Evidence |
|---|---|---|---|
| cap.cross_core_revocation | PARTIAL | `core/kernel/src/cap/cap_remote.c`, `core/kernel/src/cap/cap_revoke.c`, `core/kernel/src/cap/cap_access.c` | On every architecture memory and endpoint capabilities are shared with other CPUs, and a revoke reaches every copy, including copies passed on (SMP_CAP_MASK in the *_smp_headless targets; host_test_capability_ownership covers late answers, overlapping revokes and pinned copies). A CPU that stops during a share, a fetch or a revoke was tested in QEMU (*_smp_fault_headless): copies on the other CPUs stop working, and late copies are taken back. A revoke also removes memory, HMEM CPU and DMA buffer mappings made through the capability: the boot check covers kernel mappings on four CPUs, and quality/tests/security/test_cap_revocation_mapping_audit.py covers the rest with fake hardware. No test revokes a mapping that a user process is using, and no real IOMMU was involved. |
| devmgr.service | PARTIAL | `core/services/devmgr/main.c`, `core/services/devmgr/devmgr_core.c`, `core/services/devmgr/devmgr_core.h` | Authenticates requests via kernel-delivered bh_ipc_receive_envelope_v1_t and bharat_cap_validate, tracks generation-tagged device inventory, enforces lifecycle/power/fault state transitions, and fails closed when no driver or power backend is installed (devmgr_msg, host_test_devmgr over core/lib/ipc). Production hardware driver backends and QEMU runtime boot qualification are not yet wired. |
| filesystem.service | PARTIAL | `core/services/system/filesystem` | In-memory VFS mechanisms exist, but the service request loop and persistent backend integration are incomplete. |
| mm.demand_paging | PARTIAL | `core/kernel/src/mm/vm/demand_region.c`, `core/kernel/src/mm/vm/fault/fault.c`, `core/lib/vm/include/bharat/vm/memory.h` | A program on any CPU gets private pages when it or the kernel first touches them, and is ended at its memory limit (USER_INIT: PRIVATE_MEMORY_OK, RT_PROGRAMS: PRIVATE_MEMORY). MMU-Lite allocates all pages at once, and an MPU build uses a memory object. No file mappings, no paging to disk. QEMU only. |
| mm.memory_limits | PARTIAL | `core/kernel/include/mm/mem_account.h`, `core/kernel/src/mm/mem_account.c`, `core/kernel/src/mm/prot_domain.c` | A program is refused memory and page tables at the limit that its creator set, and leaves no charge behind (USER_INIT: MEMORY_LIMIT_OK, RT_PROGRAMS: MEMORY_LIMIT), with MMU, MMU-Lite and MPU. The same check covers endpoints and started programs, and the check for threads covers the limit for threads. DMA and HMEM buffers are not limited. QEMU only. |
| mm.mpu_protection | PARTIAL | `core/hal/common/hal_pt_mpu.c`, `core/arch/riscv/riscv32`, `core/arch/arm/arm32/mpu/hal_mpu_pmsav8r.c` | RISC-V 32 enforces user access with the PMP and the Cortex-R52 with its MPU; the boot test mpu_enforcement proves refusal, and several programs run apart from each other. QEMU only. |
| mm.shared_memory | PARTIAL | `core/kernel/src/mm/vm/memory_object.c`, `core/lib/vm/include/bharat/vm/memory.h` | Two programs map the same memory on the same or on different CPUs, wait for a word in it by their capabilities, and the access and the waits end when the capability is closed (USER_INIT: SHARED_MEMORY_OK, RT_PROGRAMS: SHARED_MEMORY), with MMU, MMU-Lite and MPU. QEMU only. |
| mm.tlb_shootdown | PARTIAL | `core/kernel/src/mm/tlb/tlb_shootdown.c` | ARM64 invalidates on every CPU with the hardware broadcast, RISC-V with the firmware's remote fence, x86_64 with an interrupt that every CPU answers. The four-CPU boot check behind SMP_TLB_MASK covers kernel mappings, not user ones. x86_64 returns an error if a CPU does not answer within 2 seconds, and succeeds only after that CPU has flushed (host_test_x86_tlb_request, x86_64_desktop_smp_fault_headless). The older message path is unused: it passes host tests with a mock transport, but production links the weak transport_for_core returning NULL, so remote targets return K_ERR_UNSUPPORTED. |
| personality.android_compat | PARTIAL | `core/personalities/compat/android` | A guarded compatibility subset exists; Binder and syscall coverage remain incomplete. |
| personality.linux_compat | PARTIAL | `core/personalities/compat/linux` | An unmodified static program with the GNU C library starts, prints and ends on the four supported Linux architectures (x86_64_desktop_headless_linux, the same for arm64 and riscv64, and arm32_edge_headless_linux, in QEMU). It also runs several threads. fork supports eager copies and copy-on-write on enabled full-MMU targets, and wait4 reports how a child ended (linux_hello/programs.c, host_test_linux_family). execve starts images that the launcher offered, also joined by pipes and from a program with several threads (linux_hello/exec.c, host_test_linux_exec, host_test_process_replace). Signals reach a thread that computes, waits or runs in the kernel on any CPU, and handlers, masks, own stacks, faults, SIGCHLD, SIGPIPE, SIGTERM and SIGKILL work (linux_hello/signals.c, host_test_linux_signals). Programs are stopped and continued, also in groups (linux_hello/groups.c, host_test_linux_family). No terminal controls them. General filesystem access and shared libraries remain unsupported. Its threads sleep while they wait for pipes, eventfd, timerfd, poll and epoll (linux_hello/files.c). RISC-V 64 Linux builds now require an explicit scalar rv64gc/lp64d cross-toolchain and reject RVV ISA attributes and instructions in the final ELF; complete RVV userspace switching remains unsupported. |
| personality.windows_compat | PARTIAL | `core/personalities/abi/windows`, `core/personalities/compat/windows` | NT ABI/NTSTATUS layer, capability-backed HANDLE table with retained post-exit lifetimes, NtCreateThreadEx/NtTerminateThread/NtTerminateProcess, TEB/PEB initialization, NT events, NtWaitForSingleObject, and WaitOnAddress alert primitives pass host tests (host_test_windows_personality). PE32/PE32+ image loading (prepare_start fails closed with K_ERR_UNSUPPORTED) and userspace Win32 runtime remain unimplemented. |
| process_manager.authority_backend | PARTIAL | `core/services/process_manager/process_manager.c`, `core/services/process_manager/kernel_adapter.c` | kernel_adapter.c starts, stops and reaps programs through capabilities, on any online CPU that the request allows. In QEMU it starts vm_manager. The other services of the init manifest are not started by the qualification targets. |
| safety.watchdog | PARTIAL | `core/kernel/src/device/watchdog.c`, `core/drivers/watchdog`, `core/lib/supervision` | QEMU only. A PCI watchdog device restarts a kernel that hangs with interrupts off, and the next start reports the reason (arm64_rtos_mmu_lite_watchdog_headless, riscv32_rtos_mpu_watchdog_headless). The virtual watchdog is a kernel timer for simulation and cannot do that (x86_64_rtos_mmu_lite_watchdog_headless). Supervision of programs works in the static runtime only. |
| sched.per_core | PARTIAL | `core/kernel/src/sched` | Local scheduling runs on the boot CPU on all five canonical targets. The scheduler tick runs on every CPU of every architecture, and preempts user threads. Threads can be placed on another CPU, and exit or are terminated there safely (SMP_EXIT_MASK in the *_smp_headless targets). Kernel code is not preemptible. Kernel threads move between CPUs (SMP_MOVE_MASK); host_test_sched_migration covers refused moves, slow targets, termination during a move and load balancing with the kernel sources. A user thread computes on any CPU and returns to its home CPU for system calls. A CPU that stops answering is noticed after 5 seconds: moves that were not committed are taken back, and clean-up that needs it is repeated (host_test_sched_migration, *_smp_fault_headless). A CPU that dies is not recovered. QEMU only. |
| sched.program_threads | PARTIAL | `core/kernel/src/process/user_thread.c`, `core/kernel/src/sched/sched_thread.c`, `core/lib/include/thread_user.h` | A program starts more threads in user mode, on any CPU. They go on when the first one leaves, all of them end with the program, and its launcher reads why it ended and with which status (USER_INIT: THREADS_OK, RT_PROGRAMS: THREADS), with MMU, MMU-Lite and MPU. They can wait for a word or for the end of a thread, and each has a pointer to its own data. No _Thread_local variables in native programs. Linux programs start threads with clone on x86_64, ARM64, ARM32 and RISC-V 64 (the *_headless_linux targets, host_test_linux_threads). QEMU only. |
| services.sensor_to_actuator | PARTIAL | `core/services/sensor_hub`, `core/services/device/actuator_mgr`, `experience/apps/machine_controller` | QEMU only, with a simulated conveyor belt on ARM64 MMU-Lite. The drive goes off when the sensor stops or lies and when the sensor hub, the controller or the actuator manager ends, and stays off until it is released (arm64_rtos_mmu_lite_conveyor_headless, arm64_edge_smp_conveyor_headless, arm64_industrial_conveyor_headless). The first two require time budgets and run it under overload, the second one beside services on four CPUs. No real sensor or drive, no MPU, no guaranteed CPU time. |
| smp.ipi | PARTIAL | `core/arch/arm/arm64/hal_irq.c`, `core/arch/x86/x86_64/smp.c`, `core/arch/riscv/common/hart_smp.c`, `core/kernel/src/sched/sched_core.c` | ARM64 (GICv2 and GICv3), ARM32 (GICv2), x86_64 (local APIC), RISC-V 32 and 64, and the Cortex-R52 (GICv3) deliver interrupts between CPUs in both directions (SMP_IPI_MASK in the *_smp_headless targets). QEMU only. |
| smp.secondary_boot.arm32 | PARTIAL | `core/arch/arm/arm32/boot_psci.c`, `core/arch/arm/arm32/cpu_start.S`, `core/arch/arm/arm32/hal_irq.c`, `core/arch/arm/arm32/mpu/boot_mailbox.c` | QEMU only: arm32_mmu_lite_smp_headless boots four CPUs through PSCI and passes the scheduling, interrupt, exit, move, TLB and capability checks. Needs a GICv2 and one CPU cluster. arm32_rtos_mpu_smp_headless starts the second Cortex-R52 core through a mailbox and passes every per-core check on 2 of 2 CPUs; the real AN536 board cannot run two cores, because its shared memory has no exclusive access. |
| smp.secondary_boot.arm64 | PARTIAL | `core/arch/arm/arm64/boot_psci.c`, `core/arch/arm/arm64/boot/boot.S` | arm64_desktop_smp_headless passes with 4 of 4 CPUs online (mask F). Each secondary CPU then runs its own scheduler and tick; SMP_SCHED_MASK shows a kernel thread ran on every CPU. |
| smp.secondary_boot.riscv32 | PARTIAL | `core/arch/riscv/common/hart_smp.c`, `core/arch/riscv/common/hart_entry.S`, `core/arch/riscv/boot/mmode_firmware.h` | riscv32_mmu_lite_smp_headless and riscv32_rtos_mpu_smp_headless pass every per-core check on 4 of 4 CPUs in QEMU. The MPU build runs in machine mode and starts harts itself. Not run on real hardware. |
| smp.secondary_boot.riscv64 | PARTIAL | `core/arch/riscv/common/hart_smp.c`, `core/arch/riscv/common/hart_entry.S` | riscv64_desktop_smp_headless (MMU) and riscv64_rtos_mmu_lite_smp_headless pass every per-core check on 4 of 4 CPUs in QEMU, whichever hart the firmware boots. Not run on real hardware. |
| smp.secondary_boot.x86_64 | PARTIAL | `core/arch/x86/x86_64/smp.c`, `core/arch/x86/x86_64/ap_trampoline.S` | x86_64_desktop_smp_headless (MMU) and x86_64_rtos_mmu_lite_smp_headless pass every per-core check on 4 of 4 CPUs in QEMU. CPUs come from the ACPI 1.0 table and need an APIC ID below 256. Not run on real hardware. |
| urpc.bootstrap_channel | PARTIAL | `core/kernel/src/urpc/urpc_bootstrap.c`, `core/kernel/src/urpc/urpc_channel.c` | Send writes tx_ring and receive reads rx_ring, which nothing fills, so no message arrives. No production code binds a channel. Capabilities and IOMMU invalidation no longer use it; the VM monitor still does. |
| urpc.mk_fabric | PARTIAL | `core/kernel/src/ipc/fabric/mk_fabric.c` | Rings, lanes and dispatch pass host tests. On every architecture each CPU drains it at reschedule and on its tick, with an interrupt as the doorbell. Capability requests are the only production traffic. Error replies complete a fabric transaction as if it had succeeded, so callers must carry the status in the payload. |
| userspace.c_library | PARTIAL | `core/lib/bharatlibc`, `core/lib/include/libc_check.h` | Native programs use one C library: strings, numbers, sorting, malloc, printf and exit, compared with glibc in host tests and run by a program with several threads on every CPU (USER_INIT: LIBC_OK, RT_PROGRAMS: LIBC), with MMU, MMU-Lite and MPU. No files, time of day, math.h or _Thread_local variables, and one errno for the program. QEMU only. |
| vm_manager.authority_backend | PARTIAL | `core/services/vm_manager/vm_manager.c`, `core/services/vm_manager/kernel_adapter.c` | The service serves authenticated clients: they create, map, protect, query and end kernel address spaces, and pass the memory as a capability. USER_INIT: VM_CLIENT_OK in the desktop QEMU targets shows it, with one CPU and with four. A program can also lend the service its own address space, and uses the memory that is mapped into it: USER_INIT: OWN_SPACE_OK. USER_INIT: LENT_SPACE_ENDED_OK shows that nothing is left when programs exit, crash or are ended meanwhile. |

<!-- END MATURITY TABLE -->
