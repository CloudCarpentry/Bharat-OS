# BharatLibC Porting Guide

Porting BharatLibC to a new processor architecture or hardware platform requires two major tasks:

## 1. CRT (C Runtime Initialization) & Architecture Support
- The start code of a program is `core/lib/runtime/src/crt0.c`. It calls `bh_libc_start()` and `bh_libc_finish()`.
- The memory functions work on every architecture. Faster ones are chosen in `src/core/memory_arch.c`.
- A 32-bit CPU without a divide instruction needs the helpers in `core/lib/runtime/src/divide.c`.

## 2. Implementing the BSys Backend
- Define an implementation of the `bh_bsys_backend_ops_t` interface.
- Provide functions for `write`, `read`, `clock_gettime`, `sleep_until`, `heap_region`, and `process_exit`.
- If a system call or device capability is absent, return `K_ERR_UNSUPPORTED` rather than simulating false successes.
