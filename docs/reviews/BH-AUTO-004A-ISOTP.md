# BH-AUTO-004A — ISO-TP Classical CAN Transport Review

## Implemented

- Normal-addressing, Classical CAN single and multi-frame transport.
- Single Frame, First Frame, Consecutive Frame and Flow Control encoding/decoding.
- Bounded caller-owned receive and transmit buffers.
- Configurable block size, STmin, receive/transmit timeout, wait limit and message limit.
- Sequence rollover, receive and transmit state isolation, reset/cancel and explicit errors.
- Backpressure-safe frame submission: session state advances only after `BH_OK`.

## Supported subset

- Standard and extended CAN identifiers are supported.
- CAN FD, ISO-TP extended addressing and larger-length protocol extensions are deferred.
- Maximum Classical CAN payload length is 4095 bytes.
- One session owns one transmit and one receive CAN identifier pair.
- STmin is represented in microseconds: 0-127 ms and 100-900 us encodings that are exact multiples of 100 us.

## Protocol authority

The implementation follows the ISO 15765-2 Classical CAN frame layouts and timeout/block/separation behavior. This is a bounded implementation, not an ISO conformity claim.

## Untested / Blocked

- Hardware controller and physical-bus qualification require external CAN hardware and are not part of this change.
- Cross-compiler evidence is recorded separately for toolchains available on the host.
- Host tests execute on x86_64 GCC. ARM64, ARM32, RISC-V 64 and RISC-V 32 cross-compilers are unavailable and marked BLOCKED.

## Deferred

- CAN FD ISO-TP
- ISO-TP extended addressing
- Lengths larger than 4095 bytes
- UDS services and diagnostic security behavior
