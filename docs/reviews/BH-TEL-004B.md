# BH-TEL-004B — Virtual Cellular Modem Simulator and AT Protocol Fault-Injection Framework

Status: Implemented (simulated only)

## Objective

Implement a deterministic, standalone, Python-based cellular modem simulator
that produces realistic AT-command byte streams for future integration testing
of Bharat-OS's native modem driver and telephony services.

## Scope

The implementation works without root access, compilers, CMake, Ninja, QEMU,
Renode, external hardware, or internet access. No real modem, SIM, or network
access is performed. All outputs are explicitly simulated.

## Work Packages

### WP1 — Audit existing mobile infrastructure

Inspected existing files: `core/drivers/modem/at_response_parser.c`,
`at_transaction_client.c`, `modem_status_monitor.c`, `modem_backend.h`,
`bharat_telephony_v1.h`, existing simulated backend, architecture docs. The
new simulator operates at the modem byte-stream boundary only.

### WP2 — Stateful virtual AT modem

Implemented `tools/simulation/modem/modem_simulator.py` with support for
AT, AT+CPIN?, AT+CREG?, AT+COPS?, AT+CSQ, echo-enabled/disabled behaviour,
appropriate responses (OK, ERROR, CME ERROR, CMS ERROR, URCs), and documented
unsupported-command error handling.

### WP3 — Deterministic simulation clock

Configurable response delays, scheduled unsolicited notifications, delayed
final result codes, network availability changes, SIM insertion/removal events,
controlled modem reset. Identical inputs and seed produce identical output.
Tests do not depend on wall-clock sleeps.

### WP4 — Fault injection

Configurable fault scenarios: fragmented responses, delayed responses,
missing final result code, incorrect response prefix, interleaved asynchronous
URCs, same-prefix solicited/URC ambiguity, malformed ASCII input/output,
oversized response lines, response-buffer overflow, late reply during recovery,
late reply beyond recovery quiet period, modem disconnect and restart,
multiple sequential commands.

### WP5 — Scenario files

Provided 12 deterministic JSON scenario definitions: healthy registered modem,
SIM absent, SIM PIN required, SIM PUK required, network searching, network
denied, roaming, weak signal and recovery, unknown signal strength, timeout and
late response, malformed query response, modem reset. Each enforces limits on
event counts, response queues, line lengths, and total execution steps.

### WP6 — Integration-ready transport interface

Provides a simple byte-stream API: accept incoming command bytes, advance
virtual time, retrieve available response bytes in bounded fragments, inspect
simulator state, reset the simulation. Includes a local CLI/stdin/stdout
interface for deterministic scripted testing. No remote server or real serial
hardware.

### WP7 — Modem protocol evidence fixtures

Generated 12 transcript fixtures in `tools/simulation/modem/fixtures/` with
command bytes, response bytes, virtual timestamps, scenario events, expected
modem-side state, and fault-injection configuration. Distinguishes expected
simulator output from results of testing the actual Bharat-OS C driver.

### WP8 — Automated verification

Added 47 Python tests covering all supported commands, valid and invalid
modem states, SIM status changes, network registration, operator information,
signal strength, echo configuration, fragmented command input, fragmented
response output, URC ordering, timeout scenarios, late response scenarios,
reset and recovery, invalid scenario configuration, bounded response queues,
deterministic transcript generation, unsupported commands, CLI behaviour, and
network change/sim change/signal change events.

### WP9 — Documentation and demo

Provided Python simulator implementation, scenario definitions, transcript
fixtures, automated tests, `docs/dev/virtual-modem-simulator.md`, and
`docs/reviews/BH-TEL-004B.md`.

## Strict boundaries

No modification to kernel, scheduler, memory, UART/USB drivers, real modem
hardware interfaces, native authority mechanisms, telephony public ABI, existing
C modem client or status monitor, mobile GUI, SDK tooling (FB2), or product
configuration (FB1). No real cellular calls, SMS delivery, or external carrier
connections are supported. All outputs are explicitly described as simulated.

## Verification evidence

```
python3 -m pytest -q quality/tests/simulation
47 passed
```

## References

- `tools/simulation/modem/modem_simulator.py`
- `tools/simulation/modem/scenarios.py`
- `tools/simulation/modem/fixtures/*.json`
- `quality/tests/simulation/test_virtual_modem.py`
- `docs/dev/virtual-modem-simulator.md`
- `docs/reviews/BH-TEL-004B.md`
- `tools/simulation/modem/cli.py`