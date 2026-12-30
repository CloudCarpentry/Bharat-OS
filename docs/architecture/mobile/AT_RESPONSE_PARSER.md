# Bounded AT Response Parser

Status: Implemented (host-tested parser only; no runtime integration yet)
Owner: Mobile Working Group
Related: [Native Bharat Mobile OS Architecture](README.md), BH-TEL-001A (#1359),
[AT_TRANSACTION_CLIENT.md](AT_TRANSACTION_CLIENT.md),
[MODEM_STATUS_MONITOR.md](MODEM_STATUS_MONITOR.md)

## Purpose

`core/drivers/modem/at_response_parser.c` is the first bounded parsing block for
future SIM7600 and generic AT modem integration. It turns a raw byte stream
into classified AT response lines without dynamic allocation, locks, syscalls,
or OS dependencies. It is freestanding C suitable for userland service or
kernel-adjacent driver use when compiled with a freestanding C library.

## API and Memory Usage

The public contract is in `core/drivers/modem/at_response_parser.h`.

- `bh_at_parser_t` is caller-owned and contains one fixed line buffer of
  `BH_AT_LINE_MAX` (128) bytes plus a length and state byte.
- `bh_at_parser_init()` / `bh_at_parser_reset()` clear all state.
- `bh_at_parser_feed()` consumes one raw byte and returns one completed-line
  event when a CR or LF terminator arrives.
- `bh_at_parser_finish()` detects a pending unterminated line and resets the
  parser for the next response.
- `bh_at_parser_pending_len()` reports buffered bytes of the current line.

Memory is approximately 132 bytes per parser on a 32-bit target (128-byte line
buffer, 16-bit length, two state bytes, alignment padding). The event's `line`
pointer aliases the parser buffer and stays valid only until the next feed or
reset call. No heap allocation is used.

## Supported Responses

Final result codes:

| Line | Event kind | Notes |
|---|---|---|
| `OK` | `BH_AT_EVENT_FINAL_OK` | Exact match |
| `ERROR` | `BH_AT_EVENT_FINAL_ERROR` | Exact match |
| `+CME ERROR: <n>` | `BH_AT_EVENT_FINAL_CME_ERROR` | Numeric code parsed; non-numeric text yields `BH_AT_ERROR_CODE_UNKNOWN` |
| `+CMS ERROR: <n>` | `BH_AT_EVENT_FINAL_CMS_ERROR` | Numeric code parsed; non-numeric text yields `BH_AT_ERROR_CODE_UNKNOWN` |

Unsolicited result codes (URCs), classified as `BH_AT_EVENT_URC`:

- Single-line codes: `RING`, `NO CARRIER`, `NO ANSWER`, `BUSY`, `RDY`,
  `SMS Ready`, `Call Ready`.
- Prefixed codes: `+CMTI:`, `+CMT:`, `+CDS:`, `+CDSI:`, `+CREG:`, `+CGREG:`,
  `+CEREG:`, `+CSQ:`, `+CPIN:`, `+CIPRXGET:`, `+PDP:`, `+CGATT:`, `+COPS:`,
  `+CUSD:`, `+CLIP:`, `+CCWA:`.

Other complete printable lines are reported as `BH_AT_EVENT_INFO` (for example
`CONNECT 115200` or command payload lines). Empty lines are ignored.

## Stream Handling and Recovery

- Fragmented input is supported; a line emits its event only on CR or LF.
- CR, LF, and CRLF all terminate a line. A CRLF pair produces one event; the
  following LF is an ignored empty line.
- Only printable 7-bit ASCII (0x20 to 0x7E) is allowed in a line.
  NUL, control bytes, DEL, and bytes above 0x7E return `BH_AT_ERR_MALFORMED`
  once; the rest of that line is discarded up to the next CR/LF.
- A line longer than `BH_AT_LINE_MAX - 1` bytes returns `BH_AT_ERR_OVERFLOW`
  once without overrunning the buffer; the rest of that line is discarded up
  to the next CR/LF. The next line parses normally.
- URCs and final codes can interleave freely. Each produces its own event in
  stream order.
- `bh_at_parser_finish()` returns `BH_AT_ERR_INCOMPLETE` for a partial line or
  an unfinished discarded line, then resets the parser so the next response
  starts clean.

## Limitations

- The parser does not correlate responses to commands, manage command
  lifecycles, timeouts, cancellation, or state machines. Those are provided
  separately by [AT_TRANSACTION_CLIENT.md](AT_TRANSACTION_CLIENT.md), which
  reuses this parser.
- It does not parse URC payload fields or info-line payload fields. Callers
  parse fields from the returned line text.
- Recognized URC prefixes are a fixed documented set. Unknown `+XXX:` lines
  are reported as `BH_AT_EVENT_INFO`, not `BH_AT_EVENT_URC`.
- A CR inside a line always terminates the line; there is no quoting or
  escape handling. AT lines do not need it.
- This component performs no modem communication, SIM access, calls, or
  hardware qualification. It makes no claim about physical modem behavior.

## Future SIM7600 Integration

A future SIM7600 backend can implement `bh_modem_backend_ops_t` from
`interface/contracts/mobile/modem_backend.h` and feed UART bytes into
`bh_at_parser_feed()`. The transport layer owns the serial read loop,
timeouts, and command matching; the parser provides bounded line
classification for final codes and interleaved URCs. The parser is not wired
into `mobile_telephony` yet, so the existing simulated backend and fail-closed
physical backend are unchanged.

## Tests

Host tests live in `quality/tests/mobile/host/test_at_response_parser.c` and
are registered as `host_test_at_response_parser` in
`quality/tests/host/CMakeLists.txt`. They cover positive final codes, CME/CMS
codes, fragmented input, CR/LF variants, interleaved URCs, malformed bytes,
oversized lines, overflow/malformed recovery, incomplete input, and reset.
