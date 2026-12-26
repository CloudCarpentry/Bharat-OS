# Portable USB HID Parsing and Input Decoding (`BH-USB-003`)

This directory contains a transport-independent, bounded, allocation-free HID
library written in freestanding C11. It parses the USB HID class descriptor
and a defined subset of the HID 1.11 report descriptor, extracts HID report
bitfields safely, and decodes keyboard, mouse, gamepad/joystick, consumer
control and keyboard LED-report layouts into normalized internal events.

The library is **not** a USB host-controller driver, a physical keyboard/mouse
driver, or a GUI/inputmgr integration. It does not touch USB enumeration,
controllers, the Bharat-OS `inputmgr` ABI, or any privileged subsystem.

Standards baseline:

- USB HID Specification 1.11: <https://www.usb.org/sites/default/files/hid1_11.pdf>
  - Section 6.2.1 HID class descriptor
  - Section 6.2.2 Report descriptor items and bit layout
  - Section 6.3.1 Boot keyboard report (8 bytes)
  - Section 6.3.2 Boot mouse report (3 bytes)
- USB HID Usage Tables 1.12: Generic Desktop, Keyboard/Keypad, LED, Button and
  Consumer usage pages (only a subset is defined; unknown usages are preserved
  as raw 32-bit usage values where the API allows).

## 1. Architecture and component responsibilities

| Component | Files | Responsibility |
|---|---|---|
| Usage constants | `hid_usage.h` | Usage page IDs, selected Generic Desktop, Keyboard, LED, Button and Consumer usages, 32-bit `page:usage` encoding helpers. |
| Descriptor status/contracts | `hid_descriptor.h`, `hid_descriptor.c` | HID class descriptor parser, subordinate-descriptor validation, status codes and status-to-string helper. |
| Bitfield helpers | `hid_bitfield.h`, `hid_bitfield.c` | Bounds-checked little-endian bit extraction, signed extension, safe multiplication, bit-to-byte conversion and exact report length validation. |
| Report parser and contracts | `hid_report.h`, `hid_report.c` | Bounded report-descriptor parser, report layouts/IDs, field definitions, usage mapping, validated `hid_report_decode_values`, generic gamepad/consumer/axis decoder, LED output layout/builder, event-type string helper. |
| Normalized events | `hid_events.h` | Transport-neutral internal event union (`hid_event_t`) for key, button, relative/absolute/wheel and consumer events. |
| Keyboard decoder | `hid_keyboard.h`, `hid_keyboard.c` | Boot keyboard (8-byte) and descriptor-defined keyboard decode, modifier/array handling, held-key diffing, rollover error handling, release-all cleanup. |
| Mouse decoder | `hid_mouse.h`, `hid_mouse.c` | Boot mouse (3-byte) and descriptor-defined mouse decode, signed relative X/Y, wheel, button transitions, report-ID validation, release-all cleanup. |
| Build | `CMakeLists.txt` | Standalone `bh_usb_hid` static library target, strict warnings, optional small profile. Not registered in the global build. |

All APIs use fixed-width integer types and caller-owned memory. Headers have no
dependency on USB host-controller, transport, DMA, kernel, GUI or inputmgr
headers.

## 2. Public internal APIs

### Descriptor parsing

```c
hid_status_t hid_parse_class_descriptor(const uint8_t *buf, size_t len,
                                        hid_class_descriptor_t *out);
hid_status_t hid_report_parse(const uint8_t *desc, size_t len,
                              hid_report_desc_t *out);
const char *hid_status_string(hid_status_t status);
```

- `hid_class_descriptor_t` holds `bLength`, `bDescriptorType`, `bcdHID`,
  `bCountryCode`, `bNumDescriptors`, the report-descriptor length/index and a
  bounded subordinate table (default 4 entries).
- `hid_report_desc_t` holds parsed collections, fields, and per-report-ID
  Input/Output/Feature bit lengths and field counts. The caller owns it.
- `hid_report_parse` zeroes the output structure before parsing. On an error
  return the contents are not a valid description and must not be used.

### Field and layout helpers

```c
bool hid_field_is_signed(const hid_field_t *field);
bool hid_field_usage_at(const hid_field_t *field, uint16_t instance,
                        uint32_t *out_full_usage);
hid_status_t hid_report_get_id_index(const hid_report_desc_t *desc,
                                     uint8_t report_id, uint8_t *out_index);
hid_status_t hid_report_layout(const hid_report_desc_t *desc,
                               hid_field_kind_t kind, uint8_t report_id,
                               uint16_t *out_bits, uint8_t *out_fields);
hid_status_t hid_report_payload_info(const hid_report_desc_t *desc,
                                     hid_field_kind_t kind,
                                     const uint8_t *report, size_t report_len,
                                     uint8_t *out_report_id,
                                     const uint8_t **out_payload,
                                     size_t *out_payload_len,
                                     uint16_t *out_bits);
```

`hid_report_payload_info` validates the report ID prefix (if the descriptor
uses report IDs), finds the ID, and verifies that the payload byte length
exactly matches `ceil(bit_length / 8)`.

### Bitfield helpers

```c
hid_bit_status_t hid_bits_extract(...);
hid_bit_status_t hid_bits_extract_signed(...);
hid_bit_status_t hid_bits_range_check(...);
hid_bit_status_t hid_bits_to_bytes(...);
hid_bit_status_t hid_mul_u32_checked(...);
bool hid_report_length_valid(size_t actual, uint16_t required_bytes);
```

These support 1..32-bit fields at arbitrary bit offsets, including
non-byte-aligned fields and signed sign-extension without undefined shifts.

### Report decoding

```c
hid_status_t hid_report_decode_values(const hid_report_desc_t *desc,
                                      hid_field_kind_t kind,
                                      const uint8_t *report, size_t report_len,
                                      hid_decoded_value_t *values,
                                      size_t capacity, size_t *out_count);
void hid_generic_state_init(hid_generic_state_t *state);
void hid_generic_state_reset(hid_generic_state_t *state);
hid_status_t hid_generic_decode_report(const hid_report_desc_t *desc,
                                       const uint8_t *report, size_t report_len,
                                       hid_generic_state_t *state,
                                       hid_event_t *events, size_t capacity,
                                       size_t *out_count);
```

Generic decoding covers Button-page buttons (1..32), Generic Desktop X/Y/Z/Rx/
Ry/Rz/Slider/Dial axes (relative or absolute), Wheel, Hat Switch (including
NULL_STATE), and Consumer-page controls (variable or array usages). It tracks
button and consumer pressed state and emits transitions.

### Keyboard and mouse decoding

```c
void hid_keyboard_state_init(hid_keyboard_state_t *state);
void hid_keyboard_state_reset(hid_keyboard_state_t *state);
hid_status_t hid_keyboard_release_all(hid_keyboard_state_t *state,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count);
hid_status_t hid_keyboard_decode_boot(hid_keyboard_state_t *state,
                                      const uint8_t *report, size_t report_len,
                                      hid_event_t *events, size_t capacity,
                                      size_t *out_count);
hid_status_t hid_keyboard_decode_report(hid_keyboard_state_t *state,
                                        const hid_report_desc_t *desc,
                                        const uint8_t *report, size_t report_len,
                                        hid_event_t *events, size_t capacity,
                                        size_t *out_count);

void hid_mouse_state_init(hid_mouse_state_t *state);
void hid_mouse_state_reset(hid_mouse_state_t *state);
hid_status_t hid_mouse_release_all(hid_mouse_state_t *state,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count);
hid_status_t hid_mouse_decode_boot(hid_mouse_state_t *state,
                                   const uint8_t *report, size_t report_len,
                                   hid_event_t *events, size_t capacity,
                                   size_t *out_count);
hid_status_t hid_mouse_decode_report(hid_mouse_state_t *state,
                                     const hid_report_desc_t *desc,
                                     const uint8_t *report, size_t report_len,
                                     hid_event_t *events, size_t capacity,
                                     size_t *out_count);
```

Keyboard and mouse state structures are small, caller-owned, and reentrant.
`release_all` and `state_reset` are intended for disconnect/reset cleanup;
`release_all` emits key/button-up events so higher layers can release logical
state.

### LED output report layout

```c
hid_status_t hid_keyboard_parse_led_layout(const hid_report_desc_t *desc,
                                           hid_keyboard_led_layout_t *out_layout);
hid_status_t hid_keyboard_build_led_report(const hid_report_desc_t *desc,
                                           uint8_t led_mask,
                                           uint8_t *out, size_t out_capacity,
                                           uint16_t *out_length);
```

`led_mask` bits 0..4 correspond to LED usages 1..5 (Num Lock, Caps Lock,
Scroll Lock, Compose, Kana). The builder adds the report ID prefix byte when
the descriptor uses report IDs and fills unused/padding bits with zero.

### Normalized events

`hid_event_t` carries `type` (`KEY_DOWN`, `KEY_UP`, `BUTTON_DOWN`, `BUTTON_UP`,
`REL_MOTION`, `ABS_AXIS`, `WHEEL`, `CONSUMER`), `usage_page`, `usage`,
`value` and `report_id`. No OS-specific character, keycode or privilege is
assigned here.

## 3. State machines

### 3.1 Descriptor parser

```
        +---------+   short item / truncated   +-----------+
        |  START  |-------------------------->|  ERROR    |
        +----+----+                           +-----------+
             | item: header + 1..4 data bytes
             v
   +-------------------+   Main Input/Output/Feature   +------------------+
   | GLOBAL/LOCAL ITEM |------------------------------>|  ADD FIELD       |
   | UPDATE            |<------------------------------|  (bounds/overflow|
   +---------+---------+       reset local state      |   validation)    |
             |                                        +------------------+
             | Collection                             | End Collection
             v                                        v
   +-------------------+   depth >= limit      +------------------+
   |  COLLECTION PUSH  |---------------------->|  NESTING ERROR   |
   +---------+---------+                       +------------------+
             | depth-- (underflow -> COLLECTION_UNDERFLOW)
             v
   End of input: collection depth != 0 -> NESTING
                 PUSH/POP depth != 0   -> GLOBAL_STACK
                 no fields             -> BAD_DESCRIPTOR
                 report IDs used with id 0 field -> CONFLICT
```

Long items (`0xFE`), unsupported Main/Global/Local tags are rejected
explicitly with `HID_ERR_UNSUPPORTED`; malformed sizes/counts/flags return
`HID_ERR_BAD_ITEM`/`HID_ERR_LIMIT`.

### 3.2 Keyboard decode

```
report --validate ID+length--> parse modifiers + array/mapped usages
       (on any error: return, state and events untouched)
                 |
                 v
       build new held-usage set (bounded HID_MAX_HELD_KEYS)
       rollover/post-fail/undefined error usage -> error flag
                 |
                 v
       commit: releases = held - new, presses = new - held
       capacity check -> NO_SPACE (no state change)
                 |
                 v
       emit KEY_UP/KEY_DOWN events, store new held set
```

### 3.3 Mouse decode

```
report --validate ID+length--> collect button mask + count axis/wheel events
       (all extraction validated before any write)
                 |
                 v
       total = button changes + axis/wheel events
       capacity check -> NO_SPACE (no state change)
                 |
                 v
       emit button transitions, then X/Y relative/absolute and wheel events
       update button_mask
```

### 3.4 Generic decode

A first pass validates every field extraction and computes new button/consumer
state and the exact number of events without writing. If capacity is
insufficient, decoding returns `HID_ERR_NO_SPACE` with state unchanged and no
event written. A second pass emits the events, then commits state. This
prevents partial event publication for malformed payloads or short buffers.

## 4. Resource ownership and memory lifetime

- No heap allocation anywhere. No global mutable parser state. All state lives
  in caller-provided structures or on the stack.
- `hid_report_desc_t` is the largest caller object (see measurements). Parse
  one per device/interface and keep it for the device lifetime, or reparse
  after a reset. `hid_report_parse` does not retain the descriptor byte buffer.
- `hid_keyboard_state_t`, `hid_mouse_state_t`, `hid_generic_state_t` are
  per-device runtime state. `*_init` zeroes and marks initialized; decode
  functions lazily initialize if needed. On disconnect/reset call
  `*_release_all` (to emit release events) and/or `*_state_reset`.
- Event and decoded-value arrays are caller-owned and only written within the
  supplied capacity. On `HID_ERR_NO_SPACE`, `out_count` may report the required
  count, but no events are written and state is unchanged.
- `hid_keyboard_build_led_report` writes only within `out_capacity`; it returns
  `HID_ERR_NO_SPACE` if the total (including optional report ID byte) does not
  fit.

## 5. Failure-handling behavior

| Condition | Result |
|---|---|
| Null pointer / invalid argument | `HID_ERR_INVALID_ARG` |
| Empty or cut-off item/descriptor | `HID_ERR_TRUNCATED` |
| Wrong class descriptor type/length/subordinate layout | `HID_ERR_BAD_DESCRIPTOR` |
| Report Size 0, Report Count 0, bad flags, logical min > max | `HID_ERR_BAD_ITEM` |
| Report Size > 32 | `HID_ERR_LIMIT` |
| Report Count > 65535 or product exceeds configured report bits | `HID_ERR_LIMIT`/`HID_ERR_OVERFLOW` |
| Long item, unknown item tag/type, unsupported class version/subordinate | `HID_ERR_UNSUPPORTED` |
| Unclosed/missing collection | `HID_ERR_NESTING` |
| End Collection at depth 0 | `HID_ERR_COLLECTION_UNDERFLOW` |
| PUSH overflow / POP or leftover stack underflow | `HID_ERR_GLOBAL_STACK` |
| Report ID 0 item, Report ID > 255, unknown ID | `HID_ERR_BAD_REPORT_ID` |
| Duplicate report ID, mixed ID 0 and nonzero ID fields, usage range+list conflict | `HID_ERR_CONFLICT` |
| Invalid/half usage min/max, value outside usage array/range | `HID_ERR_INVALID_USAGE` |
| Descriptor/field/collection/usage/event capacity exhausted | `HID_ERR_LIMIT`/`HID_ERR_NO_SPACE` |
| Payload shorter or longer than required report length | `HID_ERR_TRUNCATED`/`HID_ERR_REPORT_LENGTH` |

On decode errors the caller-visible device state is not modified and no events
are published. Malformed/truncated reports cannot partially update state.

## 6. Threat model

HID report descriptors and report payloads are untrusted peripheral data. The
library protects against:

- Truncated, oversized or adversarial item encodings (length bounds, 1024-byte
  descriptor limit, explicit truncation checks).
- Resource exhaustion (bounded nesting, PUSH/POP depth, collections, fields,
  usages, report IDs, report bits).
- Integer overflow in report size × count, bit offsets, byte conversion and
  usage mapping (checked 32-bit multiplication, 64-bit usage mapping arithmetic).
- Out-of-bounds bit extraction and unaligned pointer access (byte-wise access
  with per-bit bounds checks; report lengths checked before extraction).
- Undefined behavior (no shift by >= width; signed extraction handled
  explicitly; no floating point; no unaligned casts; UBSan-clean in GCC tests).
- State corruption on malformed reports or capacity exhaustion (validate before
  commit; no partial events; held-key/button cleanup via release-all).
- Unbounded loops (every loop is bounded by descriptor length, fixed field/
  collection/usage limits, event counts, or capacity).

The library does not establish device authenticity, trust, or OS privileges.
HID class classification must not grant privileges or inject GUI events
directly; higher layers must validate events and map usages to OS input
policies.

## 7. Compile-time limits

Defaults (overridable with `-D` at build time; invalid combinations fail with
`#error`):

| Macro | Default | Allowed range | Small profile |
|---|---:|---|---:|
| `HID_MAX_REPORT_DESC_LEN` | 1024 | 64..65535 | 256 |
| `HID_MAX_COLLECTION_DEPTH` | 8 | 1..32 | 4 |
| `HID_MAX_GLOBAL_STACK` | 8 | 1..32 | 4 |
| `HID_MAX_FIELDS` | 128 | 1..255 | 32 |
| `HID_MAX_REPORT_IDS` | 16 | 2..32 | 4 |
| `HID_MAX_REPORT_BYTES` | 256 | 8..1024 | 64 |
| `HID_MAX_FIELD_USAGES` | 16 | 1..64 | 8 |
| `HID_MAX_COLLECTIONS` | 32 | 2..128 | 8 |
| `HID_MAX_HELD_CONSUMER_USAGES` | 8 | (bounds check) | 4 |
| `HID_MAX_HELD_KEYS` | 16 | 6..64 | 8 |

Configure the small profile with `-DBH_USB_HID_SMALL_PROFILE=ON`; definitions
are PUBLIC on `bh_usb_hid` so consumers compile with the same ABI. The full
test suite passes with both profiles.

## 8. Build and test commands

From the repository root (standalone test project; no root CMake registration):

```sh
cmake -S quality/tests/usb_hid -B build/usb-hid-tests
cmake --build build/usb-hid-tests
ctest --test-dir build/usb-hid-tests --output-on-failure
```

GCC ASan + UBSan (instrumentation includes `bh_usb_hid` and fixtures):

```sh
cmake -S quality/tests/usb_hid -B build/usb-hid-tests-asan \
      -DBH_USB_ENABLE_SANITIZERS=ON
cmake --build build/usb-hid-tests-asan
ctest --test-dir build/usb-hid-tests-asan --output-on-failure
```

Small constrained profile:

```sh
cmake -S quality/tests/usb_hid -B build/usb-hid-tests-small \
      -DBH_USB_HID_SMALL_PROFILE=ON
cmake --build build/usb-hid-tests-small
ctest --test-dir build/usb-hid-tests-small --output-on-failure
```

Optional Clang libFuzzer targets (requires Clang; CMake configures the HID
library itself with `-fsanitize=fuzzer-no-link,address,undefined` and links
fuzz targets with `-fsanitize=fuzzer,address,undefined`; the deterministic
drivers also run without Clang):

```sh
cmake -S quality/tests/usb_hid -B build/usb-hid-tests-fuzz \
      -DBH_USB_ENABLE_LIBFUZZER=ON
cmake --build build/usb-hid-tests-fuzz
ctest --test-dir build/usb-hid-tests-fuzz --output-on-failure
```

Freestanding object check and undefined-symbol inspection (GCC):

```sh
mkdir -p /tmp/hid-free
for f in hid_descriptor hid_report hid_bitfield hid_keyboard hid_mouse; do
  gcc -std=c11 -ffreestanding -fno-builtin -fno-stack-protector \
      -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror \
      -O2 -c "core/drivers/bus/usb/hid/$f.c" -o "/tmp/hid-free/$f.o"
done
nm -u /tmp/hid-free/*.o
```

Stack-usage and size measurement (GCC):

```sh
mkdir -p /tmp/hid-meas
for f in hid_descriptor hid_report hid_bitfield hid_keyboard hid_mouse; do
  gcc -std=c11 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
      -Wsign-conversion -Werror -fstack-usage -c \
      "core/drivers/bus/usb/hid/$f.c" -o "/tmp/hid-meas/$f.o"
done
size /tmp/hid-meas/*.o
cat /tmp/hid-meas/*.su
```

## 9. Measured sizes and verification results

Environment: GCC 13.3.0, x86_64 Linux host, December 2026. Compiler
optimization is noted; ASan builds are not size-measured.

### 9.1 Object code (`size`, bytes; data = 0, bss = 0)

| Object | `-O2` default | `-Os` default | `-Os` small profile |
|---|---:|---:|---:|
| `hid_bitfield.o` | 678 | 607 | 607 |
| `hid_descriptor.o` | 1145 | 935 | 935 |
| `hid_keyboard.o` | 3082 | 2300 | 2289 |
| `hid_mouse.o` | 2723 | 2511 | 2511 |
| `hid_report.o` | 9826 | 7714 | 7696 |
| **Total text** | **17454** | **14067** | **14038** |

Static RAM in object files is 0 bytes for every configuration (all state is
caller-owned). Heap usage is 0 bytes by design.

### 9.2 Caller-visible structure sizes (`sizeof`)

| Type | Default | Small profile |
|---|---:|---:|
| `hid_report_desc_t` | 15432 | 2840 |
| `hid_field_t` | 116 | 84 |
| `hid_collection_t` | 12 | 12 |
| `hid_class_descriptor_t` | 28 | 28 |
| `hid_decoded_value_t` | 20 | 20 |
| `hid_event_t` | 16 | 16 |
| `hid_keyboard_state_t` | 72 | 40 |
| `hid_mouse_state_t` | 8 | 8 |
| `hid_generic_state_t` | 44 | 28 |
| `hid_keyboard_led_layout_t` | 18 | 18 |

One parsed `hid_report_desc_t` is allocated per device/interface by the
caller. The default size is intended for general hosts; constrained devices
should use `BH_USB_HID_SMALL_PROFILE=ON` or explicit limits. Report IDs do not
each allocate a 256-byte buffer: report bytes are stored nowhere by the parser;
only caller-supplied report buffers are decoded.

### 9.3 Peak stack frames (GCC `-fstack-usage`, `-O2` default)

Largest individual frames (bytes; `static` or `dynamic,bounded`):

| Function | Default | Small profile |
|---|---:|---:|
| `hid_report_parse` | 592 | 400 |
| `hid_keyboard_decode_report` | 272 | 240 |
| `hid_generic_decode_report` | 272 | 256 |
| `parse_generic_pass` | 240 | 224 |
| `hid_mouse_decode_report` | 192 | 192 |
| `hid_report_decode_values` | 192 | 192 |
| `hid_keyboard_decode_boot` | 136 | 104 |
| `hid_keyboard_build_led_report` | 128 | 128 |
| `hid_report_payload_info` | 96 | 96 |
| `hid_parse_class_descriptor` | 80 | 80 |
| `hid_mouse_decode_boot` | 40 | 40 |

The maximum single measured frame is 592 bytes for `hid_report_parse`
(default) and 400 bytes (small profile). `hid_generic_decode_report` calls
`parse_generic_pass`, so its combined frame chain is approximately 512 bytes
(default) / 480 bytes (small). Stack usage is bounded by compile-time limits.

### 9.4 Actual compiler/sanitizer/test results

| Check | Environment | Result | Evidence |
|---|---|---|---|
| Default build + tests | GCC 13.3.0, x86_64, warnings as errors | PASS | 8/8 CTest: 6 tests + 2 deterministic fuzz drivers |
| ASan + UBSan build + tests | GCC 13.3.0, `BH_USB_ENABLE_SANITIZERS=ON`, library and fixtures instrumented | PASS | 8/8 CTest, no sanitizer reports |
| Small profile build + tests | GCC 13.3.0, `BH_USB_HID_SMALL_PROFILE=ON` | PASS | 8/8 CTest |
| Deterministic fuzz drivers | GCC 13.3.0 default and ASan/UBSan | PASS | 2500 descriptor iterations, 300+600 report iterations with fixed seeds, plus malformed fixtures and corpus |
| Freestanding compile | GCC 13.3.0 `-ffreestanding -fno-builtin -fno-stack-protector` | PASS | All five objects compile cleanly; `nm -u` shows only internal HID cross-object references, no libc symbols |
| Warnings as errors | GCC 13.3.0 `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror` | PASS | Library, fixtures, tests and fuzz drivers |
| Clang + ASan/UBSan | Clang unavailable in environment | NOT RUN / BLOCKED | No `clang` binary installed and no root/network package install |
| Clang libFuzzer | Clang unavailable | NOT RUN / BLOCKED | CMake target is provided and gated on Clang; not executed here |
| Cross-compilation (ARM64/ARM32/RISC-V64/RISC-V32) | Cross toolchains unavailable | NOT RUN / BLOCKED | No cross compilers installed; no architecture-specific code present |
| Allocation-free runtime | Source/object inspection; no malloc/free symbols | PASS (static evidence) | `nm -u` freestanding objects has no allocator references; no heap APIs used |
| No floating point / unaligned casts | Source/object inspection; compile flags | PASS (static evidence) | No floating types, no pointer casts to wider integer types; `-Wcast-align` compatible |
| Physical hardware / xHCI/EHCI / native input integration | Out of scope / no hardware | NOT RUN | Library is transport-independent; hardware qualification not attempted |

## 10. Supported and unsupported functionality (known limitations)

Supported:

- HID 1.11 class descriptor parsing (version 1.00..1.11, up to 4 subordinate
  entries, one required report descriptor, optional physical descriptor).
- Report descriptor Main items: Input, Output, Feature, Collection, End
  Collection.
- Global items: Usage Page, Logical Minimum/Maximum, Physical Minimum/Maximum,
  Unit, Unit Exponent, Report Size, Report ID, Report Count, PUSH, POP.
- Local items: Usage (including 4-byte extended usage items), Usage Minimum,
  Usage Maximum.
- Report IDs 1..255 with a 16-ID table that includes implicit ID 0; reject
  mixed ID-0 and non-zero-ID fields.
- Array fields, variable fields, constant padding, relative/absolute fields,
  null-state hats, signed fields, non-byte-aligned fields, nested collections.
- Boot keyboard (8 bytes), boot mouse (3 bytes), descriptor-defined keyboard
  and mouse, wheel, gamepad buttons/axes/hat, consumer controls, keyboard LED
  output layout for usages 1..5.

Explicitly unsupported / rejected or out of scope:

- Long items (`0xFE`) and all other long item forms.
- Unsupported/reserved Main, Global and Local tags (e.g. Designator Index/
  Minimum/Maximum, String Index/Minimum/Maximum, Delimiter); rejected with
  `HID_ERR_UNSUPPORTED` or `HID_ERR_BAD_ITEM`, not silently ignored.
- More than 16 report IDs, 128 fields, 32 collections, 8 nesting depth, 8
  PUSH/POP depth, 16 usages per field, 1024-byte descriptor or 256-byte report
  in the default configuration (smaller limits in the small profile; exceeding
  them returns `HID_ERR_LIMIT`).
- Report sizes > 32 bits per field, zero report size/count, report products
  exceeding the configured report byte budget.
- Usage Page values above 16 bits; Usage values above 16 bits unless encoded
  as a 4-byte extended Usage item (stored raw 32-bit in that case).
- Keyboard layout mapping, Unicode/locale conversion, key-repeat policy,
  lock-key modifier state, dead keys and OS keycodes.
- Mouse acceleration, absolute tablet mapping, multi-touch/contact digitizers,
  force feedback, vendor-specific protocols and complete HID conformance.
- HID class requests (GET_DESCRIPTOR/SET_PROTOCOL/SET_IDLE/GET_REPORT/
  SET_REPORT), boot-protocol negotiation, endpoint management, USB host
  controllers, Bluetooth HID and I2C HID transports.
- Keyboard LED output beyond the five standard LED usages, and generic output
  reports other than LED layout building.
- Any integration with Bharat-OS `inputmgr`, GUI event injection or privilege
  assignment.

## 11. Future integration requirements

1. A USB HID class driver (separate task) should obtain the class descriptor
   via control transfer, validate `wDescriptorLength` against a bounded buffer,
   call `hid_report_parse`, choose boot vs report protocol, and pass complete
   Input reports from the interrupt endpoint into the decoders.
2. Disconnect/reset paths must call keyboard/mouse `release_all` to emit
   key/button-up events before `state_reset`, and clear generic state.
3. LED output requires a transport path to send the builder output as an
   Output report (control or interrupt OUT) using the report ID and layout
   information.
4. An adapter layer (outside this library) can translate `hid_event_t` to the
   Bharat-OS `inputmgr` ABI without changing that ABI here.
5. Run Clang ASan/UBSan and libFuzzer on a CI host with Clang; run cross-
   compilation with the supported architecture toolchains and measure target
   stack/object sizes.
6. Add transport-specific HID support (Bluetooth HID/I2C HID) only after the
   USB class driver path and hardware qualification are independently verified.
7. Keep the bounded subset documented; do not claim full HID conformance or
   production-ready physical device support without hardware testing.
