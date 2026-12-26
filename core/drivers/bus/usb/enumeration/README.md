# Controller-Independent USB Enumeration and Virtual HCD (BH-USB-002 / BH-USB-002R)

Status: implemented as standalone freestanding C11 libraries plus a host-only
virtual host controller and CTest suite. Builds directly on `BH-USB-P0-001`
(`core/drivers/bus/usb/descriptor/`, kept read-only) and hardens enumeration
for future interrupt-driven and asynchronous DMA-backed controllers
(`BH-USB-002R`).

## Architecture and component responsibilities

| Component | Files | Responsibility |
|---|---|---|
| Transport contract | `usb_transport.h` | Status codes, speeds, port status, control request/completion, transport, recovery and clock vtables. Defines the cancellation and quiescence contract. |
| Control codec | `usb_control.h`, `.c` | Little-endian setup packet encode/decode and standard USB 2.0 Chapter 9 request builders; status strings. |
| Address pool | `usb_address_pool.h`, `.c` | Bounded `1..127` address ownership with `assigned`, `retiring` and `quarantined` states; address `0` serialization. |
| Device record | `usb_device.h` | Lifecycle states, failure reasons, per-device bounded buffers, resource-profile macros and compile-time validation. |
| Enumeration engine | `usb_enum.h`, `.c` | Event-driven enumeration state machine, speed-aware descriptor checks, cancellation/cleanup/recovery escalation, stale-completion rejection. |
| Virtual HCD | `../simulation/` | Deterministic host-only transport with injected monotonic clock and fault injection. Not hardware support. |
| Tests | `quality/tests/usb_enumeration/` | 18 standalone CTest executables (existing 8 plus 10 new hardening/profile tests). |

## Specification references

- USB 2.0 Specification: Chapter 7 (Electrical, reset/suspend timing), Chapter 9
  (device framework, descriptor formats, `SET_ADDRESS`, default address 0 and
  bus address assignment 9.4.6, port states and reset signaling).
- USB 2.0 sections 5.6.3 / 5.7.3 / 5.8.3 for speed-dependent endpoint limits.
- `usb_transport.h` local contract for asynchronous completion, cancellation,
  and recovery quiescence proofs.

## Public internal APIs

- `bh_usb_enum_init()`, `bh_usb_enum_on_port_attach()`,
  `bh_usb_enum_on_port_detach()`, `bh_usb_enum_on_completion()`,
  `bh_usb_enum_tick()`, `bh_usb_enum_reclaim_quarantined()`,
  `bh_usb_enum_get_device()`.
- `bh_usb_enum_default_config()`; caller owns the `bh_usb_enumerator_t`.
- `bh_usb_validate_device_for_speed()`, `bh_usb_validate_config_for_speed()`.
- Address pool: `bh_usb_address_pool_init()`,
  `bh_usb_address_pool_acquire_default()`, `release_default()`,
  `default_busy()`, `alloc()`, `mark_retiring()`, `unretire()`,
  `mark_quarantined()`, `release()`, `reclaim_quarantined()`,
  `is_allocated()`, `is_retiring()`, `is_quarantined()`, `active_count()`.
- Transport vtables: required `reset_port`, `port_status`, `submit_control`,
  `cancel_transfer`; optional `port_recover`, `controller_recover` (NULL means
  the backend cannot prove that level of quiescence).
- Status/error introspection: `bh_usb_dev_state_string()`,
  `bh_usb_fail_reason_string()`, `bh_usb_status_string()`,
  `bh_usb_speed_string()`; counters on `bh_usb_enumerator_t`.

## Lifecycle state machine

```
DISCONNECTED -> ATTACHED -> DEBOUNCE
  -> [acquire default address 0 ownership BEFORE reset]
  -> RESET_ASSERT -> RESET_RECOVERY -> DEFAULT_ADDR
  -> GET_DEVICE_DESC_SHORT -> SET_ADDRESS -> SET_ADDRESS_SETTLE
  -> GET_DEVICE_DESC_FULL -> GET_CONFIG_HEADER -> GET_CONFIG_FULL
  -> VALIDATE_DESCRIPTORS -> SELECT_CONFIG -> SET_CONFIGURATION -> CONFIGURED

DEBOUNCE (default address busy) -> DEFAULT_ADDR_WAIT --(acquire)--> RESET_ASSERT
                            \--(wait timeout)--> FAILED(TIMEOUT)

SET_ADDRESS completion lost/error -> SET_ADDRESS_UNCERTAIN
  -> port recovery OK -> fresh DEBOUNCE with new generation
  -> controller recovery OK -> fresh DEBOUNCE with new generation
  -> recovery failed -> QUARANTINED (resources retained)

Any failure with in-flight transfer:
  cancel_transfer() == BH_USB_OK           -> immediate confirmed cleanup
  cancel_transfer() == BH_USB_IN_PROGRESS  -> CLEANUP_WAIT (bounded deadline)
  any other cancel result (NOT_FOUND, IO,
  BAD_STATE, CONTROLLER, ...)              -> CLEANUP_WAIT, resources retained
CLEANUP_WAIT -> retry cancel (bounded) -> port recovery -> controller recovery
             -> QUARANTINED when quiescence is not confirmed
```

`BH_USB_DEV_QUARANTINED` is terminal and degraded. Resources (slot, default
address ownership, retiring/quarantined address, transfer id, scratch buffer)
stay reserved until `bh_usb_enum_reclaim_quarantined()` proves quiescence via
port recovery, controller recovery (or reset isolation when those hooks are
absent). `FAILED` with `quarantined == true` is used for a reset failure before
`SET_ADDRESS` where only default-address ownership is retained.

## Resource ownership and memory lifetime

- All storage is caller-owned; there is no heap allocation, no global mutable
  state, no floating point, no unaligned casts, and no architecture-specific
  assumptions.
- Scratch buffer is per device (`BH_USB_ENUM_CONFIG_BUF_SIZE`) and is never
  shared while a transfer owns it.
- Transaction ids are monotonic non-zero `uint64_t` cookies; device generation
  tags are monotonic non-zero `uint64_t` values. Both skip zero on rollover.
  A completion must match the active port, transaction id, device generation,
  derived target address, and lifecycle state. Generation is never reset for an
  enumerator instance, so a completion from an old device cannot match a new
  one. Wraparound of a transaction id within the same generation and identical
  state after `2^64` transfers is mitigated by generation changes on every
  reattach/recovery and is documented as a theoretical boundary for hardware
  implementations (use a wider cookie if needed).
- Controller instance binding is by the enumerator's immutable
  `transport`/`transport_ctx` pair; completions must be routed to the owning
  enumerator instance.

## Failure-handling behavior (BH-USB-002R)

- **Default address 0**: ownership is acquired before reset assertion and
  released only after `SET_ADDRESS` completes successfully, after confirmed
  device isolation/reset, or after physical removal with quiescence confirmed.
  Waiting ports use `DEFAULT_ADDR_WAIT` with a bounded monotonic deadline
  (`default_addr_wait_ns`).
- **Cancellation**: only `BH_USB_OK` proves quiescence. `IN_PROGRESS` waits
  (bounded by `cleanup_timeout_ns`). `NOT_FOUND`, `NO_DEVICE`, `BAD_STATE`,
  `CONTROLLER` and other errors keep buffers/addresses/slots reserved and
  escalate to port then controller recovery. If recovery cannot be confirmed,
  the device enters `QUARANTINED`.
- **Bounded cleanup**: monotonic deadlines only; no busy loops, wall-clock
  sleeps or unbounded polling. Retry counts are bounded by `max_cancel_retries`
  and `max_recovery_retries`. Escalation order is cancel retry -> port recovery
  -> controller recovery -> quarantine.
- **Addresses**: an assigned address is not freed merely because the software
  state became `FAILED`. On failure the port is reset to isolate the device; if
  the reset is confirmed, the address is released. If isolation fails, the
  address moves to `quarantined` and cannot be allocated again until
  `bh_usb_address_pool_reclaim_quarantined()` after verified quiescence.
- **SET_ADDRESS ambiguity**: `SET_ADDRESS` is never retried blindly. On timeout
  or error the address becomes quarantined and default ownership stays held;
  the engine enters `SET_ADDRESS_UNCERTAIN` and performs port/controller
  recovery, then restarts a fresh enumeration with a new generation. A late
  successful completion is accepted only if it matches the active transaction
  and the device generation and it moves the retiring address back to assigned.
- **Stale/duplicate/malformed completions**: rejected as `BH_USB_ERR_STALE`
  (or `BH_USB_ERR_INVALID_ARG` for transaction id 0) without mutating state.
- **Port validation**: `DEBOUNCE`, `RESET_RECOVERY` and `SET_ADDRESS_SETTLE`
  check connected, enabled, reset-active, overcurrent, negotiated speed and
  status query success. A failed status query is not treated as a physical
  disconnect; it is retried with a bounded deadline and then reported as
  `PORT_STATUS` failure on a still-present device. Overcurrent fails closed
  with `BH_USB_ERR_OVER_CURRENT` before any address assignment.
- **Deadlines**: all deadlines use the injected monotonic `now_ns` clock and
  saturating addition.

## Controller-specific requirements not implementable in the simulated transport

The virtual transport models completion, cancellation, recovery and port flags
deterministically. Real controller implementations must add:

- Real MMIO/DMA mapping, transfer ring/descriptor ownership, IOMMU isolation,
  cache maintenance and bounce buffers.
- Interrupt acknowledgement, event-ring draining, controller halt/reset
  sequences, and proof that a cancelled DMA descriptor is no longer reachable.
- Port power switching, overcurrent change detection and debounce timing,
  optical/link training, and USB 2.0/3.x port state machines (xHCI `PORTSC`,
  EHCI `PORTSC`, embedded host controllers).
- `port_recover`/`controller_recover` implementations that only return
  `BH_USB_OK` after hardware quiescence is positively established.
- Error counting and degradation policy at the controller level; the
  enumerator only exposes `controller_degraded`.

## Threat model

- Untrusted peripheral descriptors and control responses: the read-only
  descriptor parser handles malformed data; enumeration adds speed checks,
  length/limit checks and per-profile compile-time bounds.
- Misbehaving/stalled controller: cancellation and recovery are untrusted until
  confirmed with `BH_USB_OK`; unconfirmed state is quarantined instead of
  recycling buffers, addresses or slots.
- Replayed/late/duplicate completions: rejected by port, transaction id,
  generation, address and state validation.
- Resource exhaustion: address pool bounded to 1..127 and `max_addresses`;
  device/interface/config limits compile-time bounded; failures return explicit
  errors (`NO_ADDRESS`, `NO_SPACE`, `LIMIT`).

## Compile-time configuration and resource profiles

| Profile macro | Devices | Interfaces | Descriptor scratch | `sizeof(bh_usb_device_t)` | `sizeof(bh_usb_enumerator_t)` |
|---|---:|---:|---:|---:|---:|
| `BH_USB_ENUM_PROFILE_TINY` | 2 | 2 | 256 B | 536 B | 1320 B |
| `BH_USB_ENUM_PROFILE_EMBEDDED` | 4 | 4 | 1024 B | 1384 B | 5784 B |
| `BH_USB_ENUM_PROFILE_GENERAL` (default) | 8 | 16 | 1024 B | 1864 B | 15160 B |

Individual macros can be overridden. Unsupported combinations fail at compile
time: devices `1..127`, interfaces `1..32`, scratch `18..4096`. `sizeof(bh_usb_address_pool_t)`
is 64 B for every profile. Exceeding scratch returns `BH_USB_ERR_LIMIT`; exceeding
interface/device slots fails explicitly.

## Memory and stack footprint (measured)

Measured on Ubuntu 24.04 x86_64 with GCC 13.3.0
(`-std=c11 -O2 -ffreestanding -fno-builtin -nostdlib -fstack-usage`):

- Dynamic heap allocation: **0 bytes**; global mutable data/bss: **0 bytes**;
  floating point: **none**.
- Object sizes (`size`): `usb_enum.o` 14243 B text, `usb_control.o` 1767 B,
  `usb_address_pool.o` 1643 B (all `data=0, bss=0`); code size is nearly
  identical across profiles (14398/14163/14243 B for tiny/embedded/general).
- Undefined external symbols (`nm -u usb_enum.o`): only `bh_usb_*` symbols from
  `usb_descriptor`, `usb_control`, `usb_address_pool`; no libc symbols.
- Largest stack frames: `bh_usb_enum_on_completion` 176 B,
  `bh_usb_validate_config_for_speed` 176 B, `submit_step` 176 B
  (dynamic, bounded), `bh_usb_enum_init` 144 B, `bh_usb_enum_tick` 96 B,
  `begin_cleanup` 80 B, `bh_usb_control_prepare` 32 B,
  `bh_usb_address_pool_alloc` 32 B. Peak measured frame: **176 bytes**.

## Exact build and test commands

```sh
cmake -G Ninja -S quality/tests/usb_enumeration -B build/usb-enumeration-tests
cmake --build build/usb-enumeration-tests
ctest --test-dir build/usb-enumeration-tests --output-on-failure

# Sanitizers
cmake -G Ninja -S quality/tests/usb_enumeration -B build/usb-enumeration-asan \
      -DBH_USB_ENABLE_SANITIZERS=ON
cmake --build build/usb-enumeration-asan
ctest --test-dir build/usb-enumeration-asan --output-on-failure

# Freestanding object + stack usage
gcc -std=c11 -O2 -ffreestanding -fno-builtin -nostdlib -fstack-usage \
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror \
    -Icore/drivers/bus/usb/enumeration -Icore/drivers/bus/usb/descriptor \
    -c core/drivers/bus/usb/enumeration/usb_enum.c -o /tmp/usb_enum.o
```

## Actual compiler and sanitizer results

| Check | Environment | Result |
|---|---|---|
| CTest (18 tests) | GCC 13.3.0, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror` | **PASS 18/18** |
| ASan + UBSan CTest (18 tests) | GCC 13.3.0, `-fsanitize=address,undefined` | **PASS 18/18** |
| Freestanding object build + stack usage | GCC 13.3.0, freestanding flags | **PASS** (no libc symbols) |
| Clang + ASan/UBSan | Clang not installed in this environment | **NOT RUN / BLOCKED** |
| Cross-compilation x86_64/ARM64/ARM32/RISC-V64/RISC-V32 | Cross compilers not installed | **NOT RUN / BLOCKED** |
| Physical USB / xHCI / EHCI | Out of scope (no hardware support) | **NOT APPLICABLE** |

Cross-compilation and Clang results are not claimed. Cross-compilation is not
hardware qualification.

## Test coverage (18 executables)

Existing tests (all still passing):
- `test_control_requests`, `test_address_pool`, `test_enumeration`,
  `test_timeouts`, `test_disconnect`, `test_malformed_device`,
  `test_stale_completion`, `test_multiple_devices`.

New BH-USB-002R tests:
- `test_default_address_lifecycle`: simultaneous attach invariant (one default
  owner, at most one address-0 transfer), waiting port serialization, default
  wait timeout, reset failure keeps ownership and refuses reattach.
- `test_cancellation_lifecycle`: immediate cancel success, pending cancel with
  delayed completion, failed cancel retained then quarantined/reclaimed,
  cancellation never completing plus flush refusal.
- `test_cleanup_recovery`: port recovery success, controller recovery success,
  controller recovery failure escalates to terminal quarantine, reclaim refusal
  until confirmed.
- `test_set_address_recovery`: lost completion with device left at address 0
  and with device accepted assigned address, late successful completion,
  completion after detach, recovery failure quarantine + reclaim, fresh
  generation re-enumeration.
- `test_stale_generation`: old-generation/duplicate/wrong-address/wrong-port/
  wrong-transaction completions rejected without mutation; id/generation
  rollover skips zero.
- `test_port_faults`: overcurrent, port-status communication failure not treated
  as disconnect, unknown status with active address quarantines, device
  disconnect during recovery, controller stops responding and reclaim after
  recovery.
- `test_quarantine_and_exhaustion`: address pool quarantine states, address
  exhaustion and reuse after detach, failed connected device keeps/quarantines
  address, repeated failure/success cycles leak no resources.
- `test_resource_profiles_tiny/embedded/general`: compile-time profile limits,
  explicit `NO_SPACE` beyond device slot limit, explicit `LIMIT` for scratch
  overflow, struct sizes printed and asserted.

Regression value: the new tests would fail against the previous unsafe
implementation (for example: default address was acquired after reset recovery,
failed cancellation other than `IN_PROGRESS` fell through to resource release,
`SET_ADDRESS` timeout retried blindly, and quarantined address states did not
exist).

## Known limitations

- No physical host controller, DMA, PCI, interrupts, or hub topology.
- No string descriptor fetches during enumeration.
- No USB 3.x/SuperSpeed; `bcdUSB >= 0x0300` fails closed.
- Controller-scoped recovery resets the whole controller; other ports on the
  same enumerator must be re-enumerated by the caller after such recovery.
- The virtual HCD is a deterministic test backend, not production hardware
  support.
- Descriptor-layer boundary notes remain as before: speed-aware checks are
  layered in enumeration; short device descriptor prefix validation is explicit.

## Future integration requirements

- Implement xHCI/EHCI/embedded `bh_usb_transport_ops_t` backends with real
  DMA-safe buffers, IOMMU capability checks, interrupt-driven completion
  routing, and hardware-confirmed `cancel_transfer`, `port_recover` and
  `controller_recover`.
- Add controller-level quiescence verification and DMA descriptor teardown
  before returning `BH_USB_OK`.
- Hook `BH-USB-003` HID report parsing and class-driver enumeration to
  `ready_for_class_drivers` without changing the USB core contract.
- Keep this README and measurements updated when adding a new transport.
