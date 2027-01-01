# Virtual Cellular Modem Simulator (BH-TEL-004B)

Status: Implemented (simulated only; no physical modem, native C driver, or telephony runtime qualification)

## Scope

This document describes the Python virtual AT modem simulator located at
`tools/simulation/modem/`. The simulator operates at the modem byte-stream
boundary. It is not a replacement for the existing high-level simulated
telephony backend in `core/services/mobile/sim_cellular_service.c`. It does
not modify the kernel, scheduler, memory management, UART/USB drivers,
native authority, or telephony ABI.

All outputs are explicitly simulated.

## Files

- `tools/simulation/modem/modem_simulator.py` — core simulator.
- `tools/simulation/modem/scenarios.py` — scenario loading, validation, runner.
- `tools/simulation/modem/cli.py` — local CLI.
- `tools/simulation/modem/scenarios/*.json` — 12 deterministic scenario definitions.
- `tools/simulation/modem/fixtures/*.json` — generated transcript fixtures.
- `quality/tests/simulation/test_virtual_modem.py` — automated tests.

## Basic usage

Run a short demo on an ordinary host:

```bash
python3 -m tools.simulation.modem.cli demo
```

List scenarios:

```bash
python3 -m tools.simulation.modem.cli list
```

Run one scenario and print a machine-readable transcript:

```bash
python3 -m tools.simulation.modem.cli run tools/simulation/modem/scenarios/01_healthy_registered.json
```

Save a transcript to a file:

```bash
python3 -m tools.simulation.modem.cli run tools/simulation/modem/scenarios/01_healthy_registered.json -o /tmp/transcript.json
```

## Scripted stdin/stdout mode

The simulator supports deterministic scripted testing without serial hardware:

```bash
printf 'CMD AT\nADVANCE 1\nREAD 64\nSTATE\nQUIT\n' | python3 -m tools.simulation.modem.cli script
```

Supported directives:

- `CMD <text>` — send one AT command (CRLF appended).
- `FEED <text>` — send raw text without CRLF.
- `FEEDHEX <hex>` — send raw bytes from hexadecimal.
- `ADVANCE <ms>` — advance virtual time.
- `READ [n]` — read up to n response bytes (default 4096).
- `STATE` — print simulator state as JSON.
- `RESET` — reset the simulation.
- `FAULT <json>` or `FAULT clear` — set or clear fault configuration.
- `SCENARIO <path>` — load state, seed, and faults from a scenario file.
- `QUIT` — exit.

## Python API

```python
from tools.simulation.modem import VirtualModem

m = VirtualModem(seed=1, echo=True, response_delay_ms=2)
m.feed(b"AT\r\n")
m.advance(3)
print(m.read(4096))
print(m.get_state())
m.reset()
```

Key methods:

- `feed(data)` — accept incoming command bytes.
- `advance(ms)` / `set_time(ms)` / `tick(ms)` — advance virtual time.
- `read(max_bytes)` — retrieve available response bytes in bounded fragments.
- `get_state()` — inspect simulator state.
- `reset()` — reset the simulation.
- `reset_modem(delay_ms=0)` — controlled modem reset.
- `disconnect(delay_ms=0)` / `reconnect(delay_ms=0)` — modem disconnect/restart.
- `schedule_urc(text, delay_ms=0)` — scheduled unsolicited notification.
- `schedule_event(meta, delay_ms=0)` — scheduled state change.
- `set_faults(faults)` / `clear_faults()` — fault injection.

## Supported AT commands

- `AT` — OK
- `AT+CPIN?` — SIM status (`+CPIN: ...` or `+CME ERROR`)
- `AT+CREG?` — registration status (`+CREG: ...`)
- `AT+COPS?` — operator identity
- `AT+CSQ` — signal quality

Unsupported commands return `ERROR` or `+CME ERROR: 3`.

## State model

The simulator maintains SIM presence/readiness, PIN/PUK state, registration
state, roaming, operator name and numeric identity, radio access technology,
signal strength and BER, echo configuration, modem state, and restart count.
No SIM credentials or subscriber data are stored.

## Fault injection

Configurable faults include: `fragmented_response`, `delayed_response_ms`,
`missing_final_result`, `incorrect_prefix`, `interleaved_urc`,
`same_prefix_ambiguity`, `malformed_ascii`, `oversized_line`,
`response_overflow`, and `response_delay_ms`. Limits are enforced on event
counts, response queues, line lengths, and total execution steps.

A plain AT stream cannot identify stale responses beyond its documented
recovery window; the simulator respects this limitation.

## Scenario files

Scenario files are JSON (YAML supported if PyYAML is installed). Each
scenario declares initial state, events, commands, faults, and configuration.
Validation enforces required fields and reasonable limits.

## Transcript fixtures

Files in `tools/simulation/modem/fixtures/` are machine-readable transcripts
containing command bytes, response bytes, virtual timestamps, scenario
events, expected simulator state, and fault configuration. They clearly
describe simulated output and do not claim that the C driver passed any
scenario.

## Future native integration

A future adapter can bind the simulator's byte-stream API to a native AT
transport without changing the kernel:

1. Implement `bh_at_tx_ops_t`-style read/write callbacks over a pipe or
   socketpair connected to the simulator's stdin/stdout or in-process API.
2. Feed modem bytes into `bh_at_parser_feed()` / the transaction client.
3. Drive the simulator with `advance()` and compare transcripts.

The simulator remains a host-side tool; it performs no real cellular calls,
SMS delivery, or carrier connections.

## Verification

```bash
python3 -m pytest -q quality/tests/simulation
```
PY