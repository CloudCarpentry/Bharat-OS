---
title: Executable Images
status: Accepted
owner: Documentation Working Group
last_updated: 2026-12-28
tags:
  - docs
  - adr
see_also:
  - ADR-051-copies-of-programs.md
  - ../architecture/personalities/linux/running-linux-programs.md
date: 2026-12-28
---
# Context

A program such as a shell must be able to start another one. `execve()` names it by a path, but the kernel has no files,
and a path is no authority: a Linux program must not reach every program of the boot image. Native programs start images
too, and copied the bytes into each request.

# Decision

1. **An executable image is a kernel object** (`process/executable_image.h`): the bytes of one program, checked when it is
   made, which nobody can read or change afterwards. It comes from a module of the boot image, which is used in place, or
   from the memory of the caller, which is copied and charged to the caller.
2. **A capability stands for it,** of the type `CAP_TYPE_EXECUTABLE`, with the rights to execute it (`EXECUTE`) and to pass
   it on (`DELEGATE`). The kernel has no list of programs, and no name leads to an image.
3. **Three native operations** use it: `CREATE_EXECUTABLE` (49), `OFFER_EXECUTABLE` (50) and `START_EXECUTABLE` (51). The
   first and the third need the authority to launch programs, the second the capability to a program that has not
   started. Their numbers and layouts were reviewed before they were built and are permanent.
4. **What a path means is a matter of the personality.** The kernel gives the offer to the hook `offer_executable` of
   `personality_ops_t`. The Linux layer keeps absolute paths, and `execve()` finds only those. Native programs have no
   such hook, so an offer to them is refused.
5. **The receiver gets `EXECUTE` only.** It cannot pass the image on. A program made by `fork()` gets a capability of its
   own, derived from the lender's (`cap_table_inherit()`), one by one. The table of the parent is never copied.
6. **Closing the launcher's capability ends every right that came from it.** Programs that run already go on, because they
   have their own memory.
7. **A program can be replaced** (`process/process_replace.h`). The kernel loads the new one beside the old one, which goes
   on unchanged if that fails. It then ends the other threads, changes the address space, and starts the new program in a
   new thread with clean registers. The old memory is freed when no CPU uses it any more.
8. **Without address translation a program cannot be replaced.** On an MPU build, images are for starting native programs.
9. **Limits depend on the build** (`process/process_limits.h`). They are no interface.

| | Full MMU | MMU-Lite | MPU |
|---|---|---|---|
| Largest image from memory | 8 MiB | 2 MiB | 1 MiB |
| Paths of one program | 64 | 16 | none |
| Programs of one CPU | 128 | 32 | 32 |
| Threads of one CPU, with those of the kernel | 256 | 128 | 128 |

# Consequences

- A launcher decides which programs a Linux program can start, and can take each back at any time.
- An image is in one piece, so the largest block of the page allocator (8 MiB) is the most that is possible today.
- Every start copies all pages of the image, also those that nobody writes. Copy-on-write (ADR-054) shares pages only between a program and its copies.
- While a program is replaced, it needs the memory of both programs within its limit.
- `fork()` sends one message for each offer if the launcher has another home CPU, because the new capability has to be known
  where the lender's is.
- The larger tables of a full-MMU build take about 260 KiB more of kernel memory for each CPU.
- `CREATE_IMAGE` and `LAUNCH` stay as they are.
