---
name: bharat-os-smp-bringup
description: Apply when working on secondary CPU startup (PSCI, SBI HSM, INIT/SIPI), AP trampolines, per-CPU initialization, the online CPU mask, inter-processor interrupts, or when a four-CPU boot fails.
---

# Bharat-OS SMP Bring-Up Skill

This skill covers getting a second CPU running and interruptible. Protocols between running CPUs belong to `bharat-os-distributed-kernel`.

## Check the current state first

Read the `smp.*` and `urpc.*` entries in `interface/contracts/implementation_maturity.json`, then boot several CPUs:

```bash
./nirmaan build --target-yaml delivery/targets/qemu/<target>_smp_headless.yaml --smoke   # one pair
python3 tools/agents/verify.py --smp-smoke                                               # every pair
```

| Architecture | MMU | MMU-Lite | MPU |
|---|---|---|---|
| x86_64 | `x86_64_desktop` | `x86_64_rtos_mmu_lite` | no hardware |
| ARM64 | `arm64_desktop` | `arm64_rtos_mmu_lite` | no hardware |
| RISC-V 64 | `riscv64_desktop` | `riscv64_rtos_mmu_lite` | not built |
| RISC-V 32 | not built | `riscv32_mmu_lite` | `riscv32_rtos_mpu` |
| ARM32 | not built | `arm32_mmu_lite` | `arm32_rtos_mpu` (two Cortex-R52 cores, emulation only) |

Nine masks in the guest log count (an MPU build has no `SMP_TLB_MASK`). `SMP_ONLINE_MASK`: the CPU started. `SMP_SCHED_MASK`: a thread ran there, slept on that CPU's tick and woke, and the CPU has registered its fast memory copy (`arch_cpu_caps_init_ap()`). `SMP_IPI_MASK`: the CPU handled a cross-core interrupt. `SMP_TIMER_MASK`: the timer of the CPU came for a near, a far and a past time, not before it, and not for an endless one. `SMP_EXIT_MASK`: threads this CPU created exited or were terminated, here and on the next CPU, and their slots were freed. `SMP_MOVE_MASK`: threads this CPU created moved through every CPU, and others were terminated during a move. `SMP_TLB_MASK`: this CPU never read a kernel page that another CPU had replaced. `SMP_CAP_MASK`: capabilities were shared with this CPU and passed on, and none outlived a revoke on another CPU. `SMP_USER_MASK`: this CPU was interrupted while it ran a program. With `RT_POOL_STRICT` also `SMP_RT_MEMORY_MASK`: on this CPU a real-time thread got the reserved blocks and was refused more. `PROGRAM_ON_ANOTHER_CPU` and `RT_PROGRAMS: AT_HOME_ON_ALL_CPUS`: programs whose system calls and IPC run on other CPUs work. `USER_INIT: SHARED_MEMORY_OK` and `RT_PROGRAMS: SHARED_MEMORY`: two programs, on each CPU in turn, used the same memory, and the access ended with the capability. `USER_INIT: MEMORY_LIMIT_OK` and `RT_PROGRAMS: MEMORY_LIMIT`: a program on each CPU in turn was stopped at its limits for memory, endpoints and programs, and left nothing behind. `USER_INIT: PRIVATE_MEMORY_OK` and `RT_PROGRAMS: PRIVATE_MEMORY`: a program on each CPU in turn used memory that it only reserved, with pages that its home supplied on the first touch. `USER_INIT: THREADS_OK` and `RT_PROGRAMS: THREADS`: a program with its home on each CPU in turn ran several threads on different CPUs, and all of them ended with it. Each CPU sets only its own bit. It sets the online bit by publishing `BH_CPU_BOOT_ONLINE` from `bh_secondary_cpu_entry()`. `online_cpu_count` in the evidence JSON is read from `SMP_ONLINE_MASK`; `requested_cpu_count` is only what QEMU was given.

`*_smp_fault_headless` targets (x86_64 and RISC-V 64 MMU, ARM64 MMU-Lite, RISC-V 32 MPU) stop the last CPU after these checks. `SMP_STOP: OTHERS_CONTINUE`: the other CPUs kept working and reported nothing as done that the stopped CPU had not confirmed. `SMP_STOP: RECOVERED`: everything was completed or taken back after it continued. `SMP_STOP: FAILED_AT_LINE n` names the line in `sched_fault_check.c`. `SCHED: CPU n does not answer` in any other target is an error to investigate.

## Where the code is

| Step | Location |
|---|---|
| Launch, wait, masks, common C entry | `core/boot/discovery/smp_boot.c` |
| CPU count used for the launch | `hal_cpu_topology_query()` in `core/hal/common/discovery.c`, filled from firmware tables |
| ARM64: PSCI `CPU_ON` | `core/arch/arm/arm64/boot_psci.c`, trampoline in `boot/boot.S` |
| ARM32: PSCI `CPU_ON`, GICv2 | `core/arch/arm/arm32/boot_psci.c`, `cpu_start.S`, `hal_irq.c` |
| Cortex-R52: mailbox without firmware, GICv3 | `core/arch/arm/arm32/mpu/boot_mailbox.c`, `boot/boot.S`, `hal_irq_gicv3.c` |
| RISC-V 32 and 64: SBI HSM `hart_start`, or the kernel's own mailbox in the machine-mode MPU build | `core/arch/riscv/common/hart_smp.c`, `hart_entry.S` |
| x86_64: ACPI tables, INIT/SIPI, IPIs, TLB flush | `core/arch/x86/x86_64/smp.c`, `tlb_request.c`, `ap_trampoline.S` |
| Scheduler and interrupt masks | `core/kernel/src/sched/sched_smp_check.c` |
| Noticing a CPU that does not answer | `core/kernel/src/sched/sched_cpu_watch.c` |
| Stopping a CPU on purpose (`BHARAT_SMP_FAULT_TEST`) | `core/kernel/src/sched/sched_fault_check.c` |
| IPIs | `hal_ipi_send()` and `hal_send_ipi_payload()` in each architecture |

## Order of work

1. **Topology**: firmware discovery reports the real CPU count. A count of one means no launch is attempted and nothing fails loudly.
2. **Launch**: the firmware call returns success and the trampoline's first instruction executes.
3. **Translation**: the trampoline's own address, stack, boot context and vectors stay mapped at the instant the MMU turns on, with the same translation control and attributes as the boot CPU.
4. **Per-CPU state**: CPU-local pointer, vectors, interrupt controller interface, timer, MM, uRPC, scheduler, then ONLINE last.
5. **IPIs**: the boot CPU sends one, the target runs its handler, and the target replies. Only then build protocols on top.

## Diagnose a CPU that does not come online

The `State:` number printed for a failed CPU is `bh_cpu_boot_state_t` in `hal/hal_boot.h`; it names the last step reached. State 1 (STARTING) means the C entry was probably never reached. Take the QEMU command from the log and trace exceptions per CPU:

```bash
<command after "[Run] Executing:"> -d int -D /tmp/int.log   # stop it after a few seconds; the log grows fast
grep -A5 'on CPU 1' /tmp/int.log | head -20
```

The first exception on the CPU gives the faulting address and syndrome. Repeated faults at the vector base mean the vectors are not mapped either.

## Diagnose a boot that stalls only with more CPUs

A second discovered CPU changes behavior on the boot CPU too, even before any other CPU runs: CPU partitions, admissible scheduling classes and runqueue setup all depend on the count. Boot with `-smp 1` and `-smp 4` and compare the last lines of each log, then look at what each CPU is executing. If all of them halt, find the runnable thread that was not picked, and compare `ready_bitmap` with the ready queues: a set bit over an empty queue stops all picking.

On RISC-V, `Boot HART ID` in the OpenSBI banner differs from boot to boot. The boot hart is always CPU 0, so a CPU number is never a hart number: use `riscv_cpu_to_hart()`. Repeat a boot several times before calling it fixed.

## Interrupts and context switches

- Enable the same interrupt group in the distributor and in the CPU interface. A mismatch delivers nothing and reports nothing.
- Signal end of interrupt before calling a timer handler: it may switch threads and return much later.
- Keep interrupts masked from the first context load until every register is loaded, and across the exception return sequence.
- A thread that sleeps or blocks stays `current_thread` until `sched_switch_to()` has saved it.
- Two cores that share memory need working exclusive accesses between them. The real AN536 board does not have these, so its kernel must be built and run for one core; success in QEMU says nothing about this.
- Secondary CPUs wait for `bh_smp_release_secondary_cpus()` before scheduling, so single-CPU boot code never runs beside them.
- `hal_send_ipi_payload()` takes a CPU number, not a mask. Submit the command first, then send the interrupt.
- A CPU must not free a terminated thread it may still be running. `sched_switch_to()` retires it, a later scheduler pass frees the entity, and the home CPU frees the slot and stack.
- Move a thread only through `sched_migrate_task()` or `sched_set_affinity()`. A program's thread leaves its home CPU only while it was interrupted outside the kernel, and `sched_begin_kernel_work()` takes it home before a trap is handled. The only exceptions are the system calls in `native_runs_on_any_cpu()`. New trap or system call entry code must do the same (`bh_syscall_begin_kernel_work()`). Do not lift that check to make a test pass.
- After `arch_context_switch()` returns, the CPU and the previous thread may differ from before the call. Read them again.
- Never clear `current_thread` to end a thread. That skips the address-space bookkeeping.
- Start the tick only after boot no longer depends on the boot context, because that context runs as the idle thread.
- On x86_64, ARM64 and ARM32, kernel code must not use floating point or vector registers. System calls and interrupts do not save them; only the thread switch does. Every library of the kernel is built with `bharat_kernel_registers`, and `tools/build/check_vector_registers.py` fails the build of a kernel that breaks this. Move code that needs `float` to a program.
- The number of the running CPU comes from the CPU-local pointer (`tp`, `%gs`, `TPIDR_EL1`). User mode can change the first two, so trap entry restores them and trap exit runs with interrupts off. Whether a trap came from a program is what the CPU says (`sstatus.SPP`, `mstatus.MPP`, CS, SPSR), never what a register of the program contains: a program with `sp` 0 once passed for the kernel on RISC-V. `bh_thread_fault_without_registers()` in `thread_check.h` tests it.
- A loop that waits for another CPU must call `arch_cpu_relax()`. On x86_64 that call answers TLB flush requests; a loop without it can deadlock with the CPU that asks. A loop that waits for a lock also calls `bh_lock_waited()`, which panics after 30 seconds.
- On x86, `hlt` with interrupts off never wakes. Use `hal_cpu_halt()`.
- An interrupt from user mode on x86_64 must land on the stack of the interrupted thread. `x86_set_interrupt_stack()` updates it at each switch.
- State that belongs to one CPU, such as the owner of the floating-point registers, needs one copy for each CPU.
- Kernel code is not preemptible. A tick that interrupts it only counts itself (`deferred_ticks`) and is replayed at the next reschedule, because the interrupted code may hold a spinlock. Do not take locks or switch threads from an interrupt that came from kernel code.
- The idle thread is the exception, but only for one interrupt at a time (`idle_in_irq`). An interrupt that switches threads while the idle thread is still inside an earlier one stays on its stack, and under steady traffic the stack overflows into whatever lies below it.
- A boot that reaches its last marker can still panic or lock up later. For interrupt or context changes, also run the guest for at least 30 seconds with `-d int` and check that interrupts keep arriving until the end.

## Prohibited

- Marking a CPU ONLINE from another CPU, or before its scheduler and interrupts are ready.
- Lowering `required_online_cpus`, or removing the online mask from the SMP boot contract, to get a pass.
- Waiting on a spin count. AP waits use the monotonic timer with a deadline.
