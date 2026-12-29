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

### 2 MiB

BH-MICRO-001 calculated that 431,076 bytes are missing. The kernel now ends 327,680 bytes earlier, so
**103,396 bytes are still missing**, and 2 MiB stays unqualified. Without the lucky padding it would be
170,672 bytes. In addition, the heap needs 46,800 bytes less at start. The next consumers are the ones
that BH-MICRO-001 lists: `g_irq_descriptors`, the endpoints and channels, and test support.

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

- **Thread start on ARM64.** The same number of page allocations (210 in the measured part), but each
  one splits and joins 5 blocks instead of 2. Which blocks are free after the start depends on
  everything that was allocated before. Leaving out `thread_slot_t.remote_cmd` alone causes it, and so
  does nothing but a shift of the kernel's end: with 256 KiB of unused BSS added to this change the
  kernel operation needs 11.23 again. The program operation stayed at 26.8 in that build, but needed 23.0
  when only `watched` had its old size. The page allocator joins blocks at once and splits them again for
  the next stack; BH-KMEM-002 should look at that.
- **Pipe create and close on x86_64** is even (4.70) when only the size of `thread_slot_t` is restored,
  so it is the position in the heap as well.
- **Messages on ARM64, CPU 1.** No page is allocated there. The cause is not found. None of the parts
  of this change causes it alone, and a build with the same structures and functionally the same code
  needs 43.23.
- **Linux pipe transfer of 4 KiB on x86_64** took 164 instead of 66 microseconds, with the same number
  of instructions (26.37). It depends on where the kernel's memory starts: with unused BSS added it took
  63 to 93 microseconds in 6 of 8 cases, and 198 and 227 in the others. `developer` also took 137 in one
  of 9 such cases. The likely reason is how QEMU caches address translations, which was not proven.
