---
title: "SCPI Protocol Library & Virtual Lab Instrument (`BH-SEMI-001`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - protocols
see_also:
  - README.md
---
# SCPI Protocol Library & Virtual Lab Instrument (`BH-SEMI-001`)

Portable, freestanding C implementation of SCPI command parsing, IEEE 488.2 status/error queues, measurement data recording, and a transport-independent virtual PSU/DMM laboratory instrument.

## Location
- Public header: `core/stacks/include/bharat/stacks/scpi/scpi.h`
- Library: `core/stacks/scpi/` (`bharatos_stack_scpi`)
- Host tests: `quality/tests/host/protocols/scpi/test_scpi.c` (`host_test_scpi`)

## Engineering Guarantees
- **Zero dynamic allocation** and **no floating-point libc** dependency (fixed-point integer units: `mV`, `mA`, `mW`, deci-Celsius).
- **Bounded buffers everywhere**: `BH_SCPI_MAX_CMD_LEN = 128`, `BH_SCPI_MAX_RESP_LEN = 128`, `BH_SCPI_MAX_ERR_QUEUE = 16`, `BH_SCPI_MAX_SAMPLES = 64`.
- **Transport-independent**: accepts any NUL-terminated command line via `bh_scpi_process_line()` with injected monotonic clock `now_ns`.

## Supported Commands
- IEEE 488.2 common: `*IDN?`, `*RST`, `*CLS`, `*ESR?`, `*OPC?`, `*TST?`
- Source / output: `SOUR:VOLT[?]` (`0..60000 mV`), `SOUR:CURR[?]` (`0..10000 mA`), `OUTP[?] ON|OFF|1|0`
- Measurements (recorded to ring buffer): `MEAS:VOLT?`, `MEAS:CURR?`, `MEAS:POW?`, `MEAS:TEMP?`
- Recorded data: `DATA:COUN?`, `DATA:LAST?`, `DATA:CLE`
- Error queue: `SYST:ERR?`, `SYST:ERR:COUN?`
- Case-insensitive short/long mnemonics and `;`-separated compound commands.
