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

Work packages `BH-ANDROID-P1-007B` and `BH-ANDROID-P1-007C` add a bounded,
host-testable Binder UAPI protocol layer in
`core/personalities/compat/android/android_binder_protocol.c`. It translates a
supported subset of serialized Binder commands into the hardened Binder core in
`android_binder_dist.c`. It is not a second Binder subsystem.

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
| `BINDER_THREAD_EXIT` | Implemented | Exits the calling thread record, fails its pending replies with `BR_FAILED_REPLY`, and leaves the context alive. |
| `BC_TRANSACTION` | Implemented subset | Sync and one-way calls; inline payload up to 128 bytes; supported object-offset table subset; file descriptors unsupported. |
| `BC_REPLY` | Implemented subset | Reply is correlated through the originating thread's bounded reply frame; supported object translation subset. |
| `BR_TRANSACTION` | Implemented subset | Delivered from the hardened core; payload is placed in the receiver's read buffer and referenced by `data.ptr.buffer`. |
| `BR_REPLY` | Implemented subset | Delivered only to the originating client context and call token; expired replies become `BR_FAILED_REPLY`. |
| `BR_TRANSACTION_COMPLETE` | Implemented | Emitted for accepted transactions and replies with bounded pending count. |
| `BR_DEAD_REPLY` | Implemented subset | Emitted to a pending client when the target service or manager context is destroyed. |
| `BR_FAILED_REPLY` | Implemented subset | Emitted for failed pending calls, thread exit, client death and stale call tokens. |
| `BINDER_SET_IDLE_TIMEOUT`, `BINDER_SET_IDLE_PRIORITY`, `BINDER_GET_NODE_*`, `BINDER_SET_CONTEXT_MGR_EXT`, `BINDER_FREEZE*`, `BINDER_ENABLE_ONEWAY_SPAM_DETECTION`, `BINDER_GET_EXTENDED_ERROR` | Unsupported | Return explicit `ANDROID_BINDER_PROTO_ERR_UNSUPPORTED`. |
| `BC_FREE_BUFFER` | Implemented | Frees a receiver-owned transaction buffer; duplicate and unauthorized release rejected. |
| `BC_ACQUIRE`, `BC_RELEASE`, `BC_INCREFS`, `BC_DECREFS` | Implemented subset | Strong/weak reference accounting with overflow/underflow, ownership and stale-handle checks. |
| `BC_REGISTER_LOOPER`, `BC_ENTER_LOOPER`, `BC_EXIT_LOOPER` | Implemented subset | Bounded worker-thread records and lifecycle transitions. |
| `BC_*_SG`, file-descriptor transfer, freeze, scatter-gather, HMEM and unsupported death/freeze commands | Unsupported | Return explicit `ANDROID_BINDER_PROTO_ERR_UNSUPPORTED`. |
| `BR_*` commands other than the three above | Not produced | Input streams only carry `BC_*` commands. |

## Context, thread and ownership lifecycle (007C)

- Contexts are registered in a bounded table of 32 slots. A returned context ID
  token encodes slot and generation (`(generation << 8) | (slot + 1)`).
  Destroyed tokens are rejected with `ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT`,
  including after the same storage slot is reused.
- `android_binder_protocol_close()` and
  `android_binder_protocol_destroy()` are idempotent. Closing a client purges
  its queued core transactions and fails its outstanding calls without resetting
  the global protocol state. Closing a context-manager context removes its
  service node, service-domain registrations and queued work for that service.
- `android_binder_protocol_process_exit()` performs bounded per-process cleanup
  and notifies only contexts owned by the terminating PID.
- Deferred core transactions store `(client context ID, call token, thread ID)`
  instead of raw context pointers. Reply frames are per server thread and per
  call token. Late, duplicate, stale or cross-client replies fail closed and
  never reach another client.
- Each context tracks up to 8 bounded thread records (primary thread ID 1 and
  registered worker threads). Exiting one thread fails only that thread's
  pending calls and does not close the process context.
- Pending failure delivery is bounded to 8 records per queue
  (`ANDROID_BINDER_PROTO_MAX_PENDING_FAILURES`). Overflow drops the oldest
  bounded failure record rather than blocking the protocol engine.

### Synchronization contract

The host protocol engine uses one bounded non-blocking global protocol
serialization point (`__atomic_exchange_n` try-lock, released with an atomic
store). A collision returns `ANDROID_BINDER_PROTO_ERR_BUSY` immediately; the
engine never spins, sleeps or waits while holding the lock. Host tests retry on
`BUSY`.

This serialization point defines the host protocol ownership contract and makes
the bounded data structures internally consistent in host tests. Linux futexes
and pthread mutexes are not used inside the protocol engine. Atomic try-lock
serialization on the host is not a proof of production SMP safety, priority
inheritance or cross-core scalability; native integration still needs a kernel
locking and wait-queue design.

### Host-testable fd adapter

`android_binder_fd.c` prepares the native open/dup/close/IOCTL lifecycle without
wiring it into the Linux syscall boundary. It supports `binder`, `hwbinder` and
`vndbinder` domains, a bounded table of 16 descriptors and 8 open files with up
to 8 references per file, per-open protocol context association, duplicated
reference tracking, final-close context cleanup, process-exit cleanup and
explicit negative Linux errno translation. Caller-supplied PID/UID/SID remain
unauthenticated compatibility metadata.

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
real user-copy callbacks before enabling the boundary. The host fd adapter is
not a substitute for Linux fd-table, user-copy and death-notification wiring,
and it does not authenticate caller identity.

## Bounds and host measurements

- Maximum write buffer: 2048 bytes per call.
- Maximum read buffer: 2048 bytes per call.
- Inline transaction payload limit: 128 bytes (`ANDROID_BINDER_INLINE_PAYLOAD_MAX`).
- Maximum wire handles per context: 32.
- Maximum registered contexts: 32 (`ANDROID_BINDER_PROTO_MAX_CONTEXTS`).
- Maximum pending calls: 32; reply stack depth: 8; pending replies per client: 8.
- Maximum threads per context: 8 (`ANDROID_BINDER_PROTO_MAX_THREADS`); primary thread ID 1 is registered automatically.
- Maximum pending failure records per queue: 8 (`ANDROID_BINDER_PROTO_MAX_PENDING_FAILURES`).
- FD adapter: 16 descriptors, 8 open files, 8 references per open file.
- Static protocol state: 6352 bytes. Protocol context:
  8088 bytes on the x86_64 host build. Thread record: 16 bytes; up to 8
  records per context (128 bytes, inline in the context, no per-thread heap
  allocation). FD adapter table: 64968 bytes.
- 007D lifecycle benchmark: 10,000 repeated transaction/reply cycles
  measured about 47.3 ms (about 4.73 microseconds per cycle,
  about 211,000 cycles/sec) on the host build. ASan/UBSan and TSan runs of
  the three Binder host tests passed.
- Host pthread concurrency tests (4 clients with 1 worker; 2 clients with 2
  workers) passed repeated runs with zero errors and completed all replies.
  Non-sanitized host throughput was about 35,915 tx/sec for the first scenario
  and about 18,727 tx/sec for the second in the recorded run. TSan completed
  both scenarios without a report. These are host fixture measurements, not
  guest, device or SMP kernel throughput.

## Verification and test limitations

- Host lifecycle tests cover repeated context destroy/reuse, stale tokens,
  client and server death with pending calls, late/duplicate replies,
  context-manager replacement, thread exit without process exit, multi-client
  and multi-worker reply isolation, cross-domain rejection, resource
  exhaustion and recovery, descriptor close/dup/final-reference cleanup,
  copy failure during shutdown, randomized lifecycle operations and 10,000
  transaction/reply cycles.
- GCC ASan/UBSan passed the Binder core, protocol, lifecycle and concurrency
  host tests. ThreadSanitizer completed the concurrency test without a report.
- Host tests use emulated user-copy arenas, fixture identities and serialized
  protocol calls. They do not execute native Binder in a guest kernel and do
  not establish production SMP safety.
