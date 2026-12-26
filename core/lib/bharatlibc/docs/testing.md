# Testing BharatLibC

BharatLibC maintains a strict quality and test requirement suite.

## Execution and Sanitizers

All unit tests are compiled on the host and must run cleanly with:
- AddressSanitizer (ASan)
- UndefinedBehaviorSanitizer (UBSan)

## Mandatory Verification Tests

1. `test_public_header_self_containment`: Validates that each public header compiles successfully on its own without assuming pre-requisite include state.
2. `test_no_private_kernel_headers`: Scans output dependency files (`.d`) or compilation graphs to verify that no kernel-private headers are included.
3. `test_standalone_relocation`: Relocates the whole project structure to an isolated directory and ensures it compiles, installs, and links correctly against a clean test consumer.
4. `test_printf`, `test_string`, `test_stdlib`: compare each result with the C library of the build machine.
5. `test_malloc`, `test_stdio`: random sequences, exhaustion, overflow, wrong pointers, several threads.
6. `test_native_backend`: the system calls of the native backend against a small model of the kernel.

## In QEMU

`core/lib/include/libc_check.h` runs in a real program on every CPU of every smoke target.
`init` reports `USER_INIT: LIBC_OK`, and the supervisor of a target without an MMU reports
`RT_PROGRAMS: LIBC`.
