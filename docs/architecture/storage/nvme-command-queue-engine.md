---
title: Portable NVMe Command, Queue and Namespace Engine
status: Implemented (host-verified foundation)
owner: Storage Working Group
last_updated: 2027-01-02
tags:
  - docs
  - architecture
  - storage
  - nvme
see_also:
  - README.md
  - adaptive-io-fabric.md
---

# Portable NVMe Command, Queue and Namespace Engine (BH-STORAGE-P0-006A)

## 1. Scope

This work replaces the incomplete NVMe command/queue scaffolding with a portable,
bounded, host-qualified foundation. It contains only protocol codecs, a queue
engine, request lifecycle tracking, namespace parsing, a block adapter
foundation, and a host-only simulated controller.

It does **not** implement PCI binding, MMIO controller initialization, native
DMA mapping, IOMMU programming, interrupts, or QEMU NVMe integration. Those
remain for the subsequent native integration task. None of the results below
claim physical NVMe hardware functionality.

## 2. Module layout

All production-facing modules are freestanding C11 with no host-library
dependency and live in `core/drivers/storage/nvme/`:

| Module | Purpose |
|---|---|
| `nvme_protocol.h/.c` | 64-byte SQE and 16-byte CQE codecs, status/phase helpers, command constructors, capability/field/reserved-bit validation, bounded PRP validation, CPU-pointer/DMA-address descriptor separation. |
| `nvme_namespace.h/.c` | Bounded Identify Controller, Identify Namespace and Active Namespace List parsing; LBA-format extraction; capacity and MDTS overflow checks. |
| `nvme_queue.h/.c` | Caller-memory submission/completion queue engine: SQ/CQ indices, phase tags, wraparound, multiple queues, CID ownership, saturation/backpressure, request states, timeout/cancel tracking, quiesce/reset cleanup, removal. |
| `nvme_block.h/.c` | Preparation of Bharat-OS `io_request_t` read/write/flush operations into NVMe commands with checked LBA ranges, transfer limits, read-only enforcement, PRP attach, and status translation. |
| `nvme_sim.h/.c` | Host-only deterministic controller model. Not linked into the production driver library. |

Legacy scaffolding in `nvme_core.h/.c`, `nvme_admin.c`, `nvme_regs.h`, and
`nvme_mock.h` remains link-compatible, but the mock-success behavior was
removed. `nvme_controller_init`, `nvme_admin_identify` and
`nvme_submit_mock_cmd` now fail closed. The old `nvme_queue_t` scaffold type was
renamed to `nvme_scaffold_queue_t`; the real queue type is in `nvme_queue.h`.
`core/kernel/include/fs/nvme_poll.h` remains an unimplemented polling-interface
header and was not changed by this task.

### Historical mock dependency

`quality/tests/host/drivers/test_nvme_init_mock.c` previously asserted that the
scaffold fabricated Identify data and advanced fake queue pointers. That test
was the only host consumer found. It was updated to assert honest failure.
No target was found that depends on pretend-success behavior.

## 3. Protocol and command contract

- Submission Queue Entry: fixed 64 bytes, little-endian encoding.
- Completion Queue Entry: fixed 16 bytes; bit 0 of the status field is the phase
  tag, bits 8:1 are the status code, bits 11:9 are the status type, bit 15 is DNR.
- Command IDs are allocated by the queue engine as `slot + 1`, unique among
  outstanding commands.
- Admin and NVM opcode spaces overlap (`0x00..0x02`). Validation therefore takes
  queue context (`nvme_cmd_validate_ctx`, `nvme_cmd_validate_basic_ctx`). The
  context-free helpers infer admin vs I/O context from opcode fields for standalone
  codec callers.
- Supported constructors: Identify Controller, Identify Namespace, Identify
  Active Namespace List, Create/Delete I/O SQ, Create/Delete I/O CQ, NVM Read,
  NVM Write, Flush.
- Reserved flag bits, metadata pointers, SGL/PSDT, unsupported opcodes and
  unsupported capabilities are rejected.
- PRP validation supports a single page or two pages (no PRP list). PRP1 may be
  offset within a page; PRP2 must be page-aligned and is required when the
  transfer crosses a page. Lengths larger than two pages are rejected.
- CPU pointers live only in `nvme_data_descriptor_t`. Commands receive only
  64-bit device-visible DMA addresses; no CPU pointer is cast into a command by
  the engine.

## 4. Queue and request lifecycle contract

Queue memory is caller-provided and must be SQ-aligned (64 bytes) and
CQ-aligned (16 bytes). Depth is configurable from 2 to 65535. The engine never
performs allocation, MMIO, or doorbell access directly; optional callbacks let a
transport ring doorbells and observe terminal request states.

Request states: `FREE`, `PENDING`, `SUBMITTED`, `COMPLETED`, `FAILED`,
`TIMED_OUT`, `CANCELLED`, `CANCELLING`.

Ownership rules:

- The host must not overwrite a SQ slot whose command the controller has not
  consumed. The engine tracks pending SQ entries separately and rejects
  submission when the queue or CID space is full.
- Completion ownership is tracked by CID and CQ phase. Entries with an old
  phase are ignored; wrong SQ ID / SQ head returns `CQ_CORRUPT`; unknown CID
  returns `NOT_FOUND`; completions for already-terminal CIDs return `DUPLICATE`.
- Out-of-order completion is supported because completion lookup is by CID.
- Timeout marks a request `TIMED_OUT` and notifies the caller, but does **not**
  release the CID or buffers: timeout alone is not proof that DMA stopped.
- Cancellation of an in-flight request records `CANCELLING` and returns `BUSY`;
  the controller's completion decides the final state. Cancellation of a
  not-yet-visible request is immediate.
- Quiesce blocks new submissions. `reset_cleanup` is allowed only after quiesce
  (or removal), fails outstanding requests with an aborted-due-to-reset
  completion, clears SQ/CQ memory, resets both phase tags to 1 and returns the
  queue to active. Removal fails outstanding requests, blocks further access and
  requires cleanup to release the queue.
- A late valid completion for a timed-out request is reported as stale, but
  proves the controller finished with the command, so the held slot is released.

## 5. Namespace parsing contract

- Identify responses must be at least 4096 bytes.
- Controller parser extracts VID/SSVID, trimmed serial/model/firmware, MDTS,
  queue-depth exponents, MAXCMD, namespace count, ONCS feature bits and VWC.
- Namespace parser extracts NSID, NSZE/NCAP/NUSE, NLBAF, FLBAS, all up-to-64 LBA
  formats, active logical block size, capacity bytes and MDTS-derived transfer
  limit. It supports 512, 1024, 2048 and 4096-byte logical blocks, and checks
  all capacity/transfer arithmetic for overflow.
- Active Namespace List parser is bounded by caller capacity and the 4096-byte
  Identify buffer; it never reads past the caller output array. Duplicate IDs,
  `0xFFFFFFFF` entries and malformed lengths are rejected.

## 6. Block adapter contract

The adapter reuses `bharat/io/block.h` (`io_request_t`, `io_status_t`,
`io_opcode_t`) without adding another storage framework. It checks:

- valid geometry, namespace ID and block size;
- non-zero block count and block count <= 65536 (NVMe NLB field);
- `lba + block_count <= block_count_total` without overflow;
- `block_count * block_size` within `UINT32_MAX` and the configured transfer
  limit;
- write rejection when read-only (`PERMISSION_DENIED`);
- flush capability, flush allowed on read-only devices;
- descriptor length/PRP validation before attach;
- NVMe completion status to block I/O status translation.

It does not submit commands or map DMA.

## 7. Simulated controller

The host-only model supports:

- Identify Controller / Namespace / Active Namespace List payloads;
- admin Create/Delete SQ/CQ acknowledgement against attached queue presence;
- multiple attached queues;
- NVM read/write/flush against caller storage;
- explicitly registered DMA regions (no CPU-pointer identity casting);
- delayed and out-of-order completion via virtual time and per-operation delay;
- queue saturation and CQ backpressure;
- injected invalid/duplicate completions;
- injected backend failures;
- reset with quiesce/cleanup contract;
- removal with outstanding-request failure and blocked new work.

## 8. Verification evidence

Environment: native GCC on x86_64 Linux. CMake, Ninja, Clang, QEMU and cross
toolchains were not installed in this workspace.

| Gate | Command / method | Result |
|---|---|---|
| Strict GCC compile of engine and legacy modules | `gcc -std=c11 -ffreestanding -Wall -Wextra -Werror -Wpedantic -Wconversion -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wcast-align -Wwrite-strings -O2 -c ...` | PASS |
| Protocol/namespace/block tests | direct GCC build and run of `test_nvme_protocol.c` | PASS (4 sections) |
| Queue + simulated controller tests | direct GCC build and run of `test_nvme_queue.c` | PASS (11 sections) |
| Legacy mock honest-failure test | direct GCC build and run of `test_nvme_init_mock.c` | PASS |
| 100,000 deterministic malformed-input iterations | `test_nvme_stress.c` | PASS |
| 20,000 randomized queue lifecycle operations | `test_nvme_stress.c` (13,810 submits completed, 5,516 writes, 6,889 reads checked, 1,405 flushes, final storage == model) | PASS |
| ASan + UBSan | `-fsanitize=address,undefined -fno-sanitize-recover=all` on protocol, queue and stress tests | PASS |
| Existing storage regressions | direct GCC builds/runs of `test_storage_cache.c`, `test_storage_lifecycle.c`, `test_virtio_blk.c` (with temporary generated `bharat/io_config.h` equivalent to CMake BALANCED policy) | PASS |
| CMake/CTest integration | CMake not installed in workspace | BLOCKED |
| Five-target QEMU matrix / cross build | not applicable to host-only foundation; toolchains/emulator absent | NOT_RUN |
| Native PCI/MMIO/DMA/QEMU NVMe | deferred to follow-up task | NOT_RUN |

The sanitizer run found and fixed one out-of-bounds read in
`nvme_parse_ns_list` when the caller's output capacity was smaller than the
list length. The parser now returns `NVME_CODEC_OUT_OF_RANGE` without reading
past the capacity.

## 9. Host software performance measurements

Measured with `bench_nvme_engine.c` compiled with GCC `-O2` in this workspace.
These are **host software processing measurements only**; they are not physical
SSD throughput.

Queue engine loopback (submit + fetch + complete + poll, 200,000 operations per
depth):

| Queue depth | ns/op | Software ops/s | Queue + SQ + CQ + request-table memory |
|---:|---:|---:|---:|
| 16 | 44.5 | 22,456,448 | 2,280 bytes |
| 64 | 73.0 | 13,695,892 | 8,808 bytes |
| 256 | 122.7 | 8,152,598 | 34,920 bytes |
| 1024 | 380.3 | 2,629,544 | 139,368 bytes |

`sizeof(nvme_request_t)` = 56 bytes on this x86_64 build. Queue memory excludes
allocator and alignment padding; actual caller allocations must be 64-byte SQ
and 16-byte CQ aligned.

Simulated block I/O (includes queue engine, simulated controller and host copy):

| Workload | ns/op | host ops/s | host copy rate |
|---|---:|---:|---:|
| Sequential read, 4 KiB, depth 64 | 2,136.2 | 468,125 | 1,828.6 MiB/s |
| Random read, 512 B, depth 64 | 1,127.1 | 887,259 | 433.2 MiB/s |

Compiled module size (GCC `-O2` objects, `size` output; all have 0 data and
0 bss):

| Object | text bytes |
|---|---:|
| `nvme_protocol.c.o` | 4,470 |
| `nvme_namespace.c.o` | 2,224 |
| `nvme_queue.c.o` | 5,124 |
| `nvme_block.c.o` | 1,408 |
| Production subtotal | 13,226 |
| `nvme_sim.c.o` (host test model only) | 6,234 |

## 10. Boundaries and non-goals confirmed

No changes were made to the scheduler, CPU admission, ADR-056 work, PCI
discovery, DMA/IOMMU infrastructure, FAT32, GPT/MBR partition code, USB xHCI,
TCP/IP, desktop GUI, or syscall/capability ABI.

## 11. Follow-up work

- Native PCI/MMIO controller binding, doorbell programming and interrupt/polling
  integration.
- DMA/IOMMU mapping that fills `nvme_data_descriptor_t` with device-visible
  addresses and pins caller buffers.
- PRP lists for transfers larger than two pages.
- Production block-driver registration and capability integration.
