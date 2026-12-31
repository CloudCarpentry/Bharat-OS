# Bounded Modem Status Monitor

Status: Implemented (host-tested driver library only; no runtime integration yet)
Owner: Mobile Working Group
Related: [Native Bharat Mobile OS Architecture](README.md),
[AT_TRANSACTION_CLIENT.md](AT_TRANSACTION_CLIENT.md),
[AT_RESPONSE_PARSER.md](AT_RESPONSE_PARSER.md), BH-TEL-004A (parent #1348)

## Purpose

`core/drivers/modem/modem_status_monitor.c` provides bounded SIM readiness,
network registration, roaming, operator information, and signal strength
management for AT modems. It builds on the bounded AT transaction client in
`at_transaction_client.h` and the streaming parser in `at_response_parser.h`.

The module is freestanding C. It uses caller-owned fixed buffers and has no
heap allocation, locks, syscalls, OS dependencies, or unbounded busy polling.
It is a host-tested driver block only. It does not perform real modem, SIM, or
cellular hardware qualification and is not wired into `mobile_telephony`.

## API and Memory Usage

The public contract is in `core/drivers/modem/modem_status_monitor.h`.

- `bh_modem_status_init()` clears one caller-owned
  `bh_modem_status_monitor_t` and binds transport callbacks, configuration,
  and an optional update callback. `command_timeout_ms` and
  `resync_quiet_ms` must be greater than zero.
- `bh_modem_status_refresh()` starts one fixed sequence with one command in
  flight: `AT+CPIN?`, `AT+CREG?`, `AT+COPS?`, `AT+CSQ`. Each command uses the
  configured monotonic deadline. It returns `BUSY` while a cycle or recovery
  is active.
- `bh_modem_status_poll()` advances the active command with bounded work
  through the transaction client (at most 32 bytes each way per call). In
  `COMPLETE` it drains late URCs in bounded fragments.
- `bh_modem_status_cancel()` cancels an active cycle and enters recovery.
- `bh_modem_status_resync()` drains and discards transport input until the
  configured quiet period passes. New refreshes stay refused until it returns
  `OK` and the monitor returns to `IDLE`.
- Accessors report state, result, the fixed snapshot, completed refresh count,
  failed component bitmask, last failed step, last AT error code, and
  cumulative recognized URC updates.

The monitor embeds one `bh_at_tx_client_t` (616 bytes on the 64-bit host
used for tests) and adds one configuration copy, one snapshot with a 32-byte
operator name, counters, and state bytes. All memory is caller-owned and
fixed-size. The response buffer remains limited by the transaction client
(255 stored text bytes).

## Snapshot and Parsing

The snapshot uses the telephony enums `bh_sim_state_t`, `bh_reg_state_t`, and
`bh_rat_t` from `bharat_telephony_v1.h`. `valid_mask` tells which components
in the current refresh or URC update were parsed:

| Bit | Source | Meaning |
|---|---|---|
| `VALID_SIM` | `+CPIN:` or SIM CME code | SIM readiness state. |
| `VALID_REG` | `+CREG:` / `+CGREG:` / `+CEREG:` | Registration and roaming state. |
| `VALID_OPERATOR` | `+COPS:` | Operator name or numeric MCC/MNC. |
| `VALID_SIGNAL` | `+CSQ:` | RSSI, BER, and bars. |

Parsing rules:

- `+CPIN: READY`, `SIM PIN`/`SIM PIN2`/`PIN` variants, `SIM PUK`/`PUK`
  variants, `NOT INSERTED`, and `NOT READY` map to `BH_SIM_STATE_READY`,
  `PIN_REQUIRED`, `PUK_REQUIRED`, `ABSENT`, and `INSERTED`. CME codes 10, 11,
  12, 13, and 15 map to `ABSENT`, `PIN_REQUIRED`, `PUK_REQUIRED`, and
  `ERROR`. The monitor never exposes PIN or PUK secrets.
- `+CREG: <n>,<stat>[,"lac","ci",<AcT>]` maps `<stat>` 0/4 to
  `NOT_REGISTERED`, 1 to `HOME`, 2 to `SEARCHING`, 3 to `DENIED`, and 5 to
  `ROAMING`. An optional AcT maps 0/1/3 to GSM, 2/4/5/6 to UMTS, 7 to LTE,
  and 11 to 5G NR. Query form requires at least two fields; URC form uses the
  first field as `<stat>`.
- `+COPS: <mode>,<format>,"<oper>",<AcT>` maps format 0/1 to a bounded
  operator name (truncated to `BH_TEL_MAX_OP_LEN - 1` bytes, NUL-terminated)
  and format 2 to numeric MCC/MNC (5 or 6 digits). A mode-only `+COPS: 0`
  clears operator fields. Optional AcT uses the same mapping as registration.
- `+CSQ: <rssi>,<ber>` maps RSSI 0..31 to `-113 + 2 * rssi` dBm with bars:
  0 -> 0 bars, 1..9 -> 1, 10..14 -> 2, 15..19 -> 3, 20..31 -> 4. RSSI 99
  yields `BH_MODEM_STATUS_UNKNOWN_DBM` (-32768) and 0 bars. BER is stored as
  0..7 or `BH_MODEM_STATUS_UNKNOWN_BER` (99). Other values fail parsing.
- RSRP and SNR are not provided by these commands and are not reported by this
  snapshot.

An `OK` final code with a missing or malformed payload marks that component as
failed instead of claiming valid data. `ERROR`, non-mapped CME/CMS errors, and
malformed field values mark only that component failed. The cycle continues to
collect the other components and completes as `PARTIAL`; `valid_mask` and
`failed_mask` identify what succeeded and failed. The last failed step and AT
error code are available through accessors.

## Asynchronous URCs and Ambiguity

Interleaved URC lines for `+CPIN:`, `+CREG:`, `+CGREG:`, `+CEREG:`, `+COPS:`,
and `+CSQ:` update the snapshot during active and completed cycles, increment
`urc_updates`, and invoke the update callback. Other URC lines are counted by
the transaction client but do not change the snapshot.

A plain AT stream cannot distinguish a solicited response from a URC that uses
the same prefix. If a URC uses the active command's prefix, the transaction
client stores it as response text. For `+CREG` the monitor accepts only the
two-or-more-field query form, so a one-field URC line stored with the response
does not replace the query result. Other same-prefix collisions remain
ambiguous and must be avoided by modem configuration or query timing.
Operator names cannot contain a comma or escaped quote because parsing is
comma and quote delimited. Unknown future AcT values leave the radio access
technology unchanged.

## Failure, Cancellation, and Recovery

- Timeout, cancellation, parser overflow, malformed bytes, response buffer
  overflow, and transport I/O errors move the monitor to `NEEDS_RESYNC` and
  preserve the failure result. The failed step remains available.
- In recovery, `bh_modem_status_refresh()` returns `BUSY` and polling returns
  `BUSY` until `bh_modem_status_resync()` observes the configured quiet
  period with no received bytes. Late replies are drained and discarded.
- A late reply that arrives after the quiet period is indistinguishable from a
  reply to the next refresh over a plain AT stream. Choose a quiet period
  longer than the modem's worst-case late reply.
- If draining late URCs in `COMPLETE` hits a transport error, the monitor also
  enters `NEEDS_RESYNC` and requires recovery.

## Limitations

- One refresh cycle or recovery is active at a time. There is no queue,
  retry schedule, backoff policy, or background task.
- Commands are fixed to the four queries above. Unlocking a SIM, selecting a
  network, configuring URCs, and reading RSRP/SNR are not part of this block.
- The callback runs inside poll/URC handling. It must not call back into the
  monitor.
- No telephony IPC, telephony service, or physical modem integration is added.

## Tests

Host tests live in
`quality/tests/mobile/host/test_modem_status_monitor.c` and are registered as
`host_test_modem_status_monitor` in `quality/tests/host/CMakeLists.txt` with
labels `mobile;driver` and `-UNDEBUG -Wall -Wextra -Werror`. Fake serial
callbacks and a controlled clock cover fragmented reads and writes, the full
query sequence, SIM states and CME mapping, all registration states and
roaming, radio access technology mapping, operator name/numeric formats and
truncation, signal ranges and unknown values, interleaved and post-completion
URCs, partial failures, query/URC ambiguity for `+CREG`, timeout, late reply
rejection, cancellation, overflow, malformed input, response overflow,
transport I/O errors, recovery, repeated cycles, and invalid arguments.

## Future Integration

A future SIM7600 or generic AT backend can bind `bh_at_tx_ops_t` to its serial
transport and use this monitor to maintain SIM, registration, operator, and
signal status. Mapping that snapshot into `bh_modem_backend_ops_t` and the
`mobile_telephony` service remains a separate integration task.
