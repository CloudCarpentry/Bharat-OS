---
title: Android Binder IOCTL Protocol Engine (Host-Testable Subset)
status: Active
owner: Kernel & Personalities Working Group
last_updated: 2026-12-31
tags:
  - android
  - binder
  - ioctl
  - compatibility
  - bionic
see_also:
  - ../../syscall/README.md
  - android_personality_architecture.md
---

# Android Binder IOCTL Protocol Engine

Work package `BH-ANDROID-P1-007B` adds a bounded, host-testable Binder UAPI
protocol layer in `core/personalities/compat/android/android_binder_protocol.c`.
It translates a supported subset of serialized Binder commands into the
hardened Binder core in `android_binder_dist.c`. It is not a second Binder
subsystem.

This is a host-side compatibility foundation. Host tests use fixture identities
and emulated user addresses. They do not prove Android/AOSP or Bionic runtime
compatibility.

## ABI and layout support

The decoder selects layouts by an explicit ABI value, not by the host pointer
size:

- 64-bit layouts: `x86_64`, `ARM64`, `RISC-V 64`.
- 32-bit layouts: `ARM32`, `RISC-V 32`.

Binder UAPI structures and command numbers follow the authoritative Linux
`uapi/linux/android/binder.h` definitions:

- `binder_write_read`: 48 bytes on 64-bit ABIs, 24 bytes on 32-bit ABIs.
- `binder_transaction_data`: 64 bytes on 64-bit ABIs, 40 bytes on 32-bit ABIs.
- `binder_version`: 4 bytes.
- 32-bit user pointers and sizes are bounds-checked against the 32-bit address
  space. All pointer/size additions are overflow-checked.
- `BINDER_VERSION` reports 8 for 64-bit ABIs and 7 for 32-bit ABIs.

## Supported operations

| Operation | Status | Notes |
|---|---|---|
| `BINDER_VERSION` | Implemented | Writes the ABI protocol version through the user-copy callback. |
| `BINDER_WRITE_READ` | Implemented subset | Validates the descriptor, copies streams in/out, maintains consumed bytes and backpressure. |
| `BINDER_SET_MAX_THREADS` | Implemented | Copies a bounded value (0..64). |
| `BINDER_SET_CONTEXT_MGR` | Implemented | One manager per device domain; requires a privileged SID and a configured service handle. |
| `BINDER_THREAD_EXIT` | Implemented | Marks the context thread exited; further WriteRead work fails closed. |
| `BC_TRANSACTION` | Implemented subset | Sync and one-way calls; inline payload up to 128 bytes; no object offsets or file descriptors. |
| `BC_REPLY` | Implemented subset | Reply is correlated through the server's bounded reply stack. |
| `BR_TRANSACTION` | Implemented subset | Delivered from the hardened core; payload is placed in the receiver's read buffer and referenced by `data.ptr.buffer`. |
| `BR_REPLY` | Implemented subset | Delivered only to the originating client context. |
| `BR_TRANSACTION_COMPLETE` | Implemented | Emitted for accepted transactions and replies with bounded pending count. |
| `BINDER_SET_IDLE_TIMEOUT`, `BINDER_SET_IDLE_PRIORITY`, `BINDER_GET_NODE_*`, `BINDER_SET_CONTEXT_MGR_EXT`, `BINDER_FREEZE*`, `BINDER_ENABLE_ONEWAY_SPAM_DETECTION`, `BINDER_GET_EXTENDED_ERROR` | Unsupported | Return explicit `ANDROID_BINDER_PROTO_ERR_UNSUPPORTED`. |
| Other `BC_*` commands (`BC_FREE_BUFFER`, reference/lifecycle/death/freeze/looper commands, `BC_*_SG`) | Unsupported | Return explicit `ANDROID_BINDER_PROTO_ERR_UNSUPPORTED`. |
| `BR_*` commands other than the three above | Not produced | Input streams only carry `BC_*` commands. |

## Security and lifecycle

- Caller PID/EUID/SID come from the trusted adapter context. Sender fields in
  the request stream are ignored.
- Handles are resolved through the context handle table or the per-domain
  context manager and then validated by the hardened core, including generation,
  ownership, rights and security policy.
- `binder`, `hwbinder` and `vndbinder` are separate protocol domains with
  separate handle tables, context manager slots and service-domain checks.
- Malformed streams are structurally validated before execution. Unsupported
  transfers (offsets, object tables, file descriptors) are rejected explicitly.
- No raw userspace pointers are retained in deferred transactions or replies.
  Payloads are copied into bounded inline storage.
- Payload copy-in, read-buffer copy-out and writeback failures are reported as
  faults. `android_binder_peek()` lets the protocol layer leave a transaction or
  reply queued until the user copies and the WriteRead descriptor update succeed.
- Node destruction invalidates handles, purges queued work through the core,
  and can be reported with `android_binder_protocol_notify_service_destroyed()`.

## Native IOCTL boundary status

`core/personalities/compat/linux/linux_syscall.c` no longer returns placeholder
success for Binder ioctls. All Binder commands on `/dev/binder`,
`/dev/hwbinder` and `/dev/vndbinder` now fail closed with `-ENOSYS`.

Remaining integration blockers for native execution:

- The Linux personality has no authenticated Android caller SID for a generic
  `bh_process_t`.
- There is no per-open Binder protocol context and device-domain lifecycle on
  the Linux fd table.
- Native user-copy and process-death integration have not been connected to the
  host-testable adapter.

The integration entry point is `android_binder_protocol_ioctl()`. A native
caller must initialize `android_binder_protocol_t` with a trusted identity and
real user-copy callbacks before enabling the boundary.

## Bounds and host measurements

- Maximum write buffer: 2048 bytes per call.
- Maximum read buffer: 2048 bytes per call.
- Inline transaction payload limit: 128 bytes (`ANDROID_BINDER_INLINE_PAYLOAD_MAX`).
- Maximum wire handles per context: 32.
- Maximum pending calls: 32; reply stack depth: 8; pending replies per client: 8.
- Static protocol state: 2404 bytes. Protocol context: 6936 bytes on the
  x86_64 host build (caller-allocated).
- Host measurement on this build: 10,000 serialized transaction/reply cycles
  in about 36.8 ms, about 3.68 microseconds per four-ioctl cycle. This is a
  host fixture measurement, not guest or device throughput.
