# BH-USB-P0-005A — Portable xHCI Command, Transfer and Event Ring Engine

## Scope

Implemented the hardware-independent xHCI foundation as a freestanding C11
module with caller-provided memory and a deterministic host-only controller
model. Added:

- `core/drivers/bus/usb/xhci/xhci.h/.c`
- `core/drivers/bus/usb/xhci/xhci_trb.h/.c`
- `core/drivers/bus/usb/xhci/xhci_ring.h/.c`
- `core/drivers/bus/usb/xhci/xhci_event.h/.c`
- `core/drivers/bus/usb/xhci/xhci_transaction.h/.c`
- `core/drivers/bus/usb/xhci/xhci_transfer.h/.c`
- `core/drivers/bus/usb/xhci/xhci_sim.h/.c`
- `core/drivers/bus/usb/xhci/CMakeLists.txt`
- `core/drivers/bus/usb/xhci/README.md`
- `quality/tests/usb_xhci/CMakeLists.txt`
- `quality/tests/usb_xhci/fixtures/xhci_test_fixtures.h/.c`
- `quality/tests/usb_xhci/test_xhci_trb_layout.c`
- `quality/tests/usb_xhci/test_xhci_ring.c`
- `quality/tests/usb_xhci/test_xhci_event_ring.c`
- `quality/tests/usb_xhci/test_xhci_transaction.c`
- `quality/tests/usb_xhci/test_xhci_transfer.c`
- `quality/tests/usb_xhci/test_xhci_sim.c`
- `quality/tests/usb_xhci/test_xhci_malformed.c`
- `quality/tests/usb_xhci/test_xhci_stress.c`
- `quality/tests/usb_xhci/test_xhci_perf.c`
- `docs/reviews/BH-USB-P0-005A.md`
- `docs/architecture/usb-subsystem-roadmap.md` (Phase U2 note only)

Not modified: kernel scheduler/timer, CPU partitions/real-time admission, IPC
and capability ABI, HMEM/DMA/IOMMU infrastructure, PCI allocation/discovery,
USB BOT/SCSI protocol behavior, FAT32, GUI, TCP/IP, existing descriptor parser,
enumeration contract (`usb_transport.h`) or shared USB headers. The library is
not registered in the global Bharat-OS build; it is an opt-in standalone target
(`BH_USB_ENABLE_XHCI`).

No PCI probing, MMIO programming, interrupt registration or native DMA mapping
is implemented. This PR does not claim a native xHCI driver, working native USB
enumeration, functioning native mass storage or production readiness.

## Architecture

**TRB codec.** The wire type is `bh_xhci_trb_t { uint8_t bytes[16]; }`. All
multi-byte fields use checked little-endian helpers; no bitfields, packed
structs or unaligned casts. Supported TRBs: Normal, Setup/Data/Status Stage,
Link; Enable Slot, Disable Slot, Address Device, Configure Endpoint, Stop
Endpoint, Reset Endpoint, Set TR Dequeue Pointer; Command Completion, Transfer
and Port Status Change events. ERST entries are encoded/decoded too. Decoders
validate reserved bits, control flags, alignment, lengths, endpoint IDs, slot
IDs and command-specific fields. Encoders validate arguments before writing.

**Command and transfer rings.** Caller-provided TRB array plus `uint8_t`
slot-active bitmap. The last slot holds a permanent Link TRB (`TC=1`), usable
capacity is `trb_count - 1`, and capacities are 2..1024. Init checks non-zero
16-byte-aligned DMA base, range overflow and no 64 KiB crossing. Producer
index/cycle and active slots prevent overwriting live descriptors. Full,
empty, wrap, reset, retire and TD commit/abort are explicit; abort restores
producer state, active slots and the Link TRB cycle. Memory hooks (release,
publish, acquire, consume) are integration points for future DMA
publication/ordering and receive controller-visible addresses only.

**Event ring.** Supports 1..8 caller-provided segments of 16..4096 TRBs, each
validated through the ERST codec (64-byte base alignment, no 64 KiB crossing,
range checks). Tracks consumer segment/index/cycle and computes the next event
dequeue pointer. Polling is bounded; unknown and malformed events are consumed
and counted; a wrong-cycle event stops polling without consumption. Decoded
types are Transfer, Command Completion, Port Status Change and Unknown.

**Transaction lifecycle.** Caller-owned entry array with configurable capacity.
States are `PENDING`, `SUBMITTED`, `COMPLETED`, `FAILED`, `CANCEL_PENDING`,
`CANCELLED` and `CONTROLLER_RESET`. Events carry an explicit generation;
handlers reject stale generations, mismatched kind/address/slot/endpoint,
malformed codes/alignment/fields and duplicates. Timeout uses an injected clock
and only moves `SUBMITTED` to `CANCEL_PENDING`; it never makes ring slots or
buffers reusable. Reclamation requires `bh_xhci_tx_ack_cancel()` or a matching
completion event. Release is allowed only from terminal states. Controller
reset invalidates live transactions and keeps them owned until explicitly
released.

**Transfer preparation.** Builds control Setup/Data/Status sequences according
to Table 4-7 stage rules, plus bulk IN/OUT and optional interrupt Normal TRBs
with alignment and length checks. Legacy USB `SET_ADDRESS` is rejected with
`BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED`. The documented adapter requirement is to
intercept enumeration address assignment and use the xHCI Address Device
command with a prepared input context; `usb_transport.h` is unchanged.

**Simulated controller.** Host-only deterministic model operating on the real
ring/event-ring storage. Models command and transfer submission/completion, ring
wraparound and cycle transitions, short transfers, stalls, error codes, delayed
completions, duplicate/corrupt/unknown events, disconnect, reset and
Stop/Reset Endpoint and Set TR Dequeue Pointer. Event bytes are built
independently with raw LE fields. After reset the simulator bumps its
generation, drops pending work, rewinds controller state and rebases its event
watermark against the event ring's cumulative consume count; the caller must
also reset the rings and event ring storage.

## Security

- All decoders fail closed on malformed, reserved-bit, misaligned,
  out-of-range, wrong-cycle, unknown or unsupported input; malformed events
  cannot complete or reclaim a transaction.
- Completion ownership requires generation + kind + TRB DMA address + slot +
  endpoint match. An event address alone is never sufficient for reclamation.
- Stale-generation events after controller reset are rejected even when the
  same TRB address is reused in the new generation.
- Cancellation/timeout cannot free an entry until controller acknowledgement or
  matching completion; active descriptors cannot be retired after reset without
  explicit caller release.
- Checked 64-bit address arithmetic is used for ring/event ranges and
  alignment; transfer lengths and 32/64-bit conversions are bounded. Loops are
  bounded by caller-supplied capacity/count limits.
- No heap, no libc dependency in freestanding builds, no global mutable state in
  the library, no I/O, no MMIO/PCI/interrupt/DMA side effects.

## Verification Evidence

Environment: GCC 13.3.0, x86_64 Linux host. CMake, Ninja, cross compilers, QEMU
and physical xHCI hardware are unavailable in this environment. Measurements
are host-only and not hardware performance.

| Gate | Command / scope | Status |
|---|---|---|
| Strict GCC build (library + fixtures + 9 tests) | `gcc -std=c11 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -UNDEBUG` | PASS |
| All 9 new xHCI tests | compile and run each with GCC `-O2` | PASS (all 9) |
| Malformed deterministic test | 100,000 inputs (wire mutations, configs, manager event rejection) | PASS |
| Randomized stress test | 20,000 ring/transaction operations (10,000 manager/ring + 10,000 simulated controller batches) | PASS |
| ASan + UBSan | same 9 tests with `-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer` | PASS (all 9, no reports) |
| Existing descriptor regressions | `test_usb_device`, `test_usb_config`, `test_usb_endpoint`, `test_usb_string`, `test_usb_classify`, `test_usb_malformed`, `fuzz_usb_descriptor` | PASS (all 7) |
| Existing enumeration regressions | `test_control_requests`, `test_address_pool`, `test_enumeration`, `test_timeouts`, `test_disconnect`, `test_malformed_device`, `test_stale_completion`, `test_multiple_devices` | PASS (all 8) |
| Existing HID regressions | `test_hid_descriptor`, `test_hid_collections`, `test_hid_reports`, `test_hid_keyboard`, `test_hid_mouse`, `test_hid_malformed`, `fuzz_hid_descriptor`, `fuzz_hid_report` | PASS (all 8) |
| Existing mass-storage regressions | `test_msc_interface`, `test_msc_bot`, `test_msc_scsi`, `test_msc_block`, `test_msc_virtual`, `test_msc_lifecycle`, `test_msc_malformed` | PASS (all 7) |
| Freestanding compile | `gcc -std=c11 -O2 -ffreestanding -fno-builtin -fno-stack-protector -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -c` | PASS (7/7 objects) |
| Freestanding undefined symbols | `nm -u` on freestanding objects | only internal `bh_xhci_*` cross-object references; no libc or allocator symbols |
| Standalone CMake build/test (core + tests) | CMake/Ninja unavailable in environment | NOT RUN |
| Native QEMU xHCI integration | not implemented; QEMU not available/run | NOT RUN / BLOCKED |
| Physical USB hardware | no xHCI hardware or native driver | NOT RUN / BLOCKED |
| Cross-architecture builds | no cross compilers installed | NOT RUN / BLOCKED |
| Syscall ABI checker | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| Repository verifier | `python3 tools/agents/verify.py --changed-files ...` | PASS (Agent Config, Layer References, Display Tiers, UI Assets, Scheduler Ownership; Syscall ABI skipped: no ABI changes) |

### Reproducible direct GCC command (CMake unavailable)

```sh
CFLAGS="-std=c11 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror -UNDEBUG"
LIBSRC="core/drivers/bus/usb/xhci/xhci.c \
  core/drivers/bus/usb/xhci/xhci_trb.c \
  core/drivers/bus/usb/xhci/xhci_ring.c \
  core/drivers/bus/usb/xhci/xhci_event.c \
  core/drivers/bus/usb/xhci/xhci_transaction.c \
  core/drivers/bus/usb/xhci/xhci_transfer.c \
  core/drivers/bus/usb/xhci/xhci_sim.c"
mkdir -p /tmp/xhci-test
for t in test_xhci_trb_layout test_xhci_ring test_xhci_event_ring \
         test_xhci_transaction test_xhci_transfer test_xhci_sim \
         test_xhci_malformed test_xhci_stress test_xhci_perf; do
  gcc $CFLAGS -Icore/drivers/bus/usb/xhci \
    -Icore/drivers/bus/usb/enumeration -Iquality/tests/usb_xhci/fixtures \
    $LIBSRC quality/tests/usb_xhci/fixtures/xhci_test_fixtures.c \
    quality/tests/usb_xhci/$t.c -o /tmp/xhci-test/$t
  /tmp/xhci-test/$t
done
```

Sanitizers: add `-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
-fno-omit-frame-pointer` to the same compile/link command. Freestanding:
compile the seven library `.c` files with `-ffreestanding -fno-builtin
-fno-stack-protector -c`.

### Host performance measurements (single run, GCC 13.3.0 `-O2`, x86_64)

| Measurement | Ops | Elapsed | Rate | Per op |
|---|---:|---:|---:|---:|
| TRB Normal construct | 500,000 | 3,009,054 ns | 166,165,180 ops/s | 6.02 ns |
| Command ring submit + retire | 200,000 | 4,461,211 ns | 44,830,877 ops/s | 22.31 ns |
| Transfer ring submit + retire | 200,000 | 5,009,065 ns | 39,927,611 ops/s | 25.05 ns |
| Event consume + decode | 200,000 | 5,673,277 ns | 35,252,994 ops/s | 28.37 ns |
| Transaction find (active set 128) | 500,000 | 18,034,834 ns | 27,724,125 ops/s | 36.07 ns |

These are host microbenchmark numbers, not controller or hardware performance
and not a guarantee for other compilers/targets.

### Memory footprint (`sizeof`, host x86_64)

| Item | Bytes |
|---|---:|
| `bh_xhci_trb_t` | 16 |
| `bh_xhci_ring_t` (metadata, excludes TRB storage/bitmap) | 104 |
| `bh_xhci_td_t` / `bh_xhci_td_builder_t` | 24 / 40 |
| `bh_xhci_transaction_t` (per outstanding slot) | 72 |
| `bh_xhci_tx_manager_t` (metadata, excludes entries) | 160 |
| `bh_xhci_event_ring_t` / `bh_xhci_event_t` | 80 / 32 |

Ring storage totals = `sizeof(bh_xhci_ring_t)` + `trb_count * 16` +
`trb_count` slot bitmap:

| Ring TRBs | TRB bytes | Slot bitmap | Ring metadata | Total |
|---:|---:|---:|---:|---:|
| 16 | 256 | 16 | 104 | 376 |
| 64 | 1024 | 64 | 104 | 1192 |
| 256 | 4096 | 256 | 104 | 4456 |
| 1024 | 16384 | 1024 | 104 | 17512 |

### Compiled module size (GCC 13.3.0, x86_64, `-O2`, freestanding objects)

| Object | `.text` | `.data` | `.bss` |
|---|---:|---:|---:|
| `xhci.o` | 3363 | 0 | 0 |
| `xhci_trb.o` | 6886 | 0 | 0 |
| `xhci_ring.o` | 3164 | 0 | 0 |
| `xhci_event.o` | 1545 | 0 | 0 |
| `xhci_transaction.o` | 4458 | 0 | 0 |
| `xhci_transfer.o` | 1410 | 0 | 0 |
| `xhci_sim.o` (host-only model) | 7248 | 0 | 0 |
| **Total (incl. simulator)** | **28074** | **0** | **0** |
| **Core only (excl. simulator)** | **20826** | **0** | **0** |

## Documentation

- `core/drivers/bus/usb/xhci/README.md` describes the TRB codec, ring and event
  ring contracts, transaction lifecycle/cancellation contract, transfer
  preparation and Address Device adapter requirement, simulator behavior,
  memory hooks, build-time exclusion option and non-claims.
- This review report records scope, design, security properties, verification
  evidence, reproducible commands, performance and footprint measurements.
- `docs/architecture/usb-subsystem-roadmap.md` Phase U2 now notes that the
  portable ring/transaction/event core (this PR) is the hardware-independent
  baseline preceding native xHCI integration.
- Public headers carry comments for ownership, limits, status semantics and
  call ordering; documentation does not claim native controller readiness.

## Diff Hygiene

- Only new files under `core/drivers/bus/usb/xhci/` and
  `quality/tests/usb_xhci/`, plus this report and a Phase U2 note in
  `docs/architecture/usb-subsystem-roadmap.md`.
- No existing source, header, ABI, build registration or unrelated subsystem was
  modified. No generated files or third-party code added.
- Standalone CMake files are added but not connected to the global build.
- `git diff --check` passes with no whitespace errors; the syscall ABI check
  passes cleanly; the repository verifier passes all applicable gates.
