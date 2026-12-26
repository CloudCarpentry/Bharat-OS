# BharatLibC Architecture

BharatLibC is the standard library of native Bharat-OS programs. Its features come from a profile, and it depends on nothing of the system but the public UAPI headers.

## Core Design Principles

1. **Strict Isolation**: BharatLibC relies only on stable, versioned public UAPI headers. It never touches kernel-private headers, HAL headers, or device-specific details.
2. **Profile-Driven Configuration**: Feature sets, sizes, and behaviors are selected via high-level presets (profiles) rather than arbitrary compiler flags.
3. **Backend Abstraction**: Platform-specific system calls and environment operations are accessed via a well-defined backend dispatch layer (`bh_bsys_backend_ops_t`).
4. **No Hidden State**: Avoids lazy global state, unsafe fallbacks, and non-deterministic locks, making it suitable for RT/MPU and safety-critical profiles.

## Parts

| Directory | Contents |
| --- | --- |
| `src/core` | Strings, `errno`, `ctype.h`, `assert`, memory operations |
| `src/stdlib` | Numbers, sorting, `exit` and `atexit` |
| `src/stdio` | `printf` and the two console streams |
| `src/heap` | `malloc` and the fixed arena |
| `src/posix` | `read`, `write`, clock and sleep over the backend |
| `src/backends/bharat` | The native system calls |
| `src/backends/host` | The same operations on Linux, for tests only |

## Start and end of a program

`crt0.c` calls `bh_libc_start()` before `main` and `bh_libc_finish()` after it. A program with
its own `_start` calls `bh_libc_start()` itself before it uses `malloc` or more threads.

The kernel ends a program when its first thread ends. So:

- `exit()` in the first thread runs the functions of `atexit()` and ends the program.
- `exit()` in another thread runs those functions and ends **only that thread**. There is no
  system call yet that ends a whole program from another thread.
- `abort()` ends the whole program from any thread, with a fault. `assert` and `free` with a
  wrong pointer use it.
- The parent of a program does not learn the exit status.

## Memory

`malloc` asks the backend for regions and divides them. Freed memory that is next to other free
memory joins it. `free` ends the program when the pointer did not come from `malloc` or
was freed before, as far as the block shows it. A size that overflows gives a null pointer and
`ENOMEM`. A profile with `dynamic_allocation: OFF` has only the fixed arena.

`malloc`, `printf` and `atexit` can be used from several threads. `errno` is one variable for
the program, because the loader sets up no `_Thread_local` data yet.

## Floating point

`printf` prints the exact decimal value with integer arithmetic. A 32-bit RISC-V kernel without
an MMU does not enable the floating point unit for programs. There, a program that uses
`double` ends with an illegal instruction; `printf` without `%f`, `%e` or `%g` works.

## Memory operation selection

The standard copy, move, set, and compare functions start on a byte-only local
implementation. During CRT startup, `bh_libc_memops_init()` may publish exactly
one validated CPU-feature descriptor containing the feature intersection for
every CPU on which the process can run. The resolver then freezes a lib-local
GPR or x86 ERMS table. It never calls HAL and performs no feature test in the
steady-state implementations. Invalid and repeated initialization leaves the
previous safe selection unchanged.

## POSIX Is a Portability Layer

POSIX support is a source-level API and semantics layer in BharatLibC/libposix. It
is not a kernel personality and does not define a second raw syscall-number
namespace. Linux binary ABI compatibility remains a separate compatibility
personality.

The required translation path is:

```text
POSIX source API
      -> BharatLibC / libposix
      -> Bharat native API
      -> native syscall / service IPC
```

The library owns POSIX headers, `errno`, threading semantics, and the file
descriptor projection. Kernel and service interfaces remain capability-oriented
and expose Bharat-native mechanisms rather than POSIX policy.

## POSIX MVP Stages

The authoritative subset inventory is `contracts/posix_subset_v1.yaml`. Its
`implemented` list records implementation truth; its staged `functions` list is
a roadmap, not a support claim.

1. **Libc foundation:** `read`, `write`, `close`, `open`/`openat`, `lseek`,
   `fstat`, `isatty`, `clock_gettime`, `nanosleep`, and `getpid`.
2. **Memory/process:** `mmap`, `munmap`, `mprotect`, optional `brk`/`sbrk` where
   a profile requires them, and `_exit`.
3. **Threading:** thread create/join, mutexes, condition variables, and TLS.
4. **Sockets:** only after the network service ABI is stable.
