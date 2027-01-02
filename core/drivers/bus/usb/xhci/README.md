# Portable xHCI Command, Transfer and Event Ring Core

**Task:** BH-USB-P0-005A

**Status:** host-verified hardware-independent foundation; **not** a native xHCI
controller driver.

This module implements the portable, freestanding C11 data structures and
state machines needed before a native xHCI controller can be integrated. It has
no PCI probing, MMIO access, interrupt registration, native DMA mapping, or
hardware register programming.

## Layout

| File | Responsibility |
|---|---|
| `xhci.h/.c` | Status codes, limits, checked 64-bit helpers, little-endian access, completion-code translation |
| `xhci_trb.h/.c` | Explicit 16-byte TRB encoding/decoding and ERST entry codec |
| `xhci_ring.h/.c` | Command/transfer ring engine, TD builder, retire and memory-order hooks |
| `xhci_event.h/.c` | Multi-segment event ring consumer and event decode |
| `xhci_transaction.h/.c` | Generation-tagged transaction lifecycle manager |
| `xhci_transfer.h/.c` | Control/bulk/interrupt TRB preparation and plan submission |
| `xhci_sim.h/.c` | Host-only deterministic simulated controller |

The directory has its own standalone `CMakeLists.txt`. It is not registered in
the global Bharat-OS build. Products without USB do not build target
`bh_usb_xhci`; the option `BH_USB_ENABLE_XHCI=OFF` disables it explicitly.

## TRB codec

- `bh_xhci_trb_t` is a `uint8_t bytes[16]` wire image. Encoding and decoding use
  explicit little-endian helpers; no compiler-specific bitfields or packed
  structs are used.
- Supported TRBs: Normal, Setup Stage, Data Stage, Status Stage, Link; Enable
  Slot, Disable Slot, Address Device, Configure Endpoint, Stop Endpoint, Reset
  Endpoint, Set TR Dequeue Pointer; Command Completion Event, Transfer Event,
  Port Status Change Event. ERST entries are also encoded/decoded.
- Decoders reject reserved bits, invalid control flags, bad alignment, bad
  lengths, invalid endpoint identifiers, invalid slot IDs and illegal
  command-specific fields. Encoders reject invalid inputs before writing.
- Completion-code knowledge is separated by event family: command-only codes,
  transfer-only codes, success/short/stall/error codes and unknown values.

## Caller-owned memory and rings

All state is caller-provided. There is no heap allocation, global mutable state,
floating point, sleeping, interrupt or I/O access.

- A ring needs caller-provided `bh_xhci_trb_t` storage and a `uint8_t`
  slot-active bitmap. The last TRB is a permanent Link TRB with `TC=1`; usable
  capacity is `trb_count - 1`. Capacities are configurable from 2 to 1024 TRBs.
- The ring validates DMA base alignment (16 bytes), base non-zero, range
  overflow, and that the ring does not cross a 64 KiB boundary.
- Producer index/cycle and active-slot tracking prevent overwriting active
  descriptors. Ring full, exhaustion, wrap and reset are explicit. Retire
  validates TD shape, last TRB address and cycle so stale or duplicate retire
  attempts fail closed.
- `bh_xhci_td_builder_t` supports multi-TRB transfer descriptors with commit or
  rollback. Abort restores slots, producer index/cycle, wrap count and the Link
  TRB cycle.
- Memory hooks provide release/publish/acquire/consume integration points for
  future DMA publication and ordering. They receive validated controller-visible
  addresses only; CPU pointers are never treated as DMA addresses.

## Event ring consumer

- Supports 1 to 8 caller-provided segments, each 16 to 4096 TRBs, validated
  with the ERST codec (64-byte base alignment, no 64 KiB crossing, range
  validation).
- Tracks consumer segment/index and consumer cycle state across segment and ring
  wraparound. `bh_xhci_event_ring_dequeue_pointer()` reports the address of the
  next expected event.
- Polling is bounded by `max_events`. Unknown event types and malformed events
  are consumed and counted but rejected; a stale wrong-cycle event stops the
  poll rather than being consumed.
- Event decoding is one of Transfer, Command Completion, Port Status Change, or
  Unknown. Malformed completion events never complete a transaction.

## Transaction lifecycle

`bh_xhci_tx_manager_t` holds caller-provided entries with configurable capacity.

States: `PENDING`, `SUBMITTED`, `COMPLETED`, `FAILED`, `CANCEL_PENDING`,
`CANCELLED`, `CONTROLLER_RESET` (plus internal `FREE`).

- Every transaction has a unique software ID within the manager. Slot and
  endpoint ownership are checked against completion events.
- Event handlers take an explicit `event_generation`. Completions from an older
  generation are rejected as `BH_XHCI_ERR_STALE`, even when the TRB address was
  reused after reset.
- A completion matches only when transaction kind, generation, TRB DMA address,
  slot and endpoint (for transfers) match. An event containing an apparently
  valid address alone never reclaims a transfer.
- Duplicate completion of a completed transaction returns `DUPLICATE`; events
  for terminal failed/cancelled entries are rejected as stale. Unknown or
  malformed events are counted and rejected.
- Short packets set `BH_XHCI_TX_FLAG_SHORT_PACKET` and record transferred bytes.
- Timeout uses an injected clock callback. A timeout moves a submitted
  transaction to `CANCEL_PENDING` and notifies the caller; it does **not** make
  ring entries or transfer buffers reusable.
- Reclamation after cancellation requires explicit controller acknowledgement
  via `bh_xhci_tx_ack_cancel()` (normally after Stop Endpoint/Set TR Dequeue
  Pointer and quiescence) or a matching completion event.
- `bh_xhci_tx_on_controller_reset()` invalidates all live transactions with
  `CONTROLLER_RESET`; entries remain owned until the caller releases them.
- Release is legal only from terminal states. Active descriptors cannot be
  retired merely because a timeout fired.

## Control, bulk and interrupt transfer preparation

- Control requests are built as Setup/Data/Status stage TRB sequences using
  explicit little-endian Setup packet fields. Table 4-7 stage rules are enforced
  for IN/OUT directions, zero-length control transfers, optional Data stage and
  Setup/Status chain bits.
- Bulk IN/OUT and optional interrupt preparation build Normal TRBs with checked
  buffer alignment, length limits, direction/ISP/IOC and cycle values.
- `bh_xhci_prepare_control()` and the plan builder reject legacy USB
  `SET_ADDRESS` requests with `BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED`.

### Address Device adapter requirement

xHCI does not forward legacy USB `SET_ADDRESS` packets unchanged. Native
integration must intercept enumeration's address-assignment step and translate
it into the xHCI **Address Device** command using the caller-prepared input
context; the xHCI core supplies command TRB encoding and transaction tracking
for that command. The existing `usb_transport.h` contract is unchanged in this
PR. An adapter is required before enumeration can run over xHCI; until then this
core does not claim working USB enumeration or mass storage on native hardware.

## Simulated controller

`bh_xhci_sim_t` is a host-only deterministic controller model that exercises
real ring and event-ring memory rather than only encode/decode round trips.

It models:

- Command submission/completion and transfer submission/completion.
- Command and transfer ring wraparound with cycle transitions.
- Short transfers, endpoint stalls, controller/USB error codes and delayed
  completions.
- Duplicate events, corrupt completion addresses, unknown event types, corrupt
  completion codes, disconnect and controller reset.
- Stop Endpoint cancellation, Reset Endpoint and Set TR Dequeue Pointer.
- Per-endpoint scripted result queues and pending delayed completions.

The simulator builds event bytes independently using raw little-endian fields.
`bh_xhci_sim_controller_reset()` bumps the generation, drops pending work,
rewinds controller dequeue state and resets slot state. The caller must also
reset the command/transfer rings and the event ring; the simulator rebases its
in-flight event watermark against the event ring's cumulative consume count so a
reset controller starts with no in-flight completions.

## Tests and verification

Host tests live in `quality/tests/usb_xhci/` with fixture
`fixtures/xhci_test_fixtures.h/.c`. Run them with the standalone CMake project or
with direct GCC commands (reproducible command is documented in
`docs/reviews/BH-USB-P0-005A.md`).

The suite covers exact TRB byte layouts, ring full/empty/wrap/reset, TD builder
rollback, multi-segment event rings, malformed/stale/duplicate/unknown events,
concurrent transaction identities, reset stale rejection, cancellation without
premature reuse, length/address/alignment overflow, exhaustion, control/bulk
sequences, a 100,000-input deterministic malformed test, a 20,000-operation
randomized ring/transaction stress test, and host-only throughput/footprint
measurements.

## Limits and non-claims

- No PCI enumeration/allocation, MMIO register programming, interrupt
  registration, native DMA mapping, IOMMU or cache-maintenance implementation.
- No native xHCI driver, QEMU device run, physical USB hardware run or
  cross-architecture build qualification is claimed.
- Host simulation tests are not production readiness evidence. A subsequent
  native integration milestone must add controller discovery, MMIO, rings in
  real DMA memory, interrupts, port/hub handling and enumeration adapter glue.
