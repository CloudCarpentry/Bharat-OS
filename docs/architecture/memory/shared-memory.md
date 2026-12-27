---
title: Shared Memory Between Programs
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - memory
see_also:
  - memory-limits.md
  - demand-paging.md
  - vm-authority-path.md
  - ../kernel/capabilities/cspace.md
---
# Shared Memory Between Programs

Two or more programs can map the same memory, on the same CPU or on different ones, with an MMU, MMU-Lite or an MPU. A capability decides who may use it, and closing that capability ends the access. The service `vm_manager` is not needed.

This has run in QEMU only. No real hardware has been used.

## How a program uses it

The functions are in `core/lib/vm/include/bharat/vm/memory.h`.

1. The sharer creates the memory (`bh_shared_create()`) and maps it (`bh_shared_map()`).
2. For each receiver it derives a capability (`bh_shared_derive()`), writable or read-only, and sends it with a message (`bh_shared_send()`).
3. The receiver maps the memory into its own address space (`bh_shared_map()`).
4. To end the access of one receiver, the sharer closes the capability it derived for it (`bh_shared_close()`). Closing the first capability ends every access.

The programs agree between themselves on who writes when. The kernel does not order their accesses, so use atomic operations with acquire and release.

## Waiting for each other

A program can sleep until another one has changed a word in the memory (`bh_shared_wait()`), and wake those that wait for it (`bh_shared_wake()`). The programs may be on different CPUs.

- **Each program names the word by its own capability** and the position of the word in the memory. Addresses would not do, because each program may map the memory elsewhere. A mapping is not even needed.
- **Waiting needs the right to map the memory. Waking needs a capability that is not read-only**, because it changes something for others.
- **The wait ends with the right to it.** When the capability is closed, by the program itself or by the one that shared the memory, a thread that waits through it returns with an error before the memory can be used for anything else. It does not matter on which CPU it waits.
- **No wake-up is lost.** Change the word first, then wake. `bh_shared_wait()` gets the value that the program has seen, and returns at once if the word has another one.
- **Look at the word again after every return.** The wait may also end because time has run out, or for no visible reason.
- Threads that wait here are not found by `bh_thread_wake()`, nor the other way round. Within one program use [the functions for threads](../kernel/tasks-threads/program-threads.md#waiting-and-waking), which need no shared memory.

The kernel does not know which program will wake the word. If that program ends, the others wait on, so set a time limit where that matters.

## What the kernel guarantees

- **Access ends before the call returns.** When `bh_shared_close()` returns 0, no CPU can use the mappings that came from the capability. A program that touches the memory afterwards is ended like after any other fault. If a CPU does not answer in time, the call fails, the memory is not reused, and the call can be repeated.
- **Read-only stays read-only.** A capability derived with `BH_MEMORY_DERIVE_READ_ONLY` cannot be mapped writable. Its copies, on every CPU, are read-only too, and `PROTECT` cannot make a mapping writable. The kernel does not write to such a mapping for the program either.
- **Memory is freed once.** It goes back with the last capability to it, and is cleared before a program gets it.
- **The end of the sharer.** What a program shared with a program on another CPU ends with the sharer. A program on the same CPU keeps the access until its own capability is closed, or it ends.

## How it works

| Step | Kernel operation |
| --- | --- |
| Create | `BH_MEMORY_OP_CREATE` on the program's own process capability |
| Derive | `BH_MEMORY_OP_DERIVE` on the memory capability. It makes a child in the same capability table. The read-only mark is in the entry's `flags`, which every copy inherits |
| Send | `ENDPOINT_SEND` with the capability. The receiver's CPU gets its own entry and asks the sender's CPU for it over the mk fabric |
| Map | `BH_VM_OP_PROCESS_MAP` on the receiver's own process capability |
| Wait, wake | `BH_MEMORY_OP_WAIT` and `BH_MEMORY_OP_WAKE` on the memory capability, on the CPU where the thread is. The word is known by its physical address, and the kernel reads it without the program's mapping |
| End | Closing revokes the children on every CPU. Each mapping is removed by the CPU that owns the address space |

A thread that waits is on the CPU that has the entry through which it waits, or a [working copy](../kernel/capabilities/distributed-capability-consistency.md#working-copies) of it. The CPU that takes this entry away wakes the thread, and only then gives up the reference to the memory. So no waiting thread needs a reference of its own.

After a mapping is removed, the CPUs that still have it loaded must drop it:

- **MMU and MMU-Lite**: the TLB flush of the architecture.
- **MPU**: there is no TLB, but another CPU can have the region in its registers, when a program computes away from its home CPU. `prot_domain_unmap_region()` and `prot_domain_protect_region()` interrupt that CPU, which loads the regions again, and wait for it (at most 30 ms).

## MPU builds

An MPU does not translate addresses, which leads to these limits:

- The memory has one address, the same in every program. `BH_VM_OP_PROCESS_MAP` returns it, so always use the address that `bh_shared_map()` gives.
- It comes from the RAM for programs (1 MiB in total), in blocks of 64, 128 or 256 KiB. A program that creates much memory leaves less for the others, up to its own limit (at most half of this RAM).
- Each mapping takes a protection region of the CPU. There are few of them, usually 16, and the kernel and the image and stack of the program need some.
- On RISC-V the length of a mapping must be a power of two, and its offset a multiple of that.

## Not done

- One object has at most 256 KiB. How much memory a program may create in total is limited, see [memory-limits.md](memory-limits.md).
- No names: a program can only get the memory from another program that sends it.
- Only memory from `bh_shared_create()` has words to wait for, not that of a device or of the screen.
- No lock that survives the end of a program that holds it.
- Linux and Android programs cannot use it yet (`shm_open`, `memfd`, `ashmem`).

## Evidence

`core/lib/include/shared_memory_check.h` holds both sides of the check. `init` (`USER_INIT: SHARED_MEMORY_OK`) and `rt-supervisor` (`RT_PROGRAMS: SHARED_MEMORY`) run it in every headless QEMU target, with the other program on each CPU in turn. The programs exchange data in the memory, wait for each other in it, the receiver tries to write through a read-only capability, and the sharer takes the memory back while the other program writes to it without a pause. With more than one CPU, that program is moved away from its home CPU first, if the CPU placement allows it. The check then expects that nothing was written after the call returned, and that the kernel ended the program.

The sharer also takes the memory back from a thread that waits in the kernel without a time limit, away from its home CPU.

Host tests: `test_capability_ownership`, `test_cap_copies`, `host_test_sched_migration`, `test_vm_capability`, `host_test_prot_domain_truth`, `host_test_mpu_user_window`.
