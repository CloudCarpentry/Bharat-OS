# Bounded AT Command Transaction Client

Status: Implemented (host-tested client only; no runtime integration yet)
Owner: Mobile Working Group
Related: [Native Bharat Mobile OS Architecture](README.md),
[AT_RESPONSE_PARSER.md](AT_RESPONSE_PARSER.md),
[MODEM_STATUS_MONITOR.md](MODEM_STATUS_MONITOR.md), BH-TEL-001B (#1373)

## Purpose

`core/drivers/modem/at_transaction_client.c` adds one bounded command
transaction layer over the streaming parser in
`core/drivers/modem/at_response_parser.c`. It sends one command at a time,
classifies echo, solicited response lines, final result codes, and
unsolicited result codes (URCs), and fails closed into a recovery state after
timeout, cancellation, malformed/oversized input, or transport errors.

The code is freestanding C. It uses no heap allocation, locks, syscalls, or OS
calls, and it has no runtime dependency on the telephony service.

## API and Memory Usage

The public contract is in `core/drivers/modem/at_transaction_client.h`.

- `bh_at_tx_client_t` is caller-owned. It embeds one `bh_at_parser_t`, one
  command buffer (`BH_AT_CMD_MAX`, 128 bytes), one response buffer
  (`BH_AT_RESPONSE_MAX`, 256 bytes), one solicited prefix buffer
  (`BH_AT_PREFIX_MAX`, 24 bytes), transport and URC callback pointers, two
  monotonic timestamps, counters, and state bytes.
- `bh_at_tx_init()` clears state and binds transport and URC callbacks.
- `bh_at_tx_start()` starts one command with a caller-provided monotonic
  deadline (`now_ms + timeout_ms`). It returns `BH_AT_TX_STATUS_BUSY` if a
  command is active or recovery is incomplete.
- `bh_at_tx_poll()` advances the active command with bounded work: at most
  `BH_AT_TX_FRAGMENT_MAX` (32) bytes written and 32 bytes read per call.
  The caller supplies monotonic time and decides the polling cadence. There is
  no busy loop inside the client.
- `bh_at_tx_cancel()` cancels an active command and enters recovery.
- `bh_at_tx_resync()` drains and discards input until no byte arrives for the
  caller-provided `quiet_ms`. It returns `OK` only when the client is back in
  `BH_AT_TX_STATE_IDLE`; `BUSY` means the caller must poll again.
- Accessors report state, result, CME/CMS error code, URC count, echo count,
  and the bounded response text (`\n`-separated lines).

Memory is fixed and caller-owned per client: 616 bytes on this 64-bit host
(about 500 bytes on a 32-bit target), plus one 32-byte stack fragment in
`bh_at_tx_poll()` and one in `bh_at_tx_resync()`. The response buffer holds at most 255 text bytes plus a
terminating NUL. No heap allocation is used.

The transport contract is a pair of freestanding callbacks:
`write(ctx, data, len)` and `read(ctx, data, max_len)`. They return the number
of bytes moved (`0..len`, `0..max_len`) or a negative value on I/O error.
Short writes and short reads are supported. A serial provider or fake serial
in host tests can implement these callbacks directly.

## State Model

| State | Meaning |
|---|---|
| `BH_AT_TX_STATE_IDLE` | Ready for a new command. |
| `BH_AT_TX_STATE_SENDING` | Writing command bytes; short writes continue on later polls. |
| `BH_AT_TX_STATE_WAITING` | Command fully written; reading response lines. |
| `BH_AT_TX_STATE_DONE` | Final code received; result is available. A new command may start. Polling in `DONE` still drains the transport in bounded fragments so late URCs reach the callback. |
| `BH_AT_TX_STATE_NEEDS_RESYNC` | Failed or cancelled; new commands are refused until `bh_at_tx_resync()`. |
| `BH_AT_TX_STATE_RESYNCING` | Draining input and waiting for the quiet period. |

## Response Classification

For each completed line during an active transaction:

1. Final codes `OK`, `ERROR`, `+CME ERROR: <n>`, `+CMS ERROR: <n>` complete
   the transaction and set result `OK`, `ERROR`, `CME_ERROR`, or `CMS_ERROR`
   with the numeric error code when present.
2. A line that exactly equals the command text without the trailing CR is an
   echo. It increments the echo count and is not stored as response text.
3. A line that starts with the caller-provided `solicited_prefix` (for
   example `+COPS:` for `AT+COPS?`) is a solicited response and is stored in
   the response buffer. This check runs before the parser's URC
   classification so command-specific response prefixes are not mistaken for
   URCs.
4. Other lines that the parser classifies as URCs are counted and passed to
   the URC callback. They do not finish the transaction.
5. Other non-final lines are stored as solicited/info response lines.

The parser classifies fixed prefixes such as `+COPS:`, `+CSQ:`, or `+CREG:`
as URC prefixes. The transaction client therefore needs the caller to pass
the expected prefix for query commands. If an asynchronous URC uses the same
prefix as the active command's response, the client cannot tell them apart
over a raw AT stream; it treats the line as solicited. Callers must avoid
issuing a query while an unsolicited report with the same prefix is expected,
or use a modem configuration that distinguishes them. Likewise, an unknown
`+XXX:` line that is not in the parser's URC list and does not match the
solicited prefix is stored as an info line, not delivered as a URC.

## Failure, Timeout, and Resynchronization

- The deadline is checked at the start of each poll. When `now_ms` reaches
  `deadline_ms`, the transaction result becomes `TIMEOUT`, the parser resets,
  and the state becomes `NEEDS_RESYNC`.
- Cancellation sets result `CANCELLED` and enters `NEEDS_RESYNC`.
- Parser line overflow, malformed bytes, response buffer overflow, or a
  negative transport return set the matching failure result and enter
  `NEEDS_RESYNC`.
- While in `NEEDS_RESYNC` or `RESYNCING`, `bh_at_tx_start()` returns `BUSY`.
- `bh_at_tx_resync(client, now_ms, quiet_ms)` reads and discards up to 32
  bytes per call. Each received byte resets the quiet timer to `now_ms`.
  Recovery completes only after a call reads zero bytes and `quiet_ms` has
  elapsed since the last received byte (or since recovery began when no bytes
  arrive). On completion the parser resets and the client enters `IDLE`.
  `quiet_ms` must stay the same during one recovery and must be greater than
  zero.
- A late reply that arrives during recovery is drained and cannot complete a
  later transaction. A reply delayed beyond the quiet period is
  indistinguishable from a reply to the next command over a plain AT byte
  stream. Callers must choose `quiet_ms` longer than the modem's worst-case
  late-reply delay, and should prefer echo-enabled operation.

## Limitations

- The client manages exactly one in-flight command. There is no queue,
  retry policy, multi-line prompt handling, or `S3`/`S4` terminator
  configuration beyond CR to terminate and CR/LF to parse lines.
- Input lines are limited to `BH_AT_LINE_MAX - 1` (127) printable ASCII
  bytes; stored response text is limited to 255 bytes.
- URCs are only observable through the callback (and count); they are not
  stored in the response buffer. If `on_urc` is `NULL`, lines are counted
  but no payload is kept.
- No modem communication, SIM access, calls, hardware qualification, or
  telephony service integration is performed. This is a host-tested
  building block only.

## Tests

Host tests live in `quality/tests/mobile/host/test_at_transaction_client.c`
and are registered as `host_test_at_transaction_client` in
`quality/tests/host/CMakeLists.txt` with labels `mobile;driver`. Fake serial
callbacks and a test-controlled monotonic clock cover fragmented echo, partial
writes and reads, interleaved URCs, command-specific solicited prefixes,
OK/ERROR/CME/CMS completion, parser and response buffer overflow, malformed
bytes, timeout, late-reply rejection, cancellation, blocked writes, transport
I/O errors, invalid arguments, and repeated transactions.

## Future SIM7600 Integration

A future SIM7600 backend can implement `bh_at_tx_ops_t` over its serial
transport and map `bh_modem_backend_ops_t` operations to transaction client
calls. The caller owns the poll loop, monotonic clock source, and URC
handling. Wiring the client into `mobile_telephony` remains a separate task;
the simulated backend and fail-closed physical backend are unchanged.
