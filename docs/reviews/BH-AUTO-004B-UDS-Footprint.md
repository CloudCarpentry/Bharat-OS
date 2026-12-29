# BH-AUTO-004B UDS Footprint and Performance Evidence

## Development build

Run the host suite with GCC C11 `-ffreestanding -fno-builtin -Wall -Wextra -Werror`.

## Measured object footprint

| Item | Evidence |
|---|---|
| UDS context | 16 bytes on x86_64 GCC |
| DID registry entry | 24 bytes on x86_64 GCC |
| DTC registry entry | 8 bytes on x86_64 GCC |
| DID registry storage | `capacity * 24` bytes plus 16-byte registry header |
| DTC registry storage | `capacity * 8` bytes plus 16-byte registry header |
| Response buffer | Caller supplied; capacity is runtime validated |
| Static mutable data | No global mutable UDS state |
| Optimized UDS text | 2028 bytes |
| Optimized UDS readonly data | 0 bytes reported |
| Optimized UDS data/BSS | 0 bytes |
| Debug UDS text | 3017 bytes; debug sections add 6822 bytes in the object |

## Lookup and processing cost

- DID lookup: bounded linear scan over the caller-provided registry count.
- DID multi-ID processing: one scan and callback per requested identifier.
- DTC reporting: linear scan over the DTC registry and one bounded response append per match.
- Execution paths contain no dynamic memory operations and no unbounded loops.

## Cross-compiler status

| Scope | Status |
|---|---|
| x86_64 GCC | Executed host tests and demo |
| ARM64 GCC | BLOCKED: `aarch64-linux-gnu-gcc` unavailable |
| ARM32 GCC | BLOCKED: `arm-linux-gnueabihf-gcc` unavailable |
| RISC-V 64 GCC | BLOCKED: `riscv64-linux-gnu-gcc` unavailable |
| RISC-V 32 GCC | BLOCKED: `riscv32-unknown-elf-gcc` unavailable |
| CMake | BLOCKED: unavailable in the host environment |
| Five-target QEMU matrix | BLOCKED: required `qemu-system-*` executables unavailable |
