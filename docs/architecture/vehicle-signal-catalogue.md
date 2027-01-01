# Vehicle Signal Catalogue and Decoder

The vehicle signal library is an architecture-independent `core/stacks/vehicle`
utility. It decodes existing `can_frame_t` records into caller-owned samples; it
does not replace the CAN frame ABI, perform CAN I/O, or depend on ISO-TP or UDS.
Signal definitions are immutable after catalogue initialization, while each
device owns its own mutable sample store. The caller serializes access.

```mermaid
flowchart TD
    A["Existing CAN stack / caller"] --> B["can_frame_t"]
    B --> C{"Classical data frame valid?"}
    C -->|no| H["Mark matching sample malformed or unsupported"]
    C -->|yes| D["Match controller + CAN ID + IDE flag"]
    D --> E["Extract configured bits"]
    E --> F["Signed decode + rational scale + offset"]
    F --> G{"Checked arithmetic and range"}
    G -->|valid| I["Update caller-owned sample and timestamp"]
    G -->|overflow / range violation| J["Preserve last value; update validity"]
    I --> K["Dashboard, BMS simulation, gateway consumer"]
    J --> K
    H --> K
```

## Definition and byte-order rules

Each definition specifies a 16-bit signal ID, 8-bit controller/bus ID,
standard-or-extended CAN ID, bit location and length, signedness, byte order,
rational scale, integer offset, inclusive physical bounds, unit ID and maximum
sample age. IDs are unique within a catalogue. Multiple definitions can target
the same bus and CAN message.

- **Little endian** uses an Intel/DBC-style start bit numbered from bit 0 (the
  least significant bit) in byte 0. Bits are extracted in increasing bit order;
  the first bit becomes raw bit 0.
- **Motorola MSB-first** uses a DBC sawtooth start bit, where bit 0 is the LSB
  and bit 7 is the MSB within each byte. Extraction starts at the specified
  MSB, walks down to bit 0, then continues at bit 7 of the next byte. Each bit
  is appended to the raw value from most significant to least significant.

The independent Motorola golden vector in
`quality/tests/host/stacks/can/test_vehicle_signals.c` decodes bytes `AB CD`,
start bit 7, length 12 as `0xABC`. The Intel cross-byte vector decodes
`34 12`, start bit 4, length 12 as `0x123`.

`value_numerator / value_denominator` is the exact rational physical value:
`(signed_raw * scale_numerator + physical_offset * scale_denominator) /
scale_denominator`. Definition minimum and maximum values are inclusive bounds
on `value_numerator` in those same denominator units. No floating-point
rounding occurs. Intermediate signed arithmetic is overflow-checked. An
arithmetic overflow returns `BH_ERR_OVERFLOW`; an out-of-range sample is
marked `OUT_OF_RANGE` and returns `BH_ERR_INVALID_ARGUMENT`.

Only Classical CAN data frames with DLC and data length both in `[1, 8]` are
decoded. CAN FD is marked unsupported; malformed or short frames never read
padded bytes beyond the declared payload length.

## Illustrative battery/dashboard mapping

The following is a **synthetic example only**, not a manufacturer format. It
matches the illustrative payload in the task:

| CAN ID | Bytes / start bit | Signal | Scaling |
|---|---|---|---|
| `0x200` | B0-B1, Intel start 0, 16 bits | Battery voltage | raw volts (`90 01` = 400 V) |
| `0x200` | B2-B3, Intel start 16, 16 bits | Temperature | raw × 0.5 °C (`32 00` = 25 °C) |
| `0x200` | B4, start 32, 8 bits | State of charge | raw percent (`4B` = 75%) |

The executable host demo uses a separate explicit synthetic mapping: `0x180`
contains voltage, signed current and signed temperature; `0x181` contains state
of charge, state of health, speed and device status. It also exercises two
independent simulated devices, stale data, an out-of-range value and a
truncated frame.

## Ownership, bounds and cost

- Definitions and store entries are caller-allocated; the catalogue references
  an immutable definition table and does not copy or own it.
- Each device gets a separate store. A failed or out-of-range sample updates
  validity and timestamp while preserving the previous numeric value.
- Store reads accept caller-provided monotonic microseconds. A valid value whose
  age exceeds its configured limit transitions to `STALE`.
- Catalogue lookup, store access, and frame dispatch use bounded linear scans:
  O(N) per lookup/frame. Catalogue duplicate validation is O(N²) at init.
- `N` is capped at 256 definitions. Decoding examines at most 256 definitions
  and extracts at most 64 bits per matching signal.
- On the tested x86-64 GCC 13.3 host, `sizeof(definition)` was 64 bytes and
  `sizeof(sample)` was 40 bytes. Caller table + sample storage is therefore
  `104 * N` bytes, plus 32 bytes for the catalogue and store descriptors:

  | Signals | Definitions | Samples | Total (including descriptors) |
  |---:|---:|---:|---:|
  | 16 | 1,024 B | 640 B | 1,696 B |
  | 64 | 4,096 B | 2,560 B | 6,688 B |
  | 256 | 16,384 B | 10,240 B | 26,656 B |

- One GCC 13.3 `-O2` host timing run measured a last-entry lookup and a
  one-byte frame matching every definition. Results were 0.006, 0.021 and
  0.082 microseconds per lookup, and 0.181, 0.736 and 2.832 microseconds per
  decoded frame for 16, 64 and 256 definitions respectively. These are host
  microbenchmark observations, not target timings or real-time guarantees.
- The caller chooses synchronization; the library creates no tasks, timers,
  allocations or global mutable state.
- No signal authorization or capability mediation is claimed. This is a
  decoding/store mechanism, not a vehicle control or safety authority.

Compile the host test and demo using the instructions in
`docs/reviews/BH-AUTO-006A-VEHICLE-SIGNALS.md`. Executed host tests are not
cross-compilation, native target runtime qualification, or physical CAN
hardware verification.

## Static DBC catalogue generation

The build-time DBC importer generates immutable definitions for this same
runtime API; it does not add a second decoder or link parser code into device
firmware. See the [DBC generator guide](dbc-signal-catalogue-generator.md)
for the supported subset, exact conversion rules, mappings, CLI and end-to-end
demo. The guide includes an SVG flow diagram covering battery, robotics,
instrument-cluster and gateway consumers.
