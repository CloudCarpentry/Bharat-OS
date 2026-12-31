---
title: SMP Performance Baseline
status: Active
owner: Kernel Working Group
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - performance
see_also:
  - cpu-failure-handling.md
  - multi-arch-linux-comparison.md
  - ../../adr/ADR-016-owner-local-scheduler-entities.md
---
# SMP Performance Baseline

What kernel operations cost on one CPU and between CPUs, and what follows from that. Apart from a few calls and the waits of threads, every system call still runs on the home CPU of its program.

## What These Numbers Are

They come from QEMU 8.2 translating instructions on a four-core x86_64 host, without hardware virtualization. They are **not hardware performance**. They say nothing about caches, memory or real interrupt latency, and a RISC-V column cannot be compared with an x86_64 column. What they do show is how much software an operation runs through, and whether it waits for a timer tick. Compare rows within one column only.

Nothing else ran on the system while an operation was measured, except in "Under Load".

```bash
python3 tools/bench/run_smp_bench.py                 # all targets, 1 and 4 CPUs, 3 boots each
python3 tools/bench/run_smp_bench.py --target riscv64_desktop_smp_bench --cpus 4 --boots 1
```

The runner writes every boot's log, `smp_bench.json` and `smp_bench.md` to `build/bench-results`. It refuses a boot that is incomplete, that reports a failure, or in which programs ran during the kernel's measurements. The load cases need four CPUs. With one CPU, a kernel case runs alone and the load cases for programs are left out.

## Results

Median of three boots in microseconds, four CPUs. Each boot takes 201 samples in the kernel, or 21 batches in a program. In 120 of the 152 measured cases the medians of the three boots stayed within 20 percent of each other. The rest differed more: up to 87 percent, and one local share by a factor of three. A small difference between two versions therefore needs more boots.

"Home" is the CPU that owns a program's capabilities and address space. A program is "away" when it computes on another one, and then each system call takes its thread home and back.

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Compute a checksum, at home | 811 | 854 | 838 | - | - |
| The same, away | 929 | 943 | 930 | - | - |
| System call that does nothing, at home | 3.8 | 4.5 | 4.3 | - | - |
| The same, away | 3,931 | 4,028 | 4,134 | - | - |
| IPC round trip, service on the same CPU | 497 | 807 | 2,581 | - | - |
| IPC round trip, service on another CPU | 1,019 | 1,504 | 3,057 | - | - |
| IPC round trip, service on the home CPU, program away | 18,992 | 20,367 | 22,639 | - | - |
| Yield | 4.4 | 8.9 | 8.4 | 9.1 | 12.2 |
| Create a thread and let it run, same CPU | 78.6 | 101 | 89.7 | 107 | 115 |
| The same, another CPU | 174 | 196 | 200 | 191 | 210 |
| Move a thread to another CPU and back | 5,006 | 5,436 | 5,476 | 5,688 | 11,428 |
| Look up a capability | 0.4 | 0.6 | 0.8 | 0.7 | 2.6 |
| Share, same CPU | 0.7 | 0.8 | 1.8 | 1.0 | 2.5 |
| Share, another CPU | 76.1 | 116 | 86.7 | 79.9 | 93.2 |
| Fetch from another CPU | 77.2 | 106 | 113 | 86.8 | 100 |
| Revoke, one copy on the same CPU | 60.2 | 94.4 | 571 | 118 | 126 |
| Revoke, one copy on another CPU | 345 | 518 | 1,408 | 440 | 441 |
| Revoke, copies on three other CPUs | 1,071 | 1,475 | 2,741 | 1,172 | 1,430 |
| Unmap a page and flush it on four CPUs | 111 | 81.0 | 135 | 81.4 | - |
| Unmap and flush, booted with one CPU | 4.9 | 9.8 | 28.0 | 10.5 | - |

The real-time images have no program that measures. The checksum is the control: "away" includes two readings of the clock per 40 rounds, which are system calls and explain the difference.

## Changes Since the Baseline

The table above is kept as it was measured first. Later measurements were made the same way on the same host, in microseconds, four CPUs.

**A revoke no longer searches if nothing left the CPU** (`cap_tree_may_have_left_cpu()`):

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Revoke, one copy on the same CPU | 60.2 to 2.5 | 94.4 to 3.1 | 571 to 3.8 | 118 to 3.3 | 126 to 5.1 |
| IPC round trip, service on the same CPU | 497 to 188 | 807 to 328 | 2,581 to 335 | - | - |
| IPC round trip, service on another CPU | 1,019 to 812 | 1,504 to 1,235 | 3,057 to 2,216 | - | - |

A revoke with copies on other CPUs still searched. It no longer does: each CPU keeps the copies that came from elsewhere in lists by their parent (`cap_arrival_add()`), and a CPU that shared nothing onwards is asked twice instead of three times. Measured one version right after the other, later than the table above:

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Revoke, one copy on another CPU | 254 to 112 | 492 to 201 | 1,240 to 174 | 387 to 145 | 353 to 144 |
| Revoke, copies on three other CPUs | 744 to 319 | 1,595 to 1,277 | 2,482 to 727 | 1,104 to 532 | 981 to 786 |
| Three CPUs at once share with CPU 0 and revoke | 460 to 156 | 1,085 to 441 | 2,248 to 312 | 701 to 295 | 630 to 219 |
| IPC round trip, service on another CPU | 888 to 640 | 1,404 to 1,253 | 2,340 to 1,198 | - | - |

With copies on three CPUs the boots differ by up to a factor of two on ARM64 and RISC-V 32. What is left is waiting for the other CPUs, one after the other.

**The answers to the steps of a thread move interrupt the CPU that waits for them** (`sched_ring_mover()`), and a move that has to wait until the thread left its CPU goes on right after that switch:

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Move a thread to another CPU and back | 5,006 to 517 | 5,436 to 761 | 5,476 to 807 | 5,688 to 695 | 11,428 to 530 |
| System call that does nothing, away | 3,931 to 619 | 4,028 to 895 | 4,134 to 923 | - | - |
| IPC round trip, service on the home CPU, program away (includes the faster revoke) | 18,992 to 3,171 | 20,367 to 4,821 | 22,639 to 4,932 | - | - |

A system call away from home still costs 160 to 215 times one at home. What is left is the work of two moves, not waiting for ticks.

**A system call that uses nothing of the program's home runs where the program is** (`native_runs_on_any_cpu()`): doing nothing, yielding, sleeping and reading the clock. The host was slower on that day, also for operations that did not change, so both versions were measured again, one right after the other. Do not compare this table with those above.

| Operation, program away from home | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| System call that does nothing | 966 to 3.6 | 1,402 to 4.8 | 1,324 to 5.2 |
| Read the clock | 995 to 4.6 | 1,456 to 6.2 | 1,304 to 6.1 |
| Call with a capability, which still goes home | 861 to 822 | 1,524 to 995 | 1,299 to 1,220 |

The first two now cost the same as at home. The third row did not change in the code. Its difference on ARM64 shows how far two runs can lie apart.

**System calls and messages do less** (median of three boots, both versions measured one right after the other):

- On x86_64, ARM64 and ARM32 the kernel does not use floating point or vector registers, so system calls and interrupts no longer save them. A thread switch does. `tools/build/check_vector_registers.py` checks every linked kernel.
- Each pass of the scheduler looked at 256 slots for commands to other CPUs, three times. It now looks only at those in use (`sched_next_outbound_cmd()`).
- A send or receive that does not wait looks up its capabilities once instead of twice.
- On x86_64, short copies go by words instead of single bytes.

| Operation | x86_64 | ARM64 | RISC-V 64 | RISC-V 32 MPU |
|---|---:|---:|---:|---:|
| System call that does nothing | 3.4 to 1.6 | 3.8 to 3.5 | 4.1 to 4.1 | - |
| Read the clock | 4.2 to 2.4 | 4.9 to 4.2 | 5.2 to 5.2 | - |
| IPC round trip, service on the same CPU | 195 to 151 | 302 to 216 | 322 to 275 | - |
| IPC round trip, service on another CPU | 522 to 443 | 810 to 621 | 766 to 669 | - |
| Call with a capability, away from home | 501 to 479 | 761 to 626 | 780 to 697 | - |
| Yield | 3.9 to 1.1 | 12.8 to 1.5 | 11.9 to 2.1 | 10.4 to 4.1 |
| Move a thread to another CPU and back | 453 to 439 | 674 to 565 | 711 to 637 | 498 to 441 |
| Allocate and free a page | 1.3 to 1.8 | 0.9 to 0.9 | 6.8 to 6.3 | 6.8 to 6.7 |

Allocating a page got slower on x86_64, probably because it was cleared with vector instructions before. The emulator runs the string instruction that replaces them one word at a time, which a real processor does not. Hardware has not been measured.

**Sending and receiving run on the current CPU, and a program keeps its reply endpoints.** Each CPU keeps checked copies of the endpoint capabilities that programs use there ([Working Copies](capabilities/distributed-capability-consistency.md)). A request no longer creates and closes an endpoint for its reply. Median of three boots, compared with the version before:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| IPC round trip, service on the same CPU | 151 to 118 | 216 to 192 | 275 to 228 |
| IPC round trip, service on another CPU | 443 to 294 | 621 to 407 | 669 to 452 |
| IPC round trip, service on the home CPU, program away | 2,487 to 214 | 3,250 to 310 | 3,735 to 326 |
| The same with CPU 1 as the home | 2,886 to 296 | 3,753 to 402 | 4,507 to 414 |
| Four clients of one service | 1,111 to 859 | 1,920 to 1,717 | 2,037 to 1,519 |
| Message to itself, at home and away (new) | 9.3 and 11.7 | 13.9 and 20.0 | 18.2 and 22.2 |
| Call with a capability that is not an endpoint, away from home | 479 to 504 | 626 to 633 | 697 to 714 |

The last row did not change in the code. The first use of a capability on a CPU still asks the home CPU for the copy, which costs about as much as a fetch. The real-time images were not measured again.

**One system call sends a request and waits for the answer** (`SYSCALL_ENDPOINT_CALL`). `bharat_ipc_call()` uses it, and so does a service that answers with `bharat_ipc_answer_and_recv()`, which also gives up the right to answer. A round trip then takes 2 system calls instead of 5. Median of three boots, compared with the version before:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| IPC round trip, service on the same CPU | 118 to 105 | 192 to 162 | 228 to 185 |
| The same, with a capability in the request | 136 to 127 | 216 to 191 | 262 to 217 |
| IPC round trip, service on another CPU | 294 to 279 | 407 to 392 | 452 to 430 |
| IPC round trip, service on the home CPU, program away | 214 to 218 | 310 to 291 | 326 to 310 |
| The same with CPU 1 as the home | 296 to 222 | 402 to 359 | 414 to 364 |
| Four clients of one service | 859 to 814 | 1,717 to 1,335 | 1,519 to 1,427 |

The number of thread switches is the same, and most of the time goes there. With a program that computes on the CPU of the service, a round trip on RISC-V 64 went from 623 to 1,211 µs. That measurement depends on how the turns of the two threads happen to fall in a boot, so it shows neither a gain nor a loss.

**A capability travels with the message** ([Capabilities in Messages](capabilities/distributed-capability-consistency.md)). Every request carries the right to answer it. A service with another home CPU used to ask the client's CPU for it, and to wait. Median of three boots, compared with the version before:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| IPC round trip, service on another CPU | 279 to 210 | 392 to 288 | 430 to 306 |
| The same, with a capability in the request | 368 to 239 | 545 to 322 | 559 to 347 |
| Two clients of that service | 255 to 241 | 473 to 358 | 414 to 368 |
| Four clients of that service | 814 to 359 | 1,335 to 621 | 1,427 to 652 |
| IPC round trip, service on the same CPU | 105 to 108 | 162 to 165 | 185 to 180 |

The service handles one request at a time, so with several clients each question delayed all of them. The last row did not change in the code.

**A thread that is woken on another CPU goes on sooner.** Three things made it slow:

- Every CPU except the first copied memory one byte at a time. Its faster routine was never set up, and nothing reported that. `SMP_SCHED_MASK` now includes a CPU only if it has the routine.
- A CPU searched a list of 256 finished commands before it served a wake, although waking a thread twice does nothing.
- A CPU without work left the address space of its last program at once, and loaded it again when the answer arrived. It now [stays until its next tick](scheduler/idle-cpus.md).

Median of three boots, compared with the version before:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| IPC round trip, service on another CPU | 210 to 143 | 288 to 194 | 306 to 219 |
| The same, with a capability in the request | 239 to 162 | 322 to 214 | 347 to 249 |
| Four clients of that service | 359 to 211 | 621 to 424 | 652 to 540 |
| IPC round trip, service on the same CPU | 108 to 111 | 165 to 171 | 180 to 174 |
| Other call that needs a capability, away from home, while its own CPU computes | 409 to 465 | 560 to 728 | 629 to 656 |
| Create a thread and let it run, another CPU | 192 to 204 | 245 to 295 | 232 to 244 |

The last two rows looked like losses, but the versions were measured hours apart. Booted in turn on one afternoon, the old and the new version gave these medians:

| Operation | x86_64, six boots each | ARM64, five boots each |
|---|---:|---:|
| IPC round trip, service on another CPU | 216 to 144 | 296 to 198 |
| Create a thread and let it run, another CPU | 197 to 180 | 307 to 297 |
| Other call that needs a capability, away from home, while its own CPU computes | 420 to 460 | 632 to 673 |

Creating a thread did not become slower. For the last row the boots of each version lie further apart than the two medians, so it shows neither a gain nor a loss. Compare versions this way when a difference is below about 30 percent.

**Starting and ending threads and programs.** The benchmark now covers them. Two things made them slow:

- On x86_64 and ARM64 the kernel wrote debug lines to the serial port for every thread that entered a program, and on every target several lines for each program that started. Only the first program still reports its steps.
- An ended thread gave back its stack at the next timer tick, and whoever joined it waited for that. Its CPU now interrupts itself, and the home CPU frees at once what another CPU gave back.

Median of three boots, compared with the version before. "Join" is the start of a thread that does nothing, and the wait for its end. The two columns of each target are for a program at home on CPU 0 and on CPU 1.

| Operation | x86_64, CPU 0 | CPU 1 | ARM64, CPU 0 | CPU 1 | RISC-V 64, CPU 0 | CPU 1 |
|---|---:|---:|---:|---:|---:|---:|
| Start and join a thread, home CPU | 640 to 129 | 4,026 to 122 | 556 to 191 | 1,114 to 183 | 556 to 201 | 1,089 to 192 |
| Start and join a thread, another CPU | 4,712 to 632 | 2,218 to 577 | 1,346 to 844 | 1,202 to 846 | 1,070 to 1,058 | 1,240 to 1,090 |
| Wake a thread and wait for its answer, home CPU | 26 to 28 | 30 to 30 | 33 to 32 | 41 to 41 | 44 to 47 | 58 to 62 |
| The same, another CPU | 418 to 451 | 391 to 408 | 623 to 642 | 535 to 586 | 659 to 662 | 655 to 694 |
| Start a program: until the call returns | 1,179 to 723 | 11,705 to 1,998 | 4,031 to 3,208 | 7,570 to 5,104 | 1,342 to 403 | 5,283 to 2,558 |
| Until its first message | 2,442 to 1,360 | 11,936 to 2,246 | 5,079 to 3,817 | 7,606 to 5,248 | 2,705 to 1,275 | 5,423 to 2,818 |
| Until it has ended and is reaped | 3,600 to 2,577 | 14,183 to 4,483 | 5,352 to 4,021 | 9,132 to 6,926 | 6,374 to 5,384 | 10,317 to 8,668 |

The launcher runs on CPU 0, so a program at home on CPU 1 is created there and costs more. The two rows about waking did not change in the code. They and most messages between CPUs were 2 to 15 percent slower in the second measurement. The two were hours apart, so this shows neither a loss nor its absence.

In the kernel, creating and ending a thread, and creating and ending an empty process, did not change beyond the noise:

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Create a kernel thread and end it | 18.8 to 18.4 | 15.7 to 15.9 | 20.3 to 22.9 | 16.8 to 16.1 | 31.5 to 32.3 |
| Create an empty process and end it | 74.9 to 69.0 | 23.3 to 24.5 | 36.2 to 37.8 | 23.0 to 25.0 | 25.1 to 25.6 |

What they take, in bytes:

| Memory | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Entry of a thread, always there for 128 threads per CPU (256 with a full MMU since ADR-052) | 1,768 | 1,896 | 1,896 | 1,896 | 1,160 |
| Kernel stack of a thread | 16,384 | 16,384 | 16,384 | 16,384 | 16,384 |
| Entry of a process, always there for 32 per CPU (128 with a full MMU since ADR-052) | 192 | 192 | 192 | 192 | 144 |
| Page tables and capability table of an empty process | 41,096 | 16,520 | 16,520 | 16,520 | 4,208 |

**Threads wait and wake where they are.** Until now each wait and each wake-up of a program's threads was done on the home CPU of the program. So a thread on another CPU moved there and back each time, and a round trip between two CPUs cost about as much as a thread move. A wake-up also looked through all threads of the program. Both now happen on the CPU where the thread is, with lists that the waiting threads are in, see [Waiting and waking](tasks-threads/program-threads.md#waiting-and-waking).

Three boots of each version, one version right after the other. The two columns of each target are for a program at home on CPU 0 and on CPU 1. "Nobody waits" is a wake-up that finds no thread. In the last row 12 other threads of the program wait for other words.

| Operation | x86_64, CPU 0 | CPU 1 | ARM64, CPU 0 | CPU 1 | RISC-V 64, CPU 0 | CPU 1 |
|---|---:|---:|---:|---:|---:|---:|
| Wake a thread on another CPU and wait for its answer | 413 to 88 | 404 to 90 | 547 to 113 | 559 to 123 | 639 to 153 | 655 to 152 |
| The same on the home CPU | 27 to 23 | 27 to 20 | 32 to 29 | 43 to 27 | 45 to 47 | 56 to 44 |
| Wake-up when nobody waits | 2.9 to 1.9 | 3.7 to 2.0 | 4.3 to 3.5 | 5.0 to 3.6 | 5.3 to 4.8 | 7.4 to 4.8 |
| The same, 12 others wait | 3.5 to 2.0 | 4.6 to 2.0 | 5.1 to 3.7 | 5.7 to 3.9 | 7.0 to 4.7 | 9.0 to 4.7 |

Starting and joining a thread did not change beyond the noise, because the home CPU still does that. Messages and the kernel operations did not change in the code. They differ by up to 23 percent in both directions between the two versions, on RISC-V 64 mostly upwards, which three boots cannot tell from noise. An entry of a thread is 16 bytes larger, and one of a process 8 bytes smaller.

**Programs that share memory can wait for each other in it** (`BH_MEMORY_OP_WAIT` and `BH_MEMORY_OP_WAKE`, see [Shared Memory](../memory/shared-memory.md#waiting-for-each-other)). Until now they needed a message for that. One program changes a word and wakes the other, which answers in the same way. The program that measures is at home on CPU 1, and there is no earlier version to compare with. The message goes to a service on CPU 0. Median of three boots:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| Two programs, a word in shared memory, same CPU | 60 | 82 | 98 |
| The same, two CPUs | 87 | 116 | 159 |
| Two threads of one program, two CPUs | 89 | 132 | 156 |
| IPC round trip, service on another CPU | 123 | 157 | 217 |

A message still does more: it carries data, and it can carry a capability. On one CPU the way between programs costs more than between threads, because each switch loads another address space.

**Starting a program costs less** (`user_image_loader.c`, `bootstrap_launch.c`). Four things took time for no reason:

- A program for another CPU was created there, its launcher came back, and then went there a second time to start the first thread. Now the home CPU gets the program ready, and one request starts it.
- Every page of the program was cleared and then filled. Now each byte is written once, and all of a page before the program can reach it.
- ARM64 dropped the instruction caches of all CPUs for every page of code. Now it does so once for each program.
- The loader took 98 KB of memory to note what it had done, in case it has to undo it. A few entries on the stack are enough.

Three boots of each version, one version right after the other. The two columns of each target are for a program at home on CPU 0 and on CPU 1. The launcher runs on CPU 0.

| Operation | x86_64, CPU 0 | CPU 1 | ARM64, CPU 0 | CPU 1 | RISC-V 64, CPU 0 | CPU 1 |
|---|---:|---:|---:|---:|---:|---:|
| Start a program: until the call returns | 827 to 584 | 2,215 to 1,359 | 4,120 to 2,327 | 6,089 to 3,408 | 464 to 370 | 2,605 to 1,593 |
| Until its first message | 1,402 to 1,125 | 2,396 to 1,814 | 4,745 to 2,887 | 6,307 to 3,968 | 1,300 to 1,195 | 2,862 to 2,134 |
| Until it has ended and is reaped | 2,579 to 2,247 | 4,752 to 4,026 | 4,954 to 3,115 | 7,810 to 5,573 | 4,753 to 2,156 | 8,050 to 4,523 |

The other operations did not change beyond the noise. On x86_64 about 750 µs of the last row are spent on clearing the code pages of the ended program, because the emulator then discards what it had translated. A processor has no such cost.

A change that moved whole pages by words instead of bytes on x86_64 is not part of this. It did not make a program start faster, and sharing a capability with another CPU took up to 65 percent longer with it.

**Threads of a program use the other CPUs at once** (`sched_migrate.c`, see [Runqueue Design](scheduler/runqueue.md#1-what-the-kernel-does-itself)). A program may leave the choice of the CPU to the kernel, as all threads of the SDK do. Such threads used to run one after the other on the CPU of the program, while the others idled:

- A CPU told the others how many threads wait for it, without the one that runs. So a busy CPU looked like an idle one.
- A new thread could only move after it had run once.
- One CPU looked for an imbalance for all the others, and an idle CPU has no tick to do so.

Now a new thread starts where the fewest threads are, and every fourth tick a CPU gives away a thread that waits. The benchmark splits the same work into 48 parts, which one to four threads take from a common list. In milliseconds, with the median of three boots of each version, one version right after the other:

| Threads | x86_64, CPU 0 | CPU 1 | ARM64, CPU 0 | CPU 1 | RISC-V 64, CPU 0 | CPU 1 |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 31.3 to 32.5 | 30.8 to 32.7 | 33.9 to 35.4 | 33.5 to 35.1 | 31.1 to 30.4 | 29.1 to 30.0 |
| 2 | 31.2 to 17.9 | 31.7 to 17.5 | 34.4 to 19.9 | 35.0 to 19.5 | 27.2 to 16.3 | 30.0 to 17.0 |
| 3 | 31.8 to 13.0 | 30.8 to 12.7 | 34.1 to 14.8 | 34.7 to 14.3 | 31.0 to 12.6 | 31.1 to 12.5 |
| 4 | 31.6 to 10.8 | 32.0 to 10.5 | 34.8 to 14.9 | 35.9 to 12.8 | 31.2 to 10.7 | 32.6 to 10.8 |

It has a price on x86_64. Starting and joining a thread that has to stay on the CPU of its creator took 100 to 116 µs before and 116 to 139 µs after, in three pairs of runs. A message between two programs on CPU 0 took 70 to 85 µs before and 87 to 102 µs after. That does not come from one part of the change: without the choice of a CPU, or without the more frequent report of the load, most of it stayed. ARM64 and RISC-V 64 do not show it. It may be how the emulator places the code, but that has not been proven. The other operations did not change beyond the noise.

An idle system costs the same as before: 1.9 to 2.0 percent of a host CPU, against 2.0 to 2.1 without the change, measured on 2026-12-27 on x86_64. That was more than the 0.4 percent from when idle CPUs first stopped their tick, because the process manager asked the kernel ten times per second whether a program had ended. Now the kernel notifies it, and an idle system is at 0.4 percent again.

**A desktop on which nothing moves lets the CPUs sleep** ([ADR-049](../../adr/ADR-049-device-interrupts-wake-programs.md)). Percent of a host CPU over 20 seconds, 45 seconds after the start of `*_desktop_full_gui` with a keyboard and a tablet, measured on 2026-12-27:

| CPU type | Before | After |
|---|---:|---:|
| x86_64 | 21.4 | 2.0 |
| ARM64 | 21.3 | 2.4 |
| RISC-V 64 | 28.3 | 3.1 |

About three quarters came from windows and the display broker asking for input. Questions about the system took another 3.6 percent on x86_64, because each had to wait for the next look of the process manager.

**Short threads and threads that take turns stay on one CPU** (see [Runqueue Design](scheduler/runqueue.md#1-what-the-kernel-does-itself)). The change above also sent threads away that end at once, and a later one let more system calls run on every CPU, so that two threads that only wake each other kept to two CPUs. Both made short work slower, and nobody saw it at that time, because no benchmark run was compared with the one before. The Linux layer in microseconds, one boot of each version one after the other on 2026-12-28, four CPUs:

| Operation | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| Start a thread that ends at once, and join it | 685 to 139 | 974 to 246 | 1,026 to 186 |
| Two threads wake each other in turn (futex) | 93 to 27 | 135 to 33 | 144 to 54 |
| Four threads compute and make calls | 15,410 to 15,614 | 22,262 to 22,020 | 16,873 to 16,272 |

Long work still uses all CPUs. The native benchmark with 48 parts from above, in milliseconds, with the median of three boots of each version:

| Threads, program on CPU 0 | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| 1 | 42.6 to 42.0 | 47.8 to 48.3 | 47.2 to 46.8 |
| 2 | 22.6 to 22.7 | 26.8 to 26.6 | 25.0 to 25.0 |
| 3 | 16.6 to 16.4 | 19.9 to 20.2 | 18.3 to 18.1 |
| 4 | 14.0 to 13.2 | 17.1 to 17.3 | 15.9 to 15.1 |

A system call of a native program on x86_64 took 1.3 to 1.4 µs before and 1.5 µs after. That is how the emulator deals with the place of the code: the old version with 700 or 1,500 unused bytes in front of the same functions took 1.6 µs.

## Under Load

What an operation costs when other CPUs do the same, or when a program computes next to it. Median of three boots in microseconds, four CPUs, measured before interrupts let the running thread keep its turn (see the end of this section), before each CPU had its own stock of small objects, and before revokes stopped searching. In 40 of 203 cases the three boots differed by more than 20 percent, so only large differences count. The first row is the control: it uses nothing that CPUs share, and its medians show that four busy CPUs did not slow the host down.

| Operation (`kernel.load.*`) | CPUs doing it | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|---:|
| Compute | 1 | 3.0 | 3.6 | 3.5 | 3.6 | 3.0 |
| | 4 | 3.0 | 3.6 | 3.5 | 3.6 | 3.0 |
| Allocate and free 64 bytes | 1 | 0.5 | 0.5 | 0.8 | 0.5 | 1.4 |
| | 2 | 1.2 | 1.4 | 1.1 | 1.3 | 2.2 |
| | 4 | 2.5 | 3.5 | 3.6 | 4.3 | 6.0 |
| Allocate and free a page | 1 | 1.1 | 0.9 | 6.7 | 1.0 | 6.8 |
| | 4 | 1.4 | 1.3 | 6.7 | 1.4 | 7.5 |
| Yield | 1 | 3.6 | 10.4 | 8.8 | 9.8 | 9.6 |
| | 4 | 3.8 | 10.1 | 9.0 | 10.2 | 9.9 |
| Move a thread to the next CPU and back | 1 | 527 | 953 | 882 | 785 | 577 |
| | 4 | 779 | 1,920 | 1,608 | 1,306 | 972 |
| Share with the next CPU and revoke | 1 | 302 | 702 | 1,542 | 535 | 441 |
| | 4 | 309 | 950 | 1,501 | 543 | 472 |
| Share with CPU 0 and revoke | 1 | 352 | 687 | 1,355 | 588 | 478 |
| | 3 | 449 | 1,158 | 2,349 | 810 | 822 |
| Flush a page on all CPUs | 1 | 74 | 12 | 97 | 26 | - |
| | 4 | 129 | 62 | 93 | 51 | - |

| Operation, program on CPU 1, service on CPU 0 | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| IPC round trip, one client | 940 | 1,669 | 2,604 |
| Two clients of the same service | 1,244 | 2,423 | 3,271 |
| Three clients | 1,699 | 3,691 | 4,380 |
| Four clients | 2,221 | 4,314 | 5,939 |
| One client, and a program computes on the service's CPU | 12,046 | 14,119 | 14,035 |
| One client, and a program computes on the client's CPU | 11,010 | 13,212 | 14,430 |
| Call with a capability, away from home | 618 | 1,205 | 1,070 |
| The same, and a program computes on the home CPU | 643 | 1,079 | 1,151 |
| The same, and a program computes on the CPU it is away on | 726 | 1,024 | 1,138 |

**A message waits about 10 ms, one time slice, if a program computes on the same CPU.** Every interrupt from another CPU looked for the next thread, and that ended the turn of the running one even if no thread had become ready. Requests and answers between CPUs arrive as such interrupts. So a service or client that had just been woken lost its CPU to the computing program, which kept it for its whole slice. A trace of the thread switches shows this on both CPUs. This is fixed, see below.

**Small allocations got 4 to 9 times slower with four CPUs.** `kmalloc()` and `kfree()` took one lock for all CPUs (`g_slab_lock`). This is fixed, see below.

**One service answers clients one after the other.** Four clients wait 2.3 to 2.6 times as long as one, but together get 1.5 to 1.8 times as many answers.

**Moves, shares and revokes do not collapse.** They get up to 2 times slower if every CPU does them. None waits for ticks.

Two results say more about QEMU than about the kernel. A capability lookup costs up to 3 times more on CPUs 1 to 3 than on CPU 0, also when only one CPU looks up, so it is not contention, and the table above leaves it out. The reason is not known. On ARM64 the hardware flushes the TLBs of all CPUs, and the emulated flush took between 1 and 26 µs from boot to boot.

The kernel cases do not run beside a kernel thread that computes without yielding. Kernel threads are not preempted, so such a CPU would answer nobody and count as silent.

**The running thread now keeps its turn** (`sched_keeps_turn()`), unless a thread became ready, a command from another CPU was carried out, a tick was made up for, or the thread has to move. Both versions were measured in the same hour. The host was somewhat faster for the second, so smaller differences in other rows do not count.

| IPC round trip, one client | x86_64 | ARM64 | RISC-V 64 |
|---|---:|---:|---:|
| Nothing else runs | 940 to 949 | 1,669 to 1,205 | 2,604 to 2,028 |
| A program computes on the service's CPU | 12,046 to 1,720 | 14,119 to 2,332 | 14,035 to 2,942 |
| A program computes on the client's CPU | 11,010 to 1,587 | 13,212 to 1,820 | 14,430 to 2,716 |

**Each CPU keeps a stock of free objects** of up to 16 each of 32, 64, 128 and 256 bytes (`g_stock` in `slab.c`). It takes the lock only to fetch or return eight at once. An object goes into the stock of the CPU that frees it, so nobody waits for another CPU. Both versions were measured one right after the other:

| Allocate and free 64 bytes | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| One CPU | 0.5 to 0.5 | 0.5 to 0.6 | 0.7 to 0.8 | 0.5 to 0.5 | 1.2 to 1.3 |
| Two CPUs at once | 1.2 to 0.6 | 1.0 to 0.7 | 0.9 to 0.9 | 1.2 to 0.7 | 2.2 to 1.4 |
| Four CPUs at once | 2.5 to 0.6 | 3.4 to 0.9 | 3.5 to 0.9 | 4.2 to 0.8 | 5.3 to 1.5 |

The benchmark frees each object at once, which suits a stock best. Work that allocates more than eight objects in a row still takes the lock now and then. Objects of 512 bytes and more always do. If an allocator runs out of a size, up to 16 free objects on each other CPU cannot be used.

With several computing programs on one CPU, a woken thread still queues behind those that already wait. That is not measured.

**Capability tables grow, and a lookup goes straight to its slot** ([CSpace](capabilities/cspace.md)). A process starts with 4 KiB for its table instead of 16 KiB. This was done for room, not for speed. Measured one version right after the other:

| Operation | x86_64 | ARM64 | RISC-V 64 | ARM64 MMU-Lite | RISC-V 32 MPU |
|---|---:|---:|---:|---:|---:|
| Capability lookup of slot 16, four CPUs at once | 0.5 to 0.4 | 1.3 to 1.1 | 1.0 to 0.9 | 1.3 to 1.1 | 1.0 to 0.9 |
| Share on the same CPU | 0.6 to 0.7 | 0.6 to 0.8 | 0.8 to 0.9 | 0.6 to 0.9 | 3.3 to 2.1 |
| Revoke, one copy on the same CPU | 2.7 to 3.1 | 3.0 to 3.3 | 4.0 to 4.8 | 3.1 to 3.1 | 9.4 to 5.3 |

A share now checks first whether the table is full, which costs 0.1 to 0.3 µs on the 64-bit targets. The other operations differ no more than two runs of one version do.

## Compared With Linux

Linux 6.8 (Ubuntu 24.04, `mitigations=off`) and Bharat-OS on x86_64 with four CPUs, in the same emulator on the same host. Nothing here is hardware performance. It shows how much each kernel does for an operation.

| Operation | Linux | Bharat-OS |
|---|---:|---:|
| Simple system call | 0.7 µs | 1.6 µs |
| Message there and back between two programs, same CPU (a pipe in Linux, IPC here) | 116 to 122 µs | 108 to 111 µs |
| The same between two CPUs | 147 to 165 µs | 143 µs |
| Message there and back between two threads of one program, same CPU | 31 to 34 µs | not measured |
| The same between two CPUs | 145 to 151 µs | not measured |
| Move a thread to another CPU and back | 205 µs | 439 µs |
| Send and receive one message, away from home | not measured | 12 µs |
| Other system call that needs a capability, away from home | 0.7 µs, on any CPU | 504 µs |
| Emulator CPU time while the system is idle, of one host CPU | 0.3 % | 0.4 % (23.7 % before idle CPUs stopped their tick) |

Threads and programs were measured later, on 2026-12-27, on both systems:

| Operation | Linux | Bharat-OS |
|---|---:|---:|
| Start and join a thread, same CPU | 235 µs | 122 to 129 µs |
| The same, another CPU | 688 µs | 577 to 632 µs |
| Wake a thread and wait for its answer, same CPU | 19 µs | 20 to 23 µs |
| The same, another CPU | 149 µs | 88 to 90 µs |
| Start a program and wait for its end | 3,565 µs | 2,247 to 4,026 µs |
| Compute with 1 thread | 39.9 ms | 32.5 to 32.7 ms |
| The same work with 2 threads | 21.4 ms | 17.5 to 17.9 ms |
| With 3 threads | 15.3 ms | 12.7 to 13.0 ms |
| With 4 threads | 10.8 ms | 10.5 to 10.8 ms |

The work is not the same here either. The thread on Linux comes from the C library, which also makes its stack. The program on Linux is started with `posix_spawn()` from a file in memory, and the one here also reports to its launcher. The rows about computing show how well the threads use the CPUs, not how fast a program computes: both systems run the same code on the same processor. The rows about waking were measured again after threads stopped going home for it. Before that they were 28 to 30 and 408 to 451 µs.

A pipe and IPC with capabilities do not do the same work, so that comparison is rough. The thread move is measured in a program on Linux and in the kernel here. An idle Linux system took about 7 interrupts per second in total. Before the change every CPU here took 1,000 timer ticks per second, also when it had nothing to do. See [What an Idle CPU Does](scheduler/idle-cpus.md).

Stopping the tick made messages between CPUs slightly slower on RISC-V 32: a capability that is shared with another CPU costs 63 µs instead of 59, because the time now comes from the clock. On x86_64 the difference is within the noise of three boots.

An earlier version of this page said that a message on the same CPU takes almost four times as long as a pipe. That was wrong. The pipe connected two threads of one program, and the message two programs. A switch between programs changes the address space, which is expensive in this emulator. Between two programs, both take about the same time.

A message between two CPUs now takes about as long as a pipe. In this emulator, loading an address space is more expensive than on a processor, so real hardware may show a different ratio. A thread move still takes twice as long.

Calls away from home that use other capabilities or the address space still move the thread twice. Programs make them rarely compared with messages.

```bash
python3 tools/bench/run_linux_compare.py --kernel vmlinuz              # Linux
python3 tools/bench/run_linux_compare.py --idle-of <build directory>   # Bharat-OS, idle
```

Android, Windows and games have not been compared. That needs real hardware and a graphics driver.

## What Is Expensive, and Why

This section explains the baseline.

**A system call away from home costs about a thousand times one at home.** Nearly all of it is waiting, not work. A move takes several steps (ADR-016). The command that starts a step interrupts the other CPU, but the answer does not (`sched_remote_respond_cell()`), so the source finds it at its next tick. A trial that also sent an interrupt with the answer brought a system call away from 3,931 to 1,364 µs on x86_64 and from 4,134 to 1,834 µs on RISC-V 64. That is still about 400 times the cost at home.

**A revoke costs 50 to 300 times a share, even if the capability never left the CPU.** `cap_remote_revoke()` looks at every slot of every capability table on the CPU, four times, to find copies that came from elsewhere. A trial that skipped this when no entry below the revoked one had been shared with another CPU brought a local revoke from 60 to 3.1 µs on x86_64 and from 571 to 4.5 µs on RISC-V 64.

**IPC is slow because of revokes.** Each round trip creates and closes the capabilities for its reply. The same trial brought a round trip on one CPU from 497 to 199 µs on x86_64 and from 2,581 to 399 µs on RISC-V 64.

**Sharing, fetching and flushing between CPUs do not wait for ticks.** They cost about 75 to 135 µs.

The trials are not part of the kernel. They ran one or two boots each, one change at a time, only to test the explanation. They were not reviewed for correctness.

## Calls That Go Home in Practice

Counted in a desktop with mouse, keyboard and touch, and in the starts of eight Linux programs:

- Services and desktop programs make almost no capability call away from home: single ones in 30 seconds. Those that do go home come from the checks at the start, which place programs away on purpose. No other capability call was therefore given copies.
- Every new Linux thread went home at once, because its C library calls `set_robust_list` and `rt_sigprocmask` first. The kernel does not have the former, so the thread went there to be refused.
- A thread that goes home stays there until the scheduler moves it. A loop of such calls costs one move, so it looks cheap. Threads that also compute then share one CPU.

Eight Linux calls and all calls that do not exist now run where the thread is (`linux_runs_on_any_cpu()`). Four threads that each compute 1,000 times for a moment, with one call after each. Median of three boots in milliseconds, before and after:

| Call | x86_64 | ARM64 |
|---|---:|---:|
| `gettid` | 280 to 73 | 370 to 91 |
| `getpid` | 270 to 76 | 325 to 88 |
| `clock_gettime` | 294 to 87 | 400 to 102 |
| `rt_sigprocmask` | 291 to 89 | 378 to 113 |
| `sched_yield` | 298 to 70 | 363 to 159 |
| A call that does not exist | 277 to 71 | 358 to 93 |
| No call | 89 to 73 | 103 to 82 |

The last row did not change in the code and shows how far two versions lie apart. Creating a thread and waiting for its end, one after another, gained nothing: 711 to 832 µs on x86_64 and 1,062 to 1,081 µs on ARM64, with runs of the same version up to 1.6 times apart. The program that measured is not in the repository. RISC-V 64 and ARM32 use the same code and were not measured.

## Which Operations Get Which Path

| Operation | Recommendation | Order |
|---|---|---|
| Revoke of a capability that never left the CPU | **Local fast path**: walk only the entries below it. | Done |
| Steps of a thread move | Keep the protocol and send an interrupt with the answer | Done |
| Revoke with copies on other CPUs | Owner-directed, with lists of the copies that arrived on each CPU | Done |
| Interrupt from another CPU | Let the running thread keep its turn unless somebody else may have to run | Done |
| Small allocations | **Local fast path**: a stock for each CPU | Done |
| System calls that use nothing of the program's home, such as reading the clock and yielding, also those of Linux programs | Run them on the current CPU | Done |
| System calls that do not exist | Refuse them on the current CPU | Done |
| Sending and receiving messages | **Local fast path**: checked copies of endpoint capabilities on each CPU, which a revoke removes before it returns | Done |
| Waits and wake-ups of a program's threads | **Local fast path**: lists of the waiting threads, and checked copies of the process or memory capability | Done |
| Other system calls that use the program's capabilities or address space | Keep them at home. Sending the request home instead of the thread is worth a design only if a measured workload needs it. | Later |
| Share, fetch and TLB flush between CPUs | Keep owner-directed messages | None |
| Capability lookup, share on the same CPU, yield | Already local | None |

A program that often uses other capabilities belongs on its home CPU, and a client and the service it calls often belong on the same one.

## A Defect That the Benchmark Found

About one in four x86_64 boots of the benchmark ended in a kernel panic. The idle thread is switched out inside the interrupt that woke it. When it came back, the next interrupt could arrive before the first had ended and switch again. Under steady traffic between CPUs these piled up on the boot CPU's stack until it overwrote the page tables below it. An interrupt that finds the idle thread inside another one now leaves a note, and the first one serves it before it ends (`sched_idle_irq_end()`, tested by `host_test_sched_migration`).

## Not Measured

- More than four CPUs, and more programs than CPUs.
- Load on the real-time images from programs. Here only their kernel operations are measured. For the response of a real-time program beside others see [Measured response times](scheduler/realtime.md#measured-response-times).
- Real hardware.
- System calls and IPC on the real-time images, and anything on ARM32. So the start of threads and programs is measured from a program only on the three 64-bit targets with an MMU. On the real-time images only the kernel's part is.
- How much of its kernel stack a thread uses.
