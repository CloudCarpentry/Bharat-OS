---
title: Shared Memory Between Programs
status: Implemented
owner: Kernel Working Group
last_updated: 2026-12-26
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
| End | Closing revokes the children on every CPU. Each mapping is removed by the CPU that owns the address space |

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
- No way to wait for a change in the memory, other than a message.
- Linux and Android programs cannot use it yet (`shm_open`, `memfd`, `ashmem`).

## Evidence

`core/lib/include/shared_memory_check.h` holds both sides of the check. `init` (`USER_INIT: SHARED_MEMORY_OK`) and `rt-supervisor` (`RT_PROGRAMS: SHARED_MEMORY`) run it in every headless QEMU target, with the other program on each CPU in turn. The programs exchange data in the memory, the receiver tries to write through a read-only capability, and the sharer takes the memory back while the other program writes to it without a pause. With more than one CPU, that program is moved away from its home CPU first, if the CPU placement allows it. The check then expects that nothing was written after the call returned, and that the kernel ended the program.

Host tests: `test_capability_ownership`, `test_vm_capability`, `host_test_prot_domain_truth`, `host_test_mpu_user_window`.
