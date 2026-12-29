# BH-AUTO-004B — Freestanding UDS Diagnostic Library

## Implemented

- Transport-independent UDS-style request/response dispatcher.
- `ReadDataByIdentifier` service `0x22` for registered read-only identifiers.
- Single and bounded multi-DID requests.
- `ReadDTCInformation` subfunction `0x02` with synthetic DTC records.
- Positive responses and negative response encoding.
- Caller-owned DID and DTC registries.
- Duplicate DID and full-registry rejection.
- Explicit diagnostic error, transport error, and registry status separation.
- Big-endian DID and DTC encoding.
- Deterministic DTC ordering by numeric identifier.

## Supported subset

- `0x22` supports multiple explicitly registered identifiers.
- `0x19/0x02` reports synthetic DTCs matching a status mask.
- Negative responses encode NRC `0x10`, `0x11`, `0x12`, `0x13`, `0x31`, and `0x14`.
- Device data is callback-owned and not embedded in the generic library.
- Implemented according to the bounded subset described here, not as complete ISO 14229 conformity.

## Protocol authority

ISO 14229-1 / Unified Diagnostic Services conventions are used for service IDs and response/negative-response framing. This implementation does not claim complete ISO 14229 interoperability or conformity.

## Deferred

- Diagnostic session control.
- Security access and seed/key.
- ECU reset.
- Fault clearing.
- Input/output control.
- Routine control.
- Firmware programming.
- Authentication, DID permissions beyond registered read-only callbacks.
- Physical actuation and real-vehicle access.

## Validation distinction

- Host simulation: executed deterministic tests and the simulated BMS ECU.
- Cross-compilation: separate toolchain evidence.
- Native runtime verification: host executable evidence only.
- Physical-hardware testing: not performed.
