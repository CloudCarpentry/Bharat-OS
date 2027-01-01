# DBC Importer and Static Vehicle Signal Catalogue Generator

The build-time generator converts a bounded subset of Classical CAN DBC files
to immutable C definitions for the existing
[`bh_vehicle_signal_definition_t`](../../core/stacks/vehicle/include/bharat/vehicle/bh_vehicle_signals.h)
decoder. The DBC parser runs only on the host/build machine; generated firmware
uses the existing signal decoder and has no DBC parsing dependency.

![DBC input to generated catalogue and four read-only consumers](vehicle-dbc-codegen.svg)

## Usage

Generate the synthetic battery catalogue, explicit controller/signal/unit
mapping and JSON metadata:

```sh
python3 tools/vehicle/dbc_codegen.py \
  --input examples/vehicle/battery.dbc \
  --output-dir build/vehicle/battery \
  --mapping examples/vehicle/battery.mapping.json \
  --metadata \
  --strict
```

For a single-controller DBC without a mapping file, the fallback source bus
and freshness policy can be provided directly:

```sh
python3 tools/vehicle/dbc_codegen.py \
  --input examples/vehicle/battery.dbc \
  --output-dir build/vehicle/battery \
  --controller-id 1 \
  --freshness-us 50000
```

The output directory contains `vehicle_signal_catalogue.h` and
`vehicle_signal_catalogue.c`. `--metadata` additionally writes
`vehicle_signal_catalogue.json`. The generated header exports
`bh_vehicle_signal_generated_definitions`,
`bh_vehicle_signal_generated_definition_count`, stable
`BH_VEHICLE_SIGNAL_ID_*` names, the input SHA-256, configuration SHA-256 and
revision. Application code passes the generated array and count to
`bh_vehicle_signal_catalogue_init()`.

The generated table can be compiled and exercised through the real runtime
decoder without a DBC parser in the executable:

```sh
gcc -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
  -Icore/stacks/vehicle/include -Icore/stacks/include -Iinterface/include \
  -Ibuild/vehicle/battery \
  examples/vehicle/dbc_generated_demo.c \
  build/vehicle/battery/vehicle_signal_catalogue.c \
  core/stacks/vehicle/signals/bh_vehicle_signals.c \
  -o build/vehicle/battery/demo
build/vehicle/battery/demo
```

A separate synthetic robotics catalogue and mapping are provided in
`examples/vehicle/robot_controller.dbc` and
`examples/vehicle/robot_controller.mapping.json`; each is processed by its own
generator invocation and produces an independent immutable table.

The demo asserts the decoded voltage, current, temperature, state of charge,
state of health, vehicle speed and synthetic status. Separate independently
calculated payloads validate Intel `34 12`, start 4/length 12 -> `0x123`, and
Motorola `AB CD`, start 7/length 12 -> `0xABC`. The latter follows the same
DBC sawtooth bit numbering documented for the existing decoder.

## Mapping configuration

The optional JSON mapping uses these keys:

```json
{
  "revision": "battery-catalogue-v1",
  "freshness_us": 100000,
  "controllers": {
    "BatteryECU": 1,
    "VehicleECU": 2
  },
  "unit_ids": {
    "V": 1,
    "A": 2,
    "degC": 3
  },
  "signals": {
    "BatteryMeasurements.Voltage": {
      "id": 1,
      "freshness_us": 50000
    }
  }
}
```

Controller mappings associate each DBC message transmitter with the
`source_bus_id` in the generated definition. `--controller-id` is a fallback
for transmitters not explicitly mapped. Signal keys are exact
`Message.Signal` names. Per-signal freshness overrides the CLI default, which
overrides the mapping-level value; otherwise the generator uses 50,000
microseconds. Unit identifiers can be set by unit name or per signal.

Without an explicit signal ID, the generator hashes the qualified
`Message.Signal` name to a stable nonzero 16-bit ID. It rejects collisions
rather than changing an earlier signal's ID silently. Explicit mappings may
use any `uint16_t` ID, including zero. Units use the same deterministic
approach; an empty unit has ID zero. A supplied `revision` is emitted as the
human-managed configuration revision. The DBC input hash and configuration
hash are always emitted separately.

## Supported DBC subset

DBC is a vendor ecosystem format rather than a single standardized
interchange grammar. This tool intentionally supports a small, explicit
subset, with standard DBC `BO_` and `SG_` declarations:

| Construct | Supported behavior |
|---|---|
| `VERSION`, `NS_`, `BS_`, `BU_` | Basic file sections and node declarations |
| `BO_` message | Decimal raw frame ID, message name, payload length and one transmitter |
| `SG_` signal | Name, bit start/length, `@1` Intel or `@0` Motorola, `+` unsigned or `-` signed, factor, offset, physical min/max, unit and receivers |
| Standard CAN ID | DBC raw ID `0..0x7ff` is an 11-bit identifier |
| Extended CAN ID | DBC bit 31 (`0x80000000`) marks an extended frame; the remaining 29 bits are the CAN identifier |
| Payload | Classical data-frame lengths 1 through 8 bytes |

The extended-ID flag convention follows the behavior used by the
[`cantools` DBC loader](https://github.com/cantools/cantools/blob/master/src/cantools/database/can/formats/dbc/dbc_loader.py),
which sets bit 31 when writing an extended frame and masks it when reading.
The generated definition retains `can_id_extended` separately from `can_id`;
it never treats an extended CAN identifier as ISO-TP extended addressing.

All scale, offset, min and max tokens are parsed as exact decimal rationals.
There is no binary floating-point conversion. The scale fraction must reduce
to a numerator that fits `int32_t` and a nonzero denominator that fits
`uint32_t`. The runtime definition stores an integer physical offset, so a
fractional DBC offset is rejected. Physical min and max must convert exactly
to integer numerators using the reduced scale denominator; the tool rejects
unrepresentable bounds instead of rounding. It also checks the full raw
signal domain against the runtime's signed 64-bit intermediate arithmetic.

Hard errors include malformed declarations, duplicate messages/signals or
generated IDs, C identifier collisions after sanitization, out-of-payload
signals, standard/extended ID range errors, CAN-FD lengths, `VFrameFormat`
overrides, multiplexed signals, `SG_MUL_VAL_`, floating point
`SIG_VALTYPE_`, and `BO_TX_BU_` multi-transmitter declarations. Unknown
constructs are rejected. Non-decoding comments, value tables and other
attributes can be omitted with line-numbered diagnostics in normal mode;
`--strict` rejects those too. No output is written when input validation
fails.

The parser is bounded to 1 MiB per DBC, 64 KiB per mapping file, 4,096
characters per DBC line, 256 messages, 256 signals and 128 characters per
name. Decimal tokens are limited to 64 characters and exponent magnitude 18.
The input is data only: it is never imported, evaluated, executed or passed
to a shell.

## Verification and scope

Run parser, mapping, deterministic-output, generated-C compile and end-to-end
tests with:

```sh
python3 -m unittest discover -s tools/vehicle/tests -v
```

The fixtures and demo contain synthetic signals only. The generator does not
implement DBC multiplexing, CAN-FD, UDS, control logic, signal authorization
or access to physical vehicle networks. Host compilation is not target
runtime or hardware qualification.
