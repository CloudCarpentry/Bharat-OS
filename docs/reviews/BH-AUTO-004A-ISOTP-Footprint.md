# BH-AUTO-004A ISO-TP Footprint and Performance Evidence

## Executed evidence

| Item | Observed result |
|---|---|
| Host test binary | GCC C11 freestanding compile, `test_isotp passed` |
| Sanitizers | ASan/UBSan build passed with `test_isotp passed` |
| Demo | Complete reconstructed response length 49; timeout and malformed-frame paths reported |
| Session structure | 232 bytes on x86_64 GCC |
| Config structure | 48 bytes on x86_64 GCC |
| Existing `can_frame_t` | 88 bytes on x86_64 GCC, unchanged |
| Library text size | 6426 bytes |
| Library readonly size | 0 bytes reported for the standalone object |
| Library BSS/data size | 0 bytes |
| Caller receive buffer | Up to 4095 bytes |
| Caller transmit buffer | Caller-owned; no library copy beyond per-frame 7-byte or 6-byte staging |
| Host test elapsed | 0.004 seconds for the deterministic suite |

The standalone object was compiled with GCC 13-class x86-64 `-std=c11 -ffreestanding -fno-builtin -O0`. Object sizes vary with compiler and optimization. No dynamic allocation or global mutable session state is present.

## Cross-architecture compile evidence

| Architecture | Toolchain | Status |
|---|---|---|
| x86_64 | `gcc`, `x86_64-linux-gnu-gcc` | Compiled and executed host test/demo |
| ARM64 | Cross compiler not installed | BLOCKED |
| ARM32 | Cross compiler not installed | BLOCKED |
| RISC-V 64 | Cross compiler not installed | BLOCKED |
| RISC-V 32 | Cross compiler not installed | BLOCKED |

## Representative cost

- Segmentation is bounded by 4095/7 plus First-Frame overhead; worst-case Classical CAN segmentation is 586 frames.
- Reassembly copies at most 4095 bytes into the caller buffer and at most 7 payload bytes per frame.
- Random malformed-input loop executes 10,000 generated frames.
- Sequence rollover is exercised over 409-byte and long-message multi-frame paths.
