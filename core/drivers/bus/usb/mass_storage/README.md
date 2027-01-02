# Portable USB Mass Storage Foundation (`BH-USB-P0-004A`)

This directory contains a bounded, allocation-free, freestanding C11 USB Mass
Storage Class foundation:

- **WP1** interface discovery and validation (`usb_msc_interface.*`)
- **WP2** Bulk-Only Transport (BOT) wire codecs and state machine (`usb_msc_bot.*`)
- **WP3** SCSI command builders, parsers and target reference executor
  (`usb_msc_scsi.*`)
- **WP4** block-storage adapter (`usb_msc_block.*`)
- **WP5** deterministic host-only virtual device with fault injection
  (`usb_msc_virtual.*`)

The library reuses the existing USB descriptor parser and enumeration contracts
(`core/drivers/bus/usb/descriptor/`, `usb_transport.h`) and the existing
Bharat-OS block driver contract (`block_driver.h`, `block.h`). It does **not**
add a USB host controller, xHCI/EHCI integration, DMA/IOMMU changes, a filesystem,
or automatic mounting. It does not register synthetic devices in any real block
registry. Discovery and classification never grant device authority.

**Scope distinction:** this is protocol-ready, host-simulated code. The virtual
backend and tests are host simulation evidence only. Native QEMU integration
and physical USB hardware support are not implemented or verified here.

## 1. Components

| Component | Files | Responsibility |
|---|---|---|
| Shared contracts | `usb_msc.h` | Status enum, wire constants, explicit little/big-endian helpers, limits. |
| Interface discovery | `usb_msc_interface.h/.c` | Finds/validates class 0x08 / subclass 0x06 / protocol 0x50 interface, bulk IN/OUT endpoints, alternate settings; builds GET_MAX_LUN and Bulk-Only Reset setup packets; validates LUN. |
| BOT engine | `usb_msc_bot.h/.c` | Explicit CBW/CSW encode/decode, tag matching, residue/direction/length validation, deadline timeout, stall/reset recovery, disconnect/reconnect, cancellation, stale-completion rejection. Transport is a caller-provided vtable. |
| SCSI subset | `usb_msc_scsi.h/.c` | CDB builders, response parsers, overflow-safe capacity, sense mapping, host helpers, and a device-side reference target executor used by the virtual backend. |
| Block adapter | `usb_msc_block.h/.c` | Geometry probe, sector-aligned reads with checked ranges, bounded chunking through caller scratch, optional write policy, safe detach/generation tracking, async completion/tick, and `block_driver_ops_t` table. |
| Virtual backend | `usb_msc_virtual.h/.c` | Host-only simulated device: disk image, BOT phases, async completions, reconnection, and one-shot fault injection. |

## 2. Public flow

```c
bh_usb_msc_find_interface(config_desc, len, &iface);
bh_usb_msc_validate_lun(&iface, lun);

bh_usb_msc_bot_init(&bot, &bot_cfg, &transport_ops, transport_ctx);
bh_usb_msc_block_attach(&adapter, &block_cfg, &geom);
```

- `bh_usb_msc_bot_start()` returns `STATUS_OK` for synchronous completion,
  `STATUS_IN_PROGRESS` when the transport defers a phase, or a negative error.
- Asynchronous transports deliver `bh_usb_msc_completion_t` through
  `bh_usb_msc_bot_on_completion()` and call `bh_usb_msc_bot_tick()` for the
  monotonic deadline.
- SCSI host helpers are synchronous and return `IN_PROGRESS` if the transport
  defers; the caller then drives BOT and owns response handling.
- The block adapter supports both synchronous and asynchronous BOT paths through
  `bh_usb_msc_block_on_bot_completion()` and `bh_usb_msc_block_tick()`.

## 3. Supported SCSI subset

- `INQUIRY`, `TEST UNIT READY`, `REQUEST SENSE`
- `READ CAPACITY(10)`, `READ CAPACITY(16)`
- `READ(10)`, `READ(16)`
- `MODE SENSE(6)`, `MODE SENSE(10)` (header/block-descriptor/write-protect)
- `SYNCHRONIZE CACHE(10)`
- Optional `WRITE(10)`, `WRITE(16)` used only against the synthetic backend;
  the block adapter disables writes by default (`allow_writes = false`).

Block size must be a power of two in 512..4096. Capacity arithmetic is checked
for 64-bit overflow. Medium-not-present, device-not-ready, write-protect,
unit-attention, illegal request and other failures are mapped explicitly.
Malformed CSW signatures, tags, residues or status values never yield success.

## 4. BOT behavior and failure handling

| Condition | Behavior |
|---|---|
| Malformed/truncated CBW or CSW | Rejected explicitly (`PROTOCOL` / `BAD_SIGNATURE`); not parsed by struct casts. |
| Wrong CSW tag | `BAD_TAG`; no command replay. |
| Invalid residue or short data transfer | `BAD_RESIDUE` / `INCOMPLETE`; never success. |
| CSW failed status | `FAILED`; SCSI layer fetches sense once. |
| Phase error | Bounded reset recovery, final `PHASE_ERROR`. |
| Endpoint stall | Bounded reset recovery, final `STALLED`. |
| Timeout | Transport cancel + bounded reset recovery, final `TIMEOUT`; no automatic replay. |
| Explicit cancel | Bounded reset recovery, final `CANCELLED`. |
| Disconnect | In-flight command failed `DISCONNECTED`; reconnect clears state. |
| Stale/duplicate completion | Rejected (`STALE`) without state change. |
| Reset recovery | At most `BH_USB_MSC_MAX_RESET_RECOVERIES` (default 1) per command. |

The engine never busy-waits or retries commands indefinitely. Each command has
a deadline; `tick()` performs bounded cleanup once expired.

## 5. Limits, ownership and build

- No heap, no global mutable state, no hardware register access, no scheduler or
  timer dependency. All state and transfer buffers are caller-owned.
- `BH_USB_MSC_MAX_TRANSFER_BYTES` default 65536 (compile-time override).
- Block adapter has a caller-owned scratch buffer; `max_transfer_bytes` is
  clamped to `scratch_size` and the compile-time limit. Reads are chunked so no
  transfer exceeds that bound. `BH_USB_MSC_BLOCK_MAX_SEGMENTS` is 8.
- Adapter detach fails an active request, increments its generation, and rejects
  completions from the old generation.
- Standalone CMake library target `bh_usb_mass_storage` is not registered in the
  global build.

## 6. Tests

Tests live in `quality/tests/usb_mass_storage/` with a standalone CMake project:

```sh
cmake -S quality/tests/usb_mass_storage -B build/usb-msc-tests
cmake --build build/usb-msc-tests
ctest --test-dir build/usb-msc-tests --output-on-failure
```

ASan + UBSan:

```sh
cmake -S quality/tests/usb_mass_storage -B build/usb-msc-tests-asan \
      -DBH_USB_ENABLE_SANITIZERS=ON
cmake --build build/usb-msc-tests-asan
ctest --test-dir build/usb-msc-tests-asan --output-on-failure
```

In the current environment CMake was not installed, so the same sources and
flags were compiled and run directly with GCC; see
`docs/reviews/BH-USB-P0-004A.md` for commands and evidence.

Coverage includes interface validation, CBW/CSW malformed wire inputs, tag and
residue checks, capacity overflow, block ranges/alignment, read-only policy,
short transfers, stalls, timeouts, disconnect/reconnect, reset recovery, stale
completions, repeated attach/detach, independent contexts, verified synthetic
disk reads, 20,000 lifecycle operations and 100,000 deterministic malformed
protocol inputs.

## 7. Measured footprint (GCC 13.3.0, x86_64, `-O2`)

| Object | `.text` | `.data` | `.bss` |
|---|---:|---:|---:|
| `usb_msc_interface.o` | 3265 | 0 | 0 |
| `usb_msc_bot.o` | 5350 | 0 | 0 |
| `usb_msc_scsi.o` | 8809 | 0 | 0 |
| `usb_msc_block.o` | 5873 | 104 | 0 |
| `usb_msc_virtual.o` | 4263 | 32 | 0 |

Caller-visible structures (`sizeof`, bytes): `bh_usb_msc_bot_t` 264,
`bh_usb_msc_scsi_target_t` 88, `bh_usb_msc_block_adapter_t` 296,
`bh_usb_msc_virtual_t` 296, `bh_usb_msc_interface_t` 60,
`bh_usb_msc_cbw_t` 28, `bh_usb_msc_csw_t` 16.

## 8. Not supported / out of scope

- USB host controllers, xHCI/EHCI, DMA/IOMMU/HMEM changes.
- Filesystem, block cache or partition management redesign; automatic mounting.
- SCSI commands outside the listed subset (e.g. REPORT LUNS, UNMAP, vendor
  commands); they are reported unsupported.
- Multi-LUN command routing beyond the validated LUN field; the target reference
  serves one medium per instance.
- Native QEMU integration, physical USB hardware qualification, hot-plug
  scheduling policy and privilege/authority integration.
