# BH-KDS-001D: Compact CPU-local storage

Follow-up of [BH-KDS-001C](BH-KDS-001C-FOOTPRINT-QUALIFICATION.md) and
[BH-MICRO-001](BH-MICRO-001-EMBEDDED-MEMORY-LAYOUT.md). Compared with `developer` at `d7da768b`.

## Why a kernel for one CPU needed 292 KiB of it

`BHARAT_MAX_CORES=1` reduced the number of `cpu_local_t`, but not what is inside. 99.9 % of it is
the runqueue, and the arrays in the runqueue had fixed sizes:

| Array in `sched_rq_t` | 32-bit | 64-bit | Purpose |
|---|---:|---:|---|
| `entities[256]` | 96,256 | 155,648 | execution state of the threads |
| `outbound_cmds[256]` | 92,160 | 145,408 | requests to other CPUs |
| `remote.cmd_slots[256]` | 83,968 | 137,216 | requests from other CPUs |
| `completions[256]` | 10,240 | 10,240 | answers from other CPUs |
| `recent_txns[256]` | 10,240 | 10,240 | requests that were already handled |
| `remote.completion_slots[256]` | 5,120 | 5,120 | nothing: initialized, never used |
| `watched[32]` | 512 | 512 | which other CPUs still answer |

A CPU never sends a request to itself (`sched_remote_submit()` refuses it), so on one CPU everything
except the entities was unused. Every thread slot, in the kernel heap, also had a whole
`sched_remote_cmd_t` that nothing used, on all systems.

## What changed

- The capacity for requests is 0 in a kernel for one CPU, and 256 otherwise, as before. The code has
  no second version: the compiler removes what cannot run.
- One CPU has exactly one entity for each thread slot and for each of the 2 threads that the kernel
  starts itself: 130 on MPU and MMU-Lite, 258 on full MMU.
- Several CPUs keep 256 entities on MPU and MMU-Lite, because threads from other CPUs need room too.
  Full MMU gets 258. It has 256 thread slots, so with 256 entities the last thread could not start.
- `watched` has one entry per CPU of the build.
- Removed because nothing used them: the completion ring, `thread_slot_t.remote_cmd`,
  `cpu_local_t.pmm` and `cpu_local_t.urpc_ports`.
- The compiler checks the four offsets that assembly uses, on every architecture.

There is no new configuration switch. The sizes follow from `BHARAT_MAX_CORES` and
`process_limits.h`. IPC capacities, linker scripts and image composition did not change.

## Sizes in bytes

| Build | `cpu_local_t` before | after | `thread_slot_t` before | after |
|---|---:|---:|---:|---:|
| RISC-V 32 MPU or MMU-Lite, 1 CPU | 299,264 | 49,600 | 1,248 | 888 |
| RISC-V 32 MPU or MMU-Lite, 8 CPUs | 299,264 | 293,696 | 1,248 | 888 |
| ARM32 MPU, 1 CPU | 299,264 | 49,600 | 1,320 | 960 |
| ARM32 MPU, 2 CPUs | 299,264 | 293,632 | 1,320 | 960 |
| ARM32 MMU-Lite, 8 CPUs | 299,264 | 293,696 | 1,320 | 960 |
| x86_64 MMU-Lite, 8 CPUs | 465,536 | 459,968 | 1,872 | 1,304 |
| x86_64 full MMU, 1 CPU | 465,472 | 157,888 | 1,872 | 1,304 |
| x86_64 full MMU, 8 CPUs | 465,536 | 461,184 | 1,872 | 1,304 |
| ARM64 and RISC-V 64 full MMU, 8 CPUs | 465,536 | 461,184 | 2,016 | 1,448 |

The slots are allocated at start for every CPU. With the 2 of the kernel that is 46,800 bytes less
heap on RISC-V 32 (130 slots), and 146,544 bytes less for each CPU with a full MMU (258 slots).

## The kernel of `riscv32_rtos_mpu_3m_headless`

| | Before | After | Difference |
|---|---:|---:|---:|
| Code and constants | 528,124 | 517,384 | -10,740 |
| BSS | 747,177 | 485,033 | -262,144 |
| End of the kernel | `0x80147000` | `0x800F7000` | -327,680 |

249,664 bytes of the BSS are `g_cpu_locals`. The rest of the difference, 67,276 bytes, is padding that
fell away because the BSS and an object in it are aligned to 64 KiB. Later changes can bring such
padding back.

### 2 MiB: not qualified

See [the follow-up](#2-mib-is-still-not-qualified) for what is missing, with later changes included.
In addition, the heap needs 46,800 bytes less at start.

## Considered and not changed

- **State of scheduling policies** in the runqueue (fair and deadline trees, the budget of real-time
  threads) is 32 bytes on 32-bit and 40 on 64-bit. The policy can change at run time, so leaving it out
  would cost a feature and gain nothing.
- **`ai_sched_context_t`** is 152 bytes in each thread slot, 19,760 bytes on RISC-V 32. It needs a
  decision whether small builds have that feature.
- **Fewer entities or requests with several CPUs.** Moves would be refused earlier, and no measurement
  asks for it.
- **The context in both the thread slot and the entity.** The slot has it before the first start
  and after the end, when there is no entity.

## Speed

Compared with `developer` in QEMU without hardware virtualization. Instruction counts repeat; times do
not, and say nothing about real hardware.

| Operation (1,000 instructions) | x86_64 | RISC-V 64 | ARM64 |
|---|---:|---:|---:|
| yield in the kernel | 0.69 → 0.69 | 0.90 → 0.90 | 0.70 → 0.70 |
| kernel thread: create, run, end | 12.60 → 12.51 | 14.00 → 13.80 | **11.18 → 14.29** |
| program: thread start and join | 23.81 → 23.94 | 27.93 → 27.86 | **23.34 → 26.95** |
| program: wait and wake round trip | 11.03 → 11.03 | 16.00 → 15.99 | 12.60 → 12.59 |
| message round trip of a program on CPU 1 | 27.08 → 27.26 | 52.63 → 52.62 | **43.54 → 46.43** |
| Linux futex round trip | 8.68 → 8.70 | not measured | not measured |
| Linux pipe, create and close | **4.70 → 4.95** | not measured | not measured |

Times with four CPUs on x86_64, 3 starts each, in microseconds: moving a thread there and back
534 → 484, running one on another CPU 262 → 249, moves on four CPUs at once 833 → 866, four threads
that compute 16,942 → 17,000 and 12,068 → 12,503 (program on CPU 0 and on CPU 1).

### The operations that got slower

- **Thread start and messages on ARM64.** The cause is the kernel's memory copy, and it is fixed: see
  [the follow-up](#follow-up-of-the-review). An earlier version of this report blamed the page
  allocator for the thread start. That was wrong. It does split more blocks since this change, but
  the instructions that this takes do not show in the difference.
- **Pipe create and close on x86_64** is even (4.70) when only the size of `thread_slot_t` is restored,
  so it is the position in the heap as well.
- **Linux pipe transfer of 4 KiB on x86_64** took 164 instead of 66 microseconds, with the same number
  of instructions (26.37). It depends on where the kernel's memory starts: with unused BSS added it took
  63 to 93 microseconds in 6 of 8 cases, and 198 and 227 in the others. `developer` also took 137 in one
  of 9 such cases. The likely reason is how QEMU caches address translations, which was not proven.

## Follow-up of the review

### Copies on ARM64 went byte by byte

Counting the instructions of each function in QEMU shows what the slower operations did more. All
other functions differ by less than 90 instructions for each operation:

| Instructions for each operation | Before the change | After it | With the fix |
|---|---:|---:|---:|
| kernel thread, create to end: byte-wise copy | 5 | 3,275 | 0 |
| kernel thread, create to end: copy by registers | 308 | 12 | 184 |

A message between CPU 0 and CPU 1 copied about 1,640 instructions more byte by byte on each of the two
CPUs. The number of thread switches, of requests between CPUs and of moves is the same: 420 wakes of
each side in the measured part. So the scheduler had no more work, and neither had the page allocator.

`hal_memcpy_gpr_bulk()` copied by registers only if source and destination had the same offset within 16
bytes. `ldp` and `stp` of X registers need 8, also when the CPU checks alignment strictly. Kernel
structures are aligned to 8, so chance decided for each copy of a thread context or a request. The change
of `thread_slot_t` and `sched_rq_t` moved some of them. It now needs the same offset within 8 bytes.

| 1,000 instructions, ARM64 | Before the change | After it | With the fix |
|---|---:|---:|---:|
| kernel thread: create, run, end | 11.18 | 14.29 | 11.14 |
| program on CPU 0: thread start and join | 23.34 | 26.95 | 22.76 |
| message round trip of a program on CPU 0 | 32.57 | 32.56 | 32.18 |
| message round trip of a program on CPU 1 | 43.54 | 46.43 | 39.20 |
| program on CPU 1: start until its end is known | 511.38 | 502.74 | 425.90 |

No operation needs more than before BH-KDS-001D. No unused memory was added. For BH-KMEM-002 this
means that thread start is no longer a reason to change how the page allocator joins blocks.
The RISC-V copy already asked for 8 bytes.

### When all places of a CPU are taken

`host_test_sched_capacity_*` fills all entities of a CPU with its own threads and with visitors, on 2, 4
and 32 CPUs, and counts own, visiting and reserved entities separately.

| Situation | Result |
|---|---|
| A thread wants to come | It is refused, and goes on where it is. If it may not run there it waits, with one request at most, and comes when a place is free. |
| 16 threads come at once and 0, 1 or 5 places are free | Exactly that many arrive. The others follow one by one. |
| The CPU's own program returns, and a visitor has its place | It waits, and returns as soon as a place is free. |
| The CPU starts a thread and has thread slots left, but no place | `thread_create()` fails and loses no slot. |
| A thread ends after each step of a move to the last place | The place, the request and the reservation are free again. |
| Two CPUs with small tables (MPU, MMU-Lite) | All 256 threads of both nearly fit on one: only the kernel's own thread there takes a place more. |

**The tests found a wrong check.** `sched_validate_rq()` took more ready threads than thread slots for
an error. With visitors that is legal: 129 ready threads on one CPU of an MMU-Lite system with several
CPUs stopped the kernel, and 257 with a full MMU. The limit is now the number of entities. The check
exists only in builds without `NDEBUG`, so the Release targets never had this problem. It is older than
BH-KDS-001D.

One CPU is tested separately with the limits of MPU, MMU-Lite and full MMU. `-Wno-array-bounds` is gone:
the tests that need other CPUs are in a file that is not built for one CPU. The arrays of length 0 are
an extension that GCC and Clang share, and not standard C.

### Real-time threads

Confirmed by test: a real-time thread that sleeps keeps its place while all others are taken, and runs
at the next tick after its time. The following is **not** given, and was not before either:

1. **No place is reserved.** `sched_admission_rms()` and `sched_admission_edf()` count time and no
   entities. A thread can be admitted, and then find no place because GP threads of other CPUs
   have them all. Only tests call the two functions today, and nothing gives admitted time back when a
   thread ends.
2. **A ready thread of lower priority can take the CPU for up to one tick.** When the turn of a thread
   ends, or an interrupt makes any thread ready, `sched_serve_and_choose()` takes the best *waiting* thread
   without comparing it with the running one. The next tick corrects it. In a host test, a thread of
   priority 30 lost 9 of 100 ticks to one of priority 1 that was ready all the time.

Both need a decision, and are not part of this change. Proposed order: first item 2, which is
small but changes who runs. Then a policy for places in RT and Mixed builds: a number that only admitted
threads and returning home threads may use, checked where the target reserves an entity and where a
thread is created, and set from the build's configuration. Admission then takes time and place together
and gives both back. How many places is a product decision.

### ARM64 times

Median of 3 starts, 4 CPUs, microseconds, QEMU without hardware virtualization on a shared host. They
are observations of an emulator: neither hardware speed nor a bound for the worst case.

| | Full MMU p50 | p95 | p99 | RTOS MMU-Lite p50 | p95 | p99 |
|---|---:|---:|---:|---:|---:|---:|
| yield | 1.3 | 2.0 | 8.8 | 1.6 | 1.9 | 10.8 |
| thread: create, run, end | 24.7 | 76.2 | 138.7 | 28.7 | 75.7 | 249.8 |
| thread on another CPU | 358.9 | 547.5 | 615.1 | 303.2 | 492.0 | 680.6 |
| move there and back | 666.8 | 870.9 | 1,236.1 | 592.3 | 1,199.6 | 2,598.5 |
| wake priority 30, same CPU | 3.7 | 10.9 | 27.3 | 3.5 | 10.3 | 30.3 |
| wake priority 30, idle CPU | 74.4 | 132.3 | 185.1 | 66.3 | 151.7 | 273.4 |
| wake priority 30, busy CPU | 37.7 | 84.8 | 133.5 | 30.7 | 68.5 | 133.5 |
| period of 2 ticks, error, idle CPU | 342.6 | 608.0 | 769.2 | 344.0 | 592.2 | 819.8 |
| period of 2 ticks, error, busy CPU | 219.2 | 384.8 | 518.6 | 175.7 | 412.0 | 608.9 |

The last five are new (`quality/benchmarks/kernel/rt_bench.c`), so there is nothing to compare them with.
The other thread on the busy CPU is a kernel thread that yields every few microseconds, so they do not
show item 2 above.

### 2 MiB is still not qualified

`riscv32_rtos_mpu_3m_headless` with its self tests, in bytes. "Needed" is code, constants and objects.
Padding is what lies between them.

| | End of the kernel | Needed | Padding |
|---|---:|---:|---:|
| Before BH-KDS-001D | `0x80147000` | 1,204,704 | 134,688 |
| BH-KDS-001D (#1294) | `0x800F7000` | 944,300 | 67,412 |
| BH-KDS-006 (#1295) | `0x800E7000` | 917,244 | 28,932 |
| BH-MICRO-002 (#1299) | `0x800E4000` | 905,412 | 28,476 |
| BH-KDS-004A (#1300) | `0x800D8000` | 859,352 | 25,384 |

This follow-up is in the last two rows. It added 464 bytes of self tests and code.

- Durable: 260,404 bytes less by #1294, and 27,056 by #1295.
- Only alignment, at that time: 67,276 and 38,480. The BSS was aligned to 64 KiB, so any change could
  have brought that back. #1299 removed this alignment, which makes both savings last.

BH-MICRO-001 calculated 431,076 missing bytes. The kernel now ends 454,656 bytes earlier, so on paper
2 MiB would be enough, with 23,580 bytes to spare. **That is not a qualification**, and the target stays
unqualified: nobody has started a system with 2 MiB, how much heap the programs need there is not
measured, and BH-MICRO-002 reports that QEMU puts the initial program at `0x80100000`, which was inside
the kernel then. The kernel now ends below that address, so it can be tried. The largest objects are
`g_cpu_locals` (49,600), `g_core_fabrics` (30,400) and `g_irq_descriptors` (23,552).
