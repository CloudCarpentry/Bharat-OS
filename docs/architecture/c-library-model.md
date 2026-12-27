---
title: C Libraries of Native, Linux and Android Programs
status: Active
owner: Userspace Architecture Team
last_updated: 2026-12-26
tags:
  - docs
  - architecture
  - libc
  - personalities
see_also:
  - docs/adr/009-sdk-libc-strategy.md
  - docs/architecture/personalities/linux-android-syscall-arch.md
---

# C Libraries of Native, Linux and Android Programs

Bharat-OS writes one C library, for its native programs. Linux and Android programs bring
their own, so the system owes them Linux system calls, not a C library.

| Programs | C library | Runs today |
| --- | --- | --- |
| Native | [bharatlibc](../../core/lib/bharatlibc/README.md) | On every architecture and memory model of the smoke targets |
| Linux | glibc or musl, from the program | A static program, also with threads, on x86_64, ARM64, ARM32 and RISC-V 64. No files or shared libraries |
| Android | Bionic, from the Android system files | No |

## Native

A program links `bharatc`, which brings `bharatlibc`. Do not add another `malloc`, `printf` or
`string.c` to a program. The check is `core/lib/include/libc_check.h` (`USER_INIT: LIBC_OK`,
`RT_PROGRAMS: LIBC`).

| Missing | It needs |
| --- | --- |
| Files, `stdin` | A native way to read, and a file service |
| Time of day | A clock other than the time since start |
| `_Thread_local`, `errno` for each thread | Thread data set up by the program loader |
| `threads.h`, `pthread` | Only library work, native threads exist |
| `math.h`, `strtod` | Only library work, or code from musl |
| `double` on 32-bit RISC-V without an MMU | A kernel that enables the floating point unit for programs |

## Linux

Three small programs were traced on Linux and their system calls compared with the x86_64 table
in `core/personalities/compat/linux/linux_syscall.c`. These calls are **not** in the table:

| Program | glibc, static | glibc, shared | musl 1.2, static |
| --- | --- | --- | --- |
| Allocates and prints | `rseq`, `set_robust_list` | also `pread64` | none |
| Reads a file | `rseq`, `set_robust_list` | also `pread64` | none |
| Starts a thread | also `clone3`, `madvise` | also `pread64` | none |

A call in the table need not work: `clone` only starts threads, and answers `ENOSYS` to `fork()`. glibc goes on without `rseq` and
`set_robust_list`, so `linux_hello` runs today. The same source built with
`musl-gcc -static-pie` was also run by hand in QEMU and passed on all four CPUs.

On ARM64 and RISC-V 64 the C libraries make the same calls under the generic numbers. A static
glibc program runs there too, on RISC-V 64 only if the library needs no vector instructions. ARM32 has a table of its own, with the old numbers, and runs one too. RISC-V 32 does not yet, see
[Running Linux Programs](personalities/linux/running-linux-programs.md#32-bit-cpus).

## Android

Bionic makes Linux system calls, so Android needs all of the above, and then
`/system/bin/linker64`, the property files under `/dev/__properties__/`, thread data from the
first instruction on, and Binder. No Bionic program has been tried.

## Order of work

1. A static musl program in the smoke check, next to `linux_hello`.
2. `clone3`. `clone` starts threads on all four CPUs.
3. Linux file calls and `mmap` of files on a file system.
4. A loader that starts `ld-musl`, then `ld-linux`.
5. ARM32, then RISC-V 32.
6. A Bionic command line program, then Binder.
