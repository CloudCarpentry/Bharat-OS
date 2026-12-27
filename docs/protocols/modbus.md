---
title: "Modbus Protocol Library (`BH-PROTO-001`)"
status: Draft
owner: Documentation Working Group
last_updated: 2026-04-25
tags:
  - docs
  - protocols
see_also:
  - README.md
---
# Modbus Protocol Library (`BH-PROTO-001`)

Portable, freestanding C implementation of Modbus RTU and Modbus TCP (MBAP) framing, register maps, exception handling, and a transport-independent client with monotonic-clock timeouts.

## Location
- Public header: `core/stacks/include/bharat/stacks/modbus/modbus.h`
- Library: `core/stacks/modbus/` (`bharatos_stack_modbus`)
- Host tests: `quality/tests/host/protocols/modbus/test_modbus.c` (`host_test_modbus`)

## Engineering Guarantees
- **Zero dynamic allocation**: callers supply register maps and buffers.
- **Freestanding / portable**: `<stdint.h>`, `<stdbool.h>`, `<stddef.h>` only; 32-bit and 64-bit safe; explicit big-endian payload and little-endian RTU CRC-16 helpers.
- **Fail closed**: strict bounds and overflow checks (`start + qty`), exact MBAP `length` matching, `protocol_id == 0`, CRC-16 validation, and unit/transaction ID matching.
- **Monotonic deadlines**: timeouts use injected `now_ns(ctx)` (never spin-count loops).
- **Read-only default demo**: `bh_modbus_meter_sim_init()` simulates a power/environment meter with `read_only = true`, returning Modbus exception `0x01` (`ILLEGAL_FUNCTION`) on write attempts.

## Supported Operations
- Framing: RTU (CRC-16 polynomial `0xA001`), TCP MBAP (`protocol_id = 0`).
- Read: FC `0x01` (Coils), `0x02` (Discrete Inputs), `0x03` (Holding Registers), `0x04` (Input Registers).
- Write (server, disabled when `read_only = true`): FC `0x06` (Write Single Register).
- Exceptions: `fc | 0x80` with standard exception codes (`0x01`–`0x06`).

## Integration Note
Does not modify `core/kernel/`, `core/hal/`, `core/services/netstack/`, `core/services/sensor_hub/`, `core/drivers/`, or GUI components. Flipping `protocols.modbus.exists` in `delivery/packs/components.yaml` is left as a separate pack update after merge.
