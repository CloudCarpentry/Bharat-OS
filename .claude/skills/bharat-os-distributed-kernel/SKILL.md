---
name: bharat-os-distributed-kernel
description: Apply to per-core ownership, scheduler migration, TLB shootdown, distributed VM, IPC/uRPC, monitor messages, remote lifecycle, or cross-core transactions.
---

# Bharat-OS Distributed Kernel Skill

## Protocol Invariants

1. **Strict Ownership**: Every mutable kernel object has exactly one owner core at a given instant.
2. **Wire Boundary Discipline**:
   - Remote participants receive fixed-width, versioned, by-value messages.
   - **Never pass raw pointers, stack addresses, heap addresses, function pointers, or architecture-dependent `long`/`size_t` fields.**
   - All wire structs must have static compile-time size and alignment assertions (`static_assert`).
3. **Generations and Request IDs**:
   - Every transaction carries an explicit request ID and generation counter to defeat ABA and stale-handle confusion.
4. **Monotonic Timing & Bounded Waits**:
   - Deadlines MUST be calculated using monotonic HAL time (`bh_ktime_now()`).
   - **Strictly prohibit spin-count loops** (e.g. `for (int i=0; i<timeout_loops; i++) arch_cpu_relax();`). All remote waits must have bounded monotonic timeouts.
5. **No Locks During Remote Waits**:
   - Never hold a scheduler runqueue lock, address-space lock, capability table lock, or object mutex while waiting for a remote core to ACK or reply.
6. **Bounded Queues & Backpressure**:
   - Queues must have compile-time fixed capacities. Queue-full returns `BH_STATUS_ERR_BUSY` or explicit backpressure.
7. **Idempotence & Replay Safety**:
   - Retried requests must be safe to re-execute without corrupting state.
   - Retries must target only unacknowledged or missing participant cores.
8. **Failure & Rollback**:
   - Every multi-step protocol must define compensation/rollback for partial failures.
   - If consistent rollback is impossible, poison or quarantine the object and fail closed.
   - A timeout does not prove that the operation failed. Either keep a record and repeat the request until the other CPU confirms (`unconfirmed` in `cap_remote.c`), or make its late answer harmless (the migration epoch). Report failure to the caller only together with one of these.
   - Take something back from another CPU only if that CPU cannot use it without a further message from you. After the commit of a thread move, wait instead.
   - Ask `sched_cpu_is_silent()` before you start something that needs another CPU, and fail with `K_ERR_DEV_OFFLINE` or `K_ERR_TIMEOUT`. Never use it to conclude that a CPU is dead, or to free what that CPU owns or may use.
   - Clean-up that needs another CPU must be repeatable step by step, and something must repeat it. `sched_finish_ended_processes()` and `cap_remote_retry()` run every second in each CPU's monitor thread.
   - A request number is unique only on the CPU that made it. Store it together with that CPU.
9. **Destruction Lifecycle**:
   - Teardown requires an explicit lifecycle state (e.g. `BH_OBJ_STATE_DYING`).
   - New mutations must be rejected immediately upon entering the dying state.

10. **One Transport**:
   - New cross-core traffic uses the mk fabric (`bh_mk_send()` and `bh_mk_drain_local()` in `core/kernel/src/ipc/fabric/`). The scheduler command rings stay owner-local to the scheduler.
   - A receiving CPU drains the fabric when it reschedules, on its tick, and while it waits for a capability reply. Handlers must not wait, and must take no lock that a yielding thread can hold. A CPU busy in kernel code answers late, so every wait needs a deadline.
   - `core/kernel/src/cap/cap_remote.c` is the pattern to copy for a request with a reply.
   - Something handed to another CPU for later use without asking again must stop being usable when its owner ends it. The owner raises a count that only it writes before it asks anybody to stop, and the user compares that count with interrupts off (`cap_remote_end_offers()`, `bh_cap_transfer_take()`).
   - Do not add users of `urpc_bootstrap_send()`, `g_mm_mailboxes` or `transport_for_core()`. They are being retired.
   - A CSpace and an address space belong to the CPU that created them. A program may compute on any CPU, but the kernel's work for it runs on its home CPU, apart from the calls that its personality lists in `runs_on_any_cpu()` (ADR-016). Its launcher chooses the home with `BH_BOOTSTRAP_ON_CPU()`, or leaves it to the kernel. A home on a CPU whose partition refuses the program's priority works, but costs two moves for nearly every call (`moves` in the comparison tables shows it). A launcher that names a CPU asks `bharat_bootstrap_cpus_that_run()` first.
   - To act on an object of another CPU for a program, take the program's thread there with `sched_visit_cpu()` and bring it home again. While away, touch neither user memory nor the caller's own CSpace, hold no lock, and check again that the object is still the same one: it may have ended on the way. Copy `invoke_process()` in `core/kernel/src/init/bootstrap_launch.c`.
   - An idle CPU has no tick, CPU 0 included. Work that waits for "the next tick" needs a deadline or a check in `sched_idle_until()`, and another CPU needs a message to act. See `docs/architecture/kernel/scheduler/idle-cpus.md`.
   - A program can have several threads, all with the same home CPU. Use `process_next_thread()` and `process_end_threads()`, never "the" thread of a process. A program that waits for the end of another one sets its `exit_source`. If nobody will ask how it ended, set `unattended`, and the kernel destroys it. At every point where kernel work can wait, another thread of the program may close a capability, unmap memory or end the program, so look it up again. Threads of a program wait for each other with `thread_wait_begin()`, then a look at the reason, then `thread_wait_finish()`; do not build another list of waiting threads. To wait for a kernel object, or for several at once, put a `wait_source_t` into it (`sched/wait_source.h`, ADR-050): begin the set, add the sources, look, then finish or cancel. Never wait by yielding in a loop. Both can return `K_ERR_INTERRUPTED` after `thread_notify()`, which has a thread on any CPU look at something before it goes back to its program (ADR-053). See `docs/architecture/kernel/tasks-threads/program-threads.md`.
   - Using more CPUs is not faster by itself: sending a thread or a wake-up to another CPU costs a message. A change to where threads run (`sched_migrate.c`) needs numbers for long work on several threads and for short threads and threads that wake each other, before and after. `sched_spread_new_thread()` and `sched_note_wakeup()` show how the kernel tells them apart.
   - Kernel work that holds something across a wait calls `sched_finish_kernel_work_first()`, or it is lost when the program is ended meanwhile. After each wait it looks at `process->ending` and `terminate_pending`. Copy `process_replace_prepare()`. An address space that a program leaves may still be active on an idle CPU, so free it only through `process_free_old_space()`.
   - A thread that waits is marked blocked while the queue's lock is held. If it is marked later, a waker on another CPU can find it running and the wakeup is lost.
   - Check `urpc.*` in `interface/contracts/implementation_maturity.json` before relying on any of them.

## Prove That a Message Arrives

A protocol is implemented only when all of these hold. Check each one in the source, because every one of them has been missing before:

- Something in production code calls the receive or drain function on the target CPU. A definition with no caller is not a receiver.
- The sender writes the queue that the receiver reads. Test this by linking the real send and the real receive in one host test. A test that replaces either with a mock does not cover it.
- No weak default or empty architecture function stands in for the transport or the IPI at link time.
- The channel state the sender checks is set somewhere outside tests. If the target mask is empty because no channel is bound, the operation has notified nobody and must not report success.
- With four CPUs online, the target CPU does the work and its reply changes state on the sender.

## Implementation Checklist

- [ ] Wire structures defined with `uint32_t`, `uint64_t`, explicit padding, and static assertions.
- [ ] Core-local transaction table allocated with bounded slots.
- [ ] Monotonic deadline set with `bh_ktime_now() + timeout_ticks`.
- [ ] Locks released before entering wait loop, reacquired and revalidated on return.
- [ ] Retries filtered by missing core bitmask.
- [ ] Rollback logic verified on injected remote failure or timeout.
- [ ] New wait added to the table in `docs/architecture/kernel/cpu-failure-handling.md`, with its limit and what is kept afterwards.
- [ ] Host test in which the other CPU stops before, and after, it served the request, and in which its answer comes late.
- [ ] `verify.py --smp-smoke` run, including the four `*_smp_fault_headless` targets, with the online CPU count reported.
- [ ] An interrupt from another CPU leaves the running thread its turn (`sched_keeps_turn()`). Whatever it does that lets another thread run goes through `sched_enqueue()` or a scheduler command, or that thread waits for a whole time slice.
- [ ] For a change to moves, IPC, capabilities or TLB flushes: `tools/bench/run_bench_diff.py --against origin/developer` run, or `tools/bench/run_smp_bench.py` before and after on the same host, and compared with `docs/architecture/kernel/smp-performance-baseline.md`. If a difference is below about 30 percent, boot the old and the new version in turn, five times each, and count the instructions (`run_bench_diff.py --instructions`), before you call it a gain or a loss. In QEMU the place of the code alone changes a time, for the shortest operations by up to half. A cost of whole ticks means that somebody waits for a tick instead of an interrupt. QEMU times are not hardware performance.
- [ ] SMP stress tests implemented covering concurrent transactions, timeouts, and queue saturation.
