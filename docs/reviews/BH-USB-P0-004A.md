# BH-USB-P0-004A — Portable USB Mass Storage Foundation (BOT + SCSI + Block Adapter)

## Status

Specified host-testable foundation and host simulation evidence are complete.
Native QEMU integration and physical USB hardware support were **not** attempted
and are **not claimed**. The standalone CMake test project was not executed
because CMake/Ninja are not installed in this environment; all tests were instead
built and run directly with GCC using the same strict flags and source set.

This is protocol readiness (BOT/SCSI codecs and state machine) plus host
simulation evidence (virtual backend), not native USB storage support.

## Scope

Added:

- `core/drivers/bus/usb/mass_storage/usb_msc.h`
- `core/drivers/bus/usb/mass_storage/usb_msc_interface.h/.c`
- `core/drivers/bus/usb/mass_storage/usb_msc_bot.h/.c`
- `core/drivers/bus/usb/mass_storage/usb_msc_scsi.h/.c`
- `core/drivers/bus/usb/mass_storage/usb_msc_block.h/.c`
- `core/drivers/bus/usb/mass_storage/usb_msc_virtual.h/.c`
- `core/drivers/bus/usb/mass_storage/CMakeLists.txt`
- `core/drivers/bus/usb/mass_storage/README.md`
- `quality/tests/usb_mass_storage/CMakeLists.txt`
- `quality/tests/usb_mass_storage/fixtures/msc_test_fixtures.h/.c`
- `quality/tests/usb_mass_storage/test_msc_interface.c`
- `quality/tests/usb_mass_storage/test_msc_bot.c`
- `quality/tests/usb_mass_storage/test_msc_scsi.c`
- `quality/tests/usb_mass_storage/test_msc_block.c`
- `quality/tests/usb_mass_storage/test_msc_virtual.c`
- `quality/tests/usb_mass_storage/test_msc_lifecycle.c`
- `quality/tests/usb_mass_storage/test_msc_malformed.c`
- `docs/reviews/BH-USB-P0-004A.md`

Not modified: USB host controllers (xHCI/EHCI), root/global CMake registration,
kernel scheduler/CPU/timer infrastructure, DMA/IOMMU/HMEM, block cache/filesystem
or partition stack, syscall ABI, GUI, TCP/IP, Binder, descriptor parser,
enumeration contracts, or block layer headers. Discovery does not grant device
authority. The adapter never registers synthetic or real devices in a registry
and never mounts a filesystem.

## WP1 — Interface discovery and validation

`bh_usb_msc_find_interface()` reuses `bh_usb_parse_config_desc`,
`bh_usb_validate_configuration`, descriptor iteration and endpoint/interface
parsers. It requires class `0x08`, subclass `0x06` (SCSI transparent), protocol
`0x50` (Bulk-Only Transport), exactly one bulk IN and one bulk OUT endpoint with
valid sizes and addresses, and no extra non-bulk endpoints. Alternate setting 0
must exist; extra alternate settings on a matching mass-storage interface are
rejected explicitly. Unsupported subclass and transport protocol return distinct
errors. LUNs are validated against `max_lun` (0..15).

`GET_MAX_LUN` and Bulk-Only Mass Storage Reset class setup packets are built
explicitly; a one-byte GET_MAX_LUN response is bounded to 0..15 (caller maps the
specified stall default to 0). Classification is descriptive only.

## WP2 — BOT engine

- CBW (31 bytes) and CSW (13 bytes) are encoded/decoded field by field with
  explicit little-endian helpers; no packed-struct casts or unaligned access.
- Wire validation checks signatures, reserved trailing bytes, flag bits, LUN
  range, CB length range, transfer length limits, and CSW status values.
- Tag matching is strict. Wrong tag, CSW signature, residue or short transfer
  never produces success. A passed CSW with inconsistent residue or transferred
  bytes maps to `BAD_RESIDUE` or `INCOMPLETE`.
- Transport is a vtable (`submit_bulk`, `cancel`, `reset_recovery`, `now_ns`)
  that may complete synchronously or asynchronously. Stale/duplicate completions
  and mismatched transaction IDs are rejected as `STALE`.
- Deadline checks are bounded; a timeout cancels the transfer and performs at
  most one reset recovery (`BH_USB_MSC_MAX_RESET_RECOVERIES = 1`). No command is
  replayed after an ambiguous completion.
- Stall and phase error also perform bounded reset recovery. Disconnect cancels
  any active transfer and fails the command; reconnect clears the disconnected
  state. Explicit cancel performs reset recovery and fails `CANCELLED`.

## WP3 — SCSI subset

Implemented CDB builders and response parsers for: `INQUIRY`,
`TEST UNIT READY`, `REQUEST SENSE`, `READ CAPACITY(10/16)`, `READ(10/16)`,
`MODE SENSE(6/10)`, `SYNCHRONIZE CACHE(10)`, and optional `WRITE(10/16)`.

Host helpers run through the production BOT engine; the device-side reference
target executor is used by the virtual backend so both sides of the wire exercise
production codecs and parsing.

Validation covers:

- Big-endian CDB/response access without unaligned casts.
- Capacity overflow checks: READ CAPACITY(10) sentinel `0xFFFFFFFF` is overflow;
  READ CAPACITY(16) multiplication by block length is checked for 64-bit overflow.
- Block size must be a power of two in 512..4096.
- Medium-not-present, device-not-ready, write-protected, unit-attention,
  check-condition plus sense fetch, and unsupported opcode reporting.
- Knowledge of the `last_lba + 1` block count without 32/64-bit overflow.
- READ/WRITE(10/16) ranges checked against medium capacity and data lengths.
- Default read-only behavior; writes are only sent when explicitly requested
  against a writable target (the synthetic disk in tests).

`MODE SENSE` reports write-protect and block descriptor information. A failed
SCSI command fetches sense once; malformed sense data is bounded and rejected.

## WP4 — Block adapter

`bh_usb_msc_block_attach()` probes INQUIRY, TEST UNIT READY, READ CAPACITY and
MODE SENSE, validates caller scratch/transfer limits, and records geometry,
capacity, read-only/write-protect and removable state.

- Reads are sector-aligned and checked against capacity with overflow-safe
  arithmetic. Noncontiguous scatter/gather segments (up to 8) are gathered and
  scattered through a caller-owned bounce buffer, chunked to `min(scratch_size,
  max_transfer_bytes, compile-time limit)`.
- Writes are disabled by default; with `allow_writes = true` they still become
  read-only when media reports write-protect.
- Synchronous and asynchronous BOT completions are supported; `tick()` maps BOT
  timeout to `IO_STATUS_TIMEOUT`. Transport/device failures map to
  `IO_STATUS_TIMEOUT`, `IO_STATUS_DEVICE_REMOVED`, `IO_STATUS_NOT_READY`,
  `IO_STATUS_PERMISSION_DENIED`, `IO_STATUS_INVALID_ARGUMENT`,
  `IO_STATUS_NOT_SUPPORTED`, etc.
- Safe detach fails any active request with `DEVICE_REMOVED`, increments the
  adapter generation, and rejects completions from the detached generation as
  stale.
- The exported `block_driver_ops_t` table is backed by a caller-owned adapter
  (`driver_ctx`); it is not registered globally and maps capabilities to the
  existing generic flash/memory transport enum values because the shared IO
  enum has no USB-specific value. No shared header was changed.

## WP5 — Host-only virtual backend

`bh_usb_msc_virtual.*` is a deterministic simulated BOT device:

- Uses the production CBW/CSW codecs and production SCSI target executor.
- Serves an in-memory caller-owned disk image with reference-byte verification.
- Models BOT phases, synchronous or timed asynchronous completions, cancel
  in-progress, reset, disconnect/reconnect, medium state and write protection.
- One-shot fault injection covers: invalid CSW signature, wrong tag, invalid
  residue, phase error, short data transfer, short CSW, endpoint stall (CBW/data/
  CSW phases), command timeout, device not ready, disconnect during transfer,
  reset during transfer, stale completion after detach/reconnect, and
  write-protected media.
- Async pending completions can be taken manually to test stale/duplicate
  delivery into BOT and adapter generation checks.

The virtual backend is host simulation only and does not touch hardware.

## WP6 — Portability and bounded execution

- Freestanding C11, no heap allocation, no global mutable state, no sleeping or
  busy-wait, no hardware register access in the protocol engine.
- Caller-owned buffers and state objects; explicit compile-time limits:
  `BH_USB_MSC_MAX_TRANSFER_BYTES` (default 65536), `BH_USB_MSC_MAX_RESET_RECOVERIES`
  (default 1), block adapter max 8 segments.
- All multibyte wire access is byte-wise. Checked 32/64-bit arithmetic for
  capacity and byte lengths. No floating point, no unaligned casts.
- Freestanding object compile with `-ffreestanding -fno-builtin
  -fno-stack-protector` succeeded for all five objects. `nm -u` shows only
  internal cross-object references (and the existing descriptor parser for
  interface discovery); no libc/allocator symbols are referenced.

## WP7 — Tests and results

Test binaries:

1. `test_msc_interface` — descriptor/interface discovery, rejection cases,
   alternate-setting and endpoint validation, setup packets, max LUN.
2. `test_msc_bot` — valid wire codecs, malformed CBW/CSW, tag/residue/status
   checks, short transfer, stall/reset recovery, timeout, cancel, disconnect,
   reconnect, stale completion, duplicate completion.
3. `test_msc_scsi` — CDB builders, response parsers, capacity overflow,
   block-size validation, medium state, read/write ranges, sense mapping.
4. `test_msc_block` — attach/detach generations, geometry/caps, multi-segment
   reads, alignment/range/overflow rejection, read-only/write policy, flush,
   cancel, timeout/device failure/disconnect mapping, async completion/tick,
   stale completion.
5. `test_msc_virtual` — all listed fault injections, reconnect, write-protected
   media, multiple independent contexts, verified synthetic disk reads/writes.
6. `test_msc_lifecycle` — 20,000 attach/detach/read/reset/reconnect lifecycle
   operations plus verified synthetic disk reads (requirement: >=10,000).
7. `test_msc_malformed` — 100,000 deterministic malformed protocol inputs across
   CBW/CSW codecs, SCSI CDB builders/parsers and target executor; asserts no
   success from malformed CSW and bounded output lengths.

### Verification evidence

Environment: GCC 13.3.0, x86_64 Linux host; no CMake, Ninja or cross compilers
installed. Host measurements only.

| Gate | Command | Status |
|---|---|---|
| GCC strict build | `gcc -std=c11 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -UNDEBUG` on all library + descriptor + fixture + test sources | PASS |
| 7 test binaries | compile and run each with GCC `-O2` | PASS (all 7) |
| ASan + UBSan | same sources compiled with `-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all` and run | PASS (all 7, no reports) |
| Lifecycle test | 20,000 operations | PASS |
| Malformed protocol test | 100,000 deterministic inputs | PASS |
| Standalone CMake build/test | CMake unavailable in environment | NOT RUN |
| Freestanding compile | `gcc -std=c11 -O2 -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -c` | PASS (5/5 objects) |
| Undefined symbols | `nm -u` on freestanding objects | only internal cross-object / existing descriptor references; no libc or allocator symbols |
| Syscall ABI checker | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| Repository verifier | `python3 tools/agents/verify.py --changed-files <files>` | PASS (Agent Config, Layer References, Display Tiers, UI Assets, Scheduler Ownership; Syscall ABI skipped: no ABI changes) |
| Cross-compilation | no cross compilers installed | NOT RUN |
| Native QEMU integration | not implemented; QEMU not run | NOT APPLICABLE / NOT RUN |
| Physical USB hardware | no hardware; not implemented | NOT RUN |

### Measured footprint (GCC 13.3.0, x86_64, `-O2`)

| Object | `.text` | `.data` | `.bss` |
|---|---:|---:|---:|
| `usb_msc_interface.o` | 3265 | 0 | 0 |
| `usb_msc_bot.o` | 5350 | 0 | 0 |
| `usb_msc_scsi.o` | 8809 | 0 | 0 |
| `usb_msc_block.o` | 5873 | 104 | 0 |
| `usb_msc_virtual.o` | 4263 | 32 | 0 |
| **Total** | **27560** | **136** | **0** |

Caller-owned state sizes (`sizeof`): `bh_usb_msc_bot_t` 264,
`bh_usb_msc_scsi_target_t` 88, `bh_usb_msc_block_adapter_t` 296,
`bh_usb_msc_virtual_t` 296, `bh_usb_msc_interface_t` 60,
`bh_usb_msc_bot_result_t` 40, `bh_usb_msc_cbw_t` 28, `bh_usb_msc_csw_t` 16,
`bh_usb_msc_command_t` 48, `bh_usb_msc_completion_t` 32,
`bh_usb_msc_bulk_request_t` 40, `bh_usb_msc_geometry_t` 64.

Largest measured stack frames (`-fstack-usage`, `-O2`): 352 bytes static in
`bh_usb_msc_find_interface`, 192 bytes in `vdev_submit_bulk` (`dynamic,bounded`),
160 bytes in `bh_usb_msc_scsi_inquiry`, 144 bytes in
`bh_usb_msc_block_attach` and `bh_usb_msc_scsi_read_capacity16`, 112 bytes in
`bh_usb_msc_scsi_target_execute` and `map_command_failure`. All are bounded.

Host runtimes (single run, not a performance guarantee): lifecycle 20,000
operations ~0.015 s; malformed 100,000 inputs ~0.028 s.

Interpretation: `.data` in the block and virtual objects is read-only compiler
data/switch tables on this host; all mutable runtime state is caller-owned and
`.bss` is zero.

## Remaining limits and follow-ups

- Host tests and the virtual backend do not prove behavior on physical USB
  devices, real host controllers or a real SCSI target implementation.
- Native QEMU/xHCI/EHCI transport integration is intentionally out of scope; a
  future transport must implement `bh_usb_msc_transport_ops_t`, perform the BOT
  class requests, map endpoints and deadlines, and handle hot-plug.
- The SCSI subset is intentionally small; unknown commands are reported
  unsupported. Multi-LUN routing, REPORT LUNS, UNMAP and vendor commands are
  not implemented.
- The block adapter maps capabilities to existing generic IO enums and must not
  be registered as a real native device without a separate integration and
  authority review.
- CMake standalone build, cross-compilation, and Clang/sanitizer runs on target
  architectures remain unverified in this environment.
