# lib/ipc

## Purpose
Higher-level IPC wrapper above raw syscall/URPC. Reduces boilerplate across every service by defining endpoint request/reply, async URPC channels, message schemas, and timeout/cancellation behaviors.

## Dependencies
- **May depend on:** `lib/cap` (if absolutely needed for passing capabilities), standard C library headers.
- **Must not depend on:** `lib/runtime`, `services/*`, `subsys/*`, `ui/*`.
- **Must not use:** direct kernel-private headers.

## Planned Public API
- `bharat_ipc_endpoint_t`
- `bharat_ipc_msg_header_t`
- `bharat_ipc_send`
- `bharat_ipc_recv`
- `bharat_ipc_call` (Request-reply wrapper)

## Immediate TODOs
- Expand async APIs and cancellation model.
- Introduce zero-copy buffer descriptors.
- Add richer capability-transfer envelope fields for public API.

## Status
V1 supports data-only send/receive over the existing endpoint syscall path.
Receive clears serialized `capability_transfer` and `reply_endpoint` integers:
these are untrusted wire data and do not establish authority. The wrapper declines
incoming capabilities through the kernel's NULL cap sink and rejects the transfer
flag. Unknown flags are rejected; decoded outputs publish only after validation.

`bharat_ipc_call[_ex]` sends the request together with the right to answer it, and waits
for the answer on a reply endpoint. A program keeps two reply endpoints for later calls
(one on 32-bit targets). Each serves one destination only, so that no service can answer
for another, and it is closed when a call fails or times out, so that a late answer cannot
be taken for that to a later call. One system call sends the request and waits.

A service has to close the reply capability after it has answered.
`bharat_ipc_answer_and_recv()` answers, closes it and waits for the next request in one
system call, which is the fastest way to serve requests. Its result is only about the next
request: whether the client took the answer is not reported. Plain send/receive timeouts remain scheduler ticks;
`TIME_GET` returns nanoseconds and cannot supply their conversion implicitly.
Transport status decoding uses public native `BH_ERR_*` values, after the
kernel's IPC-to-native translation, rather than the distinct internal IPC enum.
Service status aliases currently coalesce timeout/interruption into internal
error; no more precise public service status is invented here.

The wire unit tests verify refusal, serialized-handle stripping, NULL cap sink,
unchanged outputs on failure, 10,000 timed out calls that leave nothing behind, and
when a reply endpoint is used again. They mock
transport and do not qualify authenticated IPC or guest service integration.
