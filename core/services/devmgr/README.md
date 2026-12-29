# services/devmgr

## Purpose
Central userland device inventory and driver lifecycle policy service (`bharat.devmgr`). Mediates device registration, capability-authorized queries, driver bind/unbind confirmation, fault tracking, power lifecycle coordination, and safe removal strictly outside the kernel and outside direct hardware register access.

## Implemented Capabilities
- **Authenticated IPC Envelope Authorization**: Validates `bh_ipc_receive_envelope_v1_t` sender identity, capability type (`BHARAT_CAP_OBJ_DEVICE`), rights (`BH_CAP_RIGHT_QUERY`, `BH_CAP_RIGHT_WRITE`), owner principal, and object scope via `bharat_cap_validate()`. Ignores untrusted wire `header.capability_transfer` and `header.reply_endpoint` integers.
- **Generation-Tagged Device Inventory**: Bounded 64-entry registry recording bus/device/vendor/class identity, origin (`PHYSICAL` vs `SIMULATED`), capability flags, binding state, fault history, and per-slot monotonic generations.
- **Fail-Closed Driver & Power Backends**: `devmgr_driver_backend_ops_t` defaults to `NULL` (returning `BHARAT_IPC_STATUS_ERR_UNSUPPORTED`). Binding, unbinding, reset, suspend, and resume never simulate success without backend confirmation.
- **Lifecycle State Machine**: Enforces `DISCOVERED -> AVAILABLE -> BINDING -> BOUND -> SUSPENDING -> SUSPENDED -> RESUMING -> BOUND`, fault paths (`-> FAILED -> AVAILABLE`), and safe removal (`-> REMOVING -> REMOVED`) with unbind and authority revocation.

## Dependencies
- **May depend on:** `core/lib/ipc`, `core/lib/cap`, `core/lib/runtime`, `core/lib/namesvc`, `core/services/common/runtime`, `interface/include/bharat/uapi/devmgr/contract.h`.
- **Must not depend on:** kernel-private headers, direct MMIO/IRQ hardware access, or `core/drivers/` internals.

## Tests
- `core/services/devmgr/tests/test_devmgr_msg.c` (`devmgr_msg`): Direct handler unit tests.
- `quality/tests/host/test_devmgr.c` (`host_test_devmgr`): Native `core/lib/ipc` wire-path integration tests covering capability/envelope security, spoofing, exhaustion, fault injection, power transitions, capability release retries, and clean restarts.

## Status
`PARTIAL` (see `interface/contracts/implementation_maturity.json`). Host unit and native IPC integration tests pass; production hardware driver backends and QEMU runtime boot qualification remain pending.
