---
title: "BH-NET-RUNTIME-001C1 VirtIO-Net Hardening and Explicit Netstack Backend"
status: Active
owner: Networking Working Group
last_updated: 2026-12-29
tags:
  - docs
  - reviews
  - networks
  - virtio
  - security
see_also:
  - BH-NET-RUNTIME-001A.md
---

# BH-NET-RUNTIME-001C1

VirtIO-Net driver hardening, production/mock separation, authorized DMA/MMIO
use, bounded polling, and an explicit netstack backend contract.

## 1. Scope and Authority

This change reuses the existing VirtIO PCI, virtqueue, packet-buffer,
net-driver, and netstack architecture. It does not add a second NIC driver or
a second network stack. No kernel startup, ARM64 performance, scheduler/thread
placement, PMM/slab, TLB, CPU-local, IRQ capacity, DMA/IOMMU internals,
CAN/automotive, Linux/Windows personality, SBOM/release packaging, GUI, or
permanent syscall/capability ABI code was changed.

Changed host/test/build files:

- `core/drivers/net/virtio_net/virtio_net.[ch]` — hardened NIC driver with an
  explicit PCI/NONE/MOCK backend selection, explicit DMA operations, bounded
  queue and buffer ownership, validated completions, and status reporting.
- `core/drivers/virtio/core/virtqueue.[ch]` — descriptor ownership and
  completion validation, DMA-address add APIs, checked release, and corrupt
  queue state.
- `core/drivers/virtio/pci/virtio_pci.[ch]` — checked PCI enable, bounded
  capability scan, BAR/MMIO bounds, reset verification, required-feature
  negotiation, explicit DMA queue setup, notify bounds, and ISR acknowledgment.
- `core/drivers/include/drivers/net/net_driver.h`,
  `core/drivers/net/core/net_driver_core.c` — TX error propagation and explicit
  backpressure error/drop accounting.
- `core/services/netstack/src/driver_virtio_adapter.[ch]` — explicit
  `netstack_backend_ops_t` contract; no PCI enumeration and no driver symbol
  dependency in the service.
- `core/services/netstack/src/netstack_runtime.[ch]`, `main.c` — separate
  external readiness query and finite backend poll cadence; unbound service
  remains fail-closed.
- `core/services/netstack/src/netstack_stubs.c` — deleted; removed from
  `core/services/netstack/CMakeLists.txt`.
- `quality/tests/host/drivers/test_virtio_net.c`,
  `quality/tests/host/CMakeLists.txt`, `quality/tests/test_netstack_phase2.c`
  — focused tests and explicit unbound-backend phase-2 expectation.

`BH-NET-RUNTIME-001B` was not present on the latest fetched `developer`
(`e25c343a`). No 001B branch, document, or merged change was available to base
on. All 001A blockers are preserved in Section 6.

## 2. Architecture

### 2.1 Backend Separation

The driver has three explicit backend states:

| Backend | Selection | Production behavior |
|---|---|---|
| `VNET_BACKEND_NONE` | default | probe/start fail closed |
| `VNET_BACKEND_PCI` | successful `virtio_net_probe(pci_device)` | real VirtIO PCI path |
| `VNET_BACKEND_MOCK` | host-test only `virtio_net_mock_init()` | explicit test backend |

`VNET_BACKEND_MOCK` and mock RX/TX helpers compile only with
`BHARAT_HOST_TEST`. Production code does not create a mock device, does not
silently replace a missing PCI device with a mock, and does not treat a failed
probe, feature negotiation, queue setup, or `DRIVER_OK` as success.

### 2.2 Driver Lifecycle

The driver preserves separate observations:

1. loopback remains a netstack property (`virtio_adapter_loopback_available()`);
2. device discovered (`probe` succeeded);
3. driver initialized (`bind` and feature negotiation succeeded);
4. queue setup and link/ready state (`start`, device `DRIVER_OK`, backend
   `link_up`);
5. external TX/RX verification is a separate result, not implied by readiness.

`virtio_net_init()` registers one `netdrv_device_t`. `probe` validates the
PCI ID, enables the device, maps all required capabilities, and verifies reset.
`bind` negotiates only supported features and reads the MAC. `start` allocates
DMA, sets up RX/TX queues using device-visible DMA addresses, fills RX buffers,
posts the RX queue, and verifies `DRIVER_OK`. Any start failure stops and
releases the allocated resources before returning an error.

### 2.3 Queues, Buffers, and Footprint

- 32-entry RX and TX split virtqueues, each in one 4 KiB DMA page.
- RX and TX DMA pools: 32 buffers x 1536 bytes each.
- Total driver DMA footprint: `4096 + 4096 + 32*1536 + 32*1536 = 106496` bytes.
  The host test asserts this exact value while started.
- Queue memory layout is validated by static assertions; descriptors use DMA
  addresses supplied by the authorized DMA adapter.
- Packet transfers are copy-based through DMA-visible buffers. No zero-copy
  claim is made.
- Only `VIRTIO_F_VERSION_1` (required) and `VIRTIO_F_MAC` (optional) are
  negotiated. `CSUM`, `GUEST_CSUM`, GSO, and `MRG_RXBUF` are not negotiated and
  no checksum offload capability is advertised.
- Modern header length is fixed at 12 bytes. RX accepts only a zeroed header
  (with `num_buffers <= 1`), rejecting unsupported flags/GSO/multibuffer
  metadata. TX rejects packets with `PACKET_FLAG_TX_CSUM_REQ` instead of
  dropping them while returning success. Checksums remain software-only.

### 2.4 DMA and MMIO Contract

`bh_virtio_net_dma_ops_t` supplies `alloc`, `free`, and optional `sync` with
explicit CPU and DMA addresses and an opaque handle. The net driver never casts
a CPU virtual address into a device DMA address. PCI queue setup has an
explicit `bh_virtio_pci_setup_queue_dma()` API; the legacy wrapper retained for
other VirtIO clients uses the existing kernel offset conversion only in that
wrapper.

MMIO is mapped only through `bh_device_mmio_map()` after PCI capability parsing
with BAR address and BAR-size bounds checks. If no DMA adapter is configured,
PCI probe fails with `BH_VIRTIO_NET_ERR_DMA`.

### 2.5 Netstack Backend Boundary

`driver_virtio_adapter` now requires an explicit `netstack_backend_t` bound by
a trusted device-manager/kernel adapter. The service performs no PCI scan and
has no direct VirtIO driver dependency. The backend provides `probe`, `start`,
`stop`, `tx`, `poll`, `set_rx`, and `link_up`.

Without a bound backend:

- `virtio_adapter_init()`, `start()`, and `tx()` return failure;
- `device_discovered`, `driver_initialized`, `link_available`, and
  `is_ready` are false;
- loopback remains available;
- `netstack_runtime` does not claim external readiness and `main.c` logs
  `NETSTACK: EXTERNAL_NETWORK_BLOCKED`.

When a real backend becomes ready, the runtime uses a finite 1 ms poll wait
while idle, bounded by the existing 10-tick service loop limit. No unbounded
busy poll is added.

## 3. Security and Validation

- PCI probe checks `pci_enable_device`, capability pointers and lengths, BAR
  bounds, nonzero MMIO maps, required common/notify capabilities, and verified
  reset completion.
- Feature negotiation fails closed when `VIRTIO_F_VERSION_1` is absent or the
  device clears `FEATURES_OK`/sets `FAILED`.
- Queue setup rejects invalid queue sizes (zero, non-power-of-two, oversized),
  invalid DMA alignment, and device rejection during queue enable. Queue index
  and notify address calculations are bounded.
- Virtqueue tracks `in_use` and `completed` per descriptor. It rejects:
  duplicate completions, invalid/out-of-range descriptor IDs, completions for
  descriptors not in use, pending counts greater than queue size, and release
  of a TX descriptor without a valid completion. Corruption marks the queue
  unusable and the driver fails closed.
- RX validates descriptor ownership, DMA sync result, header length, frame
  length bounds, header flags/GSO/multibuffer metadata, and RX replenish
  success. Truncated, oversized, malformed, or replenish-failed RX is dropped
  or fails the device; it is never delivered as a valid packet.
- TX takes ownership only after DMA sync and descriptor add succeed. On
  backpressure, invalid state, DMA failure, or unsupported checksum request,
  the caller keeps ownership. A full queue returns backpressure, not success.
- Polling is bounded to 16 TX completions and 16 RX packets per call (separate
  budgets). IRQ handling acknowledges the VirtIO ISR and then uses the same
  bounded poll path.
- Stop/reset quiesces the device before releasing DMA. If reset cannot be
  verified, DMA regions are kept quarantined instead of freed under a live
  device. Queued TX packets are released on stop/error. Restart reinitializes
  queues and buffers.
- The host test mock is explicit and test-only. Production cannot enter the
  mock backend.

## 4. Verification Evidence

Environment: Linux x86_64, host GCC. Tests were compiled directly because the
shared host CMake tree and embedded/QEMU environment are not available here.
Host tests use a software VirtIO device and fake PCI/MMIO/DMA adapters; they are
not QEMU or real-hardware evidence.

| Check | Command (summary) | Result |
|---|---|---|
| New driver/netstack host suite | GCC `-Wall -Wextra -Werror -DBHARAT_HOST_TEST=1` on `test_virtio_net.c` plus driver, virtqueue, PCI, net-driver, netstack, packet sources; run | PASS |
| New suite under sanitizers | Same sources with `-fsanitize=address,undefined`, `ASAN_OPTIONS=detect_leaks=1`; run | PASS, no leaks/errors |
| Production-mode syntax | GCC `-Wall -Wextra -Werror` syntax-only on `virtio_net.c`, `virtqueue.c`, `virtio_pci.c`, `driver_virtio_adapter.c` without `BHARAT_HOST_TEST` | PASS |
| Virtqueue/virtio-input regression | GCC and run `quality/tests/host/drivers/test_virtio_input.c` with PCI/virtqueue/input sources | PASS (17 tests) |
| Netstack phase 2 explicit-unbound test | GCC and run `quality/tests/test_netstack_phase2.c` with netstack sources, no stub file | PASS |
| Net-driver core | GCC and run `test_net_driver_core.c` | PASS |
| Netstack TCP/stream/IPC/boundary | GCC and run `test_netstack_tcp`, `test_netstack_stream`, `test_netstack_ipc`, `test_netstack_boundary` | PASS |
| Authenticated native runtime fixture | GCC and run `test_netstack_native_service.c` with runtime/auth/transport sources | PASS |
| Syscall ABI check | `python3 tools/abi/syscall_abi.py --check` | PASS |
| Agent linters | `python3 tools/agents/verify.py --changed-files <files> --linters-only` | PASS |
| Diff hygiene | `git diff --check` | PASS |
| QEMU build/boot and external ARP/UDP/ICMP | No QEMU binary or configured cross/native build environment found in this container | BLOCKED / NOT RUN |

The host suite covers:

- missing hardware, failed PCI enable/MMIO mapping, missing `VERSION_1`,
  rejected `FEATURES_OK`, rejected queue setup, rejected `DRIVER_OK`, and
  queue-size-zero failures with zero leaked DMA allocations;
- unsupported checksum/GUEST_CSUM offered by the device are not negotiated,
  and TX checksum requests fail with caller ownership preserved;
- TX completion/release, RX delivery with no trusted checksum metadata,
  RX replenish, truncated/oversized/malformed RX rejection;
- RX replenish failure fails closed, stop frees pending TX packets and DMA,
  and restart works;
- 32-entry queue exhaustion, backpressure with caller ownership, recovery after
  completion, ring wraparound over more than two ring depths, and bounded
  RX/TX polling budgets;
- invalid descriptor IDs and duplicate TX completions fail closed without
  double-free;
- adapter state separation and stack integration: ARP request/reply through
  the backend, ARP cache resolution, outbound UDP through driver DMA/queues,
  and inbound UDP with software checksum verification;
- unbound adapter/mock isolation and explicit host-only mock behavior.

Host test detail: the normal fake device reset always succeeds, so the
reset-failure DMA quarantine branch is implemented but not fault-injected by
this host suite.

## 5. Regression Mapping

| Requirement | Evidence |
|---|---|
| Reuse existing VirtIO/PCI/virtqueue/netstack components | Existing components extended; no duplicate driver/stack |
| Explicit production/mock separation | Mock compiled only under `BHARAT_HOST_TEST`; unbound/missing-device tests fail closed |
| Fail closed on PCI/features/queues/DMA failure | `test_pci_and_initialization_failures` PASS |
| Production TX never drops while returning success | Backpressure and checksum-request tests preserve caller ownership and return error |
| Descriptor ID/ownership/length, duplicate/malformed completions | Virtqueue checks; invalid/duplicate completion tests PASS |
| Wraparound, exhaustion, RX replenish, TX release, rollback/restart | `test_queue_exhaustion_wrap_and_bounds`, `test_packet_lifecycle_and_malformed` PASS |
| Software checksums, no unsupported offloads | Negotiation/status assertions and TX checksum rejection PASS |
| Authorized DMA/MMIO, no arbitrary VA-to-DMA | Explicit DMA contract and queue DMA API; production syntax PASS; no queue memory cast |
| Bounded polling, finite idle wait, ISR ack, quiesce before free | Budget tests, stop/restart tests, ISR/poll/reset paths in driver; runtime 1 ms finite wait |
| Explicit netstack backend, no PCI scan in service | Adapter rewrite; unbound and backend integration tests PASS |
| Separate states | Adapter state assertions PASS; runtime readiness false when unbound |
| QEMU evidence or exact blocker | Not run; blocker documented below |

## 6. Retained Blockers and Follow-Up

1. **Authorized kernel/device-manager adapter is absent.** Production has no
   caller that supplies `bh_virtio_net_dma_ops_t`, no PCI device-manager
   handoff that calls `virtio_net_probe()`/`bind()`/`start()`, and no code that
   binds a production `netstack_backend_t`. The netstack service alone cannot
   enumerate PCI by design and therefore stays on loopback with external
   network blocked. A trusted kernel/device-manager component must allocate
   coherent DMA with device-visible addresses and bind the backend.
2. **QEMU binary and configured build environment are unavailable.** No
   `qemu-system-x86_64` binary was found in this container, and native/cross
   build requires generated headers such as
   `bharat/uapi/syscall/generated/numbers.h` and `bharat/buildinfo.h` that are
   produced by the canonical build. QEMU boot, real PCI enumeration, and
   external ARP/UDP/ICMP traffic were not run. `main.c` syntax checking reached
   the generated syscall-number header after the include/type conflict fix.
3. **QEMU target device wiring.** The existing headless x86_64 QEMU target does
   not include a VirtIO-Net device entry in this workspace, so a later QEMU
   demonstration must add a NIC to the target profile and a service/client
   harness. This task did not edit target YAML or service wiring.
4. **001A blockers are preserved.** The capability authority resolver,
   shared-memory transfer capability adapter, service incarnation id from the
   startup ABI, RTOS 64-byte endpoint transport limit, and native service
   runtime execution remain unresolved from `BH-NET-RUNTIME-001A.md`.
5. **001B is not present.** No merged or branch 001B changes were found on
   latest `developer` `e25c343a`; this work is based directly on that commit
   plus the existing 001A changes.
6. **Native exchange remains unverified.** Host fixture ARP/UDP movement
   through the driver proves the local software contract only. Real hardware,
   QEMU, interrupts, DMA coherence, and external peers must be checked in an
   environment with the required build and emulator dependencies.
