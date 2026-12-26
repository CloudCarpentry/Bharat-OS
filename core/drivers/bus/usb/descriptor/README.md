# Portable USB Descriptor Parser and Validation Framework (BH-USB-P0-001)

Status: implemented as a standalone library plus host test suite.
This milestone is limited to descriptor parsing, validation, string decoding
and interface classification. It is the foundation for future USB work.

## What this milestone does NOT implement

- No USB host controller driver (no xHCI or EHCI).
- No enumeration state machine and no control/bulk/interrupt transfers.
- No HID report descriptor parser.
- No hub topology or hotplug management.
- No HID, mass-storage, CDC, audio, video or hub class drivers.
- No permission or capability grant from classification. Classification is
  descriptive only and always reports `class_driver_implemented = false`.
- No kernel, memory-manager, scheduler, GUI, storage or networking changes.
- The existing `core/drivers/bus/usb/usb_core.h` is not modified.
- The global Bharat-OS CMake tree and central test registration are not
  modified. Integration is left to the USB subsystem owner.

## Files

| File | Purpose |
|---|---|
| `usb_descriptor.h` | Contracts, status codes, constants, limits, decoded descriptor types, parser prototypes, string prototype declarations |
| `usb_descriptor.c` | Little-endian field decoding, header view parsing, device/config/interface/endpoint/IAD parsers |
| `usb_descriptor_iterator.h` | Bounded descriptor iterator and full configuration validation contract |
| `usb_descriptor_iterator.c` | Iterator implementation and configuration bundle validation |
| `usb_classify.h` | Interface category classification contract |
| `usb_classify.c` | Category mapping for HID, mass storage, CDC, audio, video, hub, vendor-specific, interface-defined and unknown classes |
| `usb_string.c` | String descriptor validation, UTF-16LE to UTF-8 decoding, language ID list parsing |
| `CMakeLists.txt` | Standalone static library target `bh_usb_descriptor` |

## Specification references

Baseline: **USB 2.0 Specification, Chapter 9 "USB Device Framework"**.

- Section 9.5 and Table 9-5: descriptor types.
- Section 9.6.1 and Table 9-8: device descriptor (bLength 18, type 1).
- Section 9.6.3 and Table 9-10: configuration descriptor (bLength 9,
  type 2, `wTotalLength`, `bNumInterfaces`, `bConfigurationValue`,
  `bmAttributes`, `bMaxPower` in 2 mA units, max 500 mA).
- Section 9.6.5: interface descriptor (bLength 9, type 4) and alternate
  settings.
- Section 9.6.6 and Table 9-13: endpoint descriptor (bLength 7, type 5,
  endpoint address bits 6..4 reserved, transfer type bits, `wMaxPacketSize`
  bits 10..0 and multiplier bits 12..11, `bInterval`).
- Section 9.6.7: string descriptors (type 3, UTF-16LE code units,
  language ID descriptor at string index 0).
- Section 9.7 and Table 9-7: device/interface class codes.
- Interface Association Descriptor ECN: descriptor type `0x0B`,
  bLength 8.
- Descriptor type ranges: `0x01..0x0F` standard, `0x20..0x3F`
  class-specific, `0x80..0xFF` vendor-specific.

## Core behaviour

### Safe decoding

- Input bytes are never cast to packed C structures.
- Multi-byte fields are decoded explicitly with little-endian byte reads
  (`bh_usb_desc_read_le16`). Input buffers may be unaligned.
- Output structures are plain host-endian structs. Output is written only
  after validation succeeds, so failures leave caller storage unchanged.

### Validation rules

- Framing: null/empty arguments, zero `bLength`, `bLength == 1`,
  `bLength > remaining bytes`, wrong descriptor type, fixed-size mismatch.
- Device: `bcdUSB` must be in `0x0100..0x02FF` (USB 1.0 to 2.x);
  USB 3.x and 0.00 return `BH_USB_DESC_ERR_UNSUPPORTED`.
  `bMaxPacketSize0` must be 8, 16, 32 or 64.
  `bNumConfigurations` must be 1..8.
- Configuration: `wTotalLength` must be 9..4096, `bNumInterfaces` must
  be 1..32, `bConfigurationValue` must be non-zero, `bMaxPower` <= 250.
- Configuration bundle (full validation):
  - The leading descriptor must be a configuration descriptor.
  - Truncation (`len < wTotalLength`) is rejected. Bytes after
    `wTotalLength` are ignored.
  - Every descriptor is bounded and counted. A zero-length descriptor is
    rejected without advancing the iterator, so it cannot loop forever.
  - Interface numbers must be in `0..bNumInterfaces-1`. Every declared
    interface must exist and have alternate setting 0.
  - `(interface number, alternate setting)` pairs must be unique, with at
    most 8 alternate settings per interface.
  - Endpoint descriptors must follow an interface descriptor. The number
    of endpoints in each alternate setting must equal `bNumEndpoints`.
  - Duplicate endpoint addresses are rejected within one alternate setting
    and across different interfaces of the configuration. Alternate
    settings of the same interface are mutually exclusive and may reuse an
    endpoint address.
  - IAD interface ranges must stay within `bNumInterfaces`; up to 8 IADs.
  - Class-specific, vendor-specific and unknown descriptors are skipped
    safely and counted in `unknown_descriptors`.
  - Standard device/string/qualifier/other-speed descriptors and a second
    configuration descriptor inside a bundle are rejected.
- Endpoint fields: endpoint number 0 is rejected; reserved address bits;
  control transfer type; reserved attribute bits; isochronous sync/usage
  value 3; reserved `wMaxPacketSize` bits; multiplier 3; zero or >1024
  packet size; bulk >512, bulk multiplier != 0, bulk interval != 0;
  interval 0 for interrupt/isochronous.
- String descriptors: odd `bLength`, lone or mispaired UTF-16 surrogates,
  embedded U+0000 and truncation are rejected. Language ID descriptor
  requires at least one non-zero LANGID.
- Integer overflow is avoided by using bounded subtraction (`len - offset`)
  and 32-bit temporary sums for IAD ranges and endpoint index shifts.

### Classification

`bh_usb_classify`, `bh_usb_classify_device` and `bh_usb_classify_interface`
map class triples to:

| Category | Class code |
|---|---|
| HID | `0x03` |
| Mass storage | `0x08` |
| CDC | `0x02` |
| Audio | `0x01` |
| Video | `0x0E` |
| Hub | `0x09` |
| Vendor-specific | `0xFF` |
| Other (interface-defined) | `0x00` |
| Unknown | any other non-zero code |

Classification never grants access or permissions and never claims a class
driver exists. `class_driver_implemented` is always `false`;
`needs_dedicated_driver` is `true` for vendor-specific and unrecognized
classes.

## Resource limits

All limits are compile-time macros in `usb_descriptor.h` and can be
overridden by the integrator. Exceeding a limit fails closed with
`BH_USB_DESC_ERR_LIMIT_EXCEEDED`.

| Macro | Default | Meaning |
|---|---|---|
| `BH_USB_DESC_MAX_CONFIGURATION_BYTES` | 4096 | Maximum accepted `wTotalLength` and configuration buffer size |
| `BH_USB_DESC_MAX_CONFIGURATIONS` | 8 | Maximum `bNumConfigurations` in a device descriptor |
| `BH_USB_DESC_MAX_INTERFACES` | 32 | Maximum `bNumInterfaces` and interface state entries |
| `BH_USB_DESC_MAX_ALT_SETTINGS` | 8 | Maximum alternate settings per interface |
| `BH_USB_DESC_MAX_ENDPOINTS_PER_SETTING` | 16 | Maximum `bNumEndpoints` per alternate setting |
| `BH_USB_DESC_MAX_INTERFACE_ASSOCIATIONS` | 8 | Maximum IADs per configuration |
| `BH_USB_DESC_MAX_DESCRIPTORS_PER_CONFIGURATION` | 128 | Maximum total descriptors in a configuration bundle and per iterator |
| `BH_USB_DESC_MAX_STRING_BYTES` | 255 | Maximum string descriptor byte length (USB field limit) |
| `BH_USB_DESC_MAX_STRING_UNITS` | 126 | Maximum UTF-16LE code units in a 255-byte string descriptor |
| `BH_USB_DESC_MAX_STRING_UTF8_BYTES` | 512 | Recommended worst-case UTF-8 output buffer size (caller-provided) |

## Memory consumption

- No heap allocation anywhere in the library. No `malloc`, `free`,
  `calloc`, `realloc`, `memcpy` or `string.h` calls. The object files have
  no undefined external symbols.
- No global mutable state: all parser state is caller-provided or local.
  The library is reentrant and safe for concurrent instances.
- Caller storage: decoded descriptor structs and the optional UTF-8 output
  buffer. `bh_usb_validate_configuration` uses bounded stack state only.
- Measured stack usage with GCC 13, `-O2 -fstack-usage` (approximate,
  depends on compiler and ABI):
  - `bh_usb_validate_configuration`: 656 bytes
  - `bh_usb_string_decode_utf8`: 64 bytes
  - `bh_usb_parse_endpoint_desc`: 48 bytes
  - `bh_usb_string_parse_langids`: 48 bytes
  - `bh_usb_parse_device_desc`, `bh_usb_parse_config_desc`,
    `bh_usb_parse_interface_desc`: under 48 bytes each
  - `bh_usb_descriptor_iter_next`: 32 bytes
  - `bh_usb_classify`: under 32 bytes
- No floating-point instructions and no hardware register access.

## Embedded compatibility

The library is freestanding C11 with only `<stdint.h>`, `<stddef.h>` and
`<stdbool.h>`:

- No architecture-specific assumptions and no scheduler dependencies.
- No unaligned memory accesses; all multi-byte reads are byte-based.
- Reentrant by design; the iterator keeps state in a caller-owned struct.
- Suitable for x86_64, ARM64, ARM32, RISC-V 64 and RISC-V 32, across
  MMU-Full, MMU-Lite and MPU-only profiles. It has no MMU, cache or
  protection-model dependency.
- Verified to compile freestanding with
  `-ffreestanding -fno-builtin -nostdlib -Werror`.

## Standalone build and test

The test directory has its own CMake project and does not use the global
Bharat-OS test registration.

```sh
cmake -S quality/tests/usb_descriptor \
      -B build/usb-descriptor-tests

cmake --build build/usb-descriptor-tests

ctest --test-dir build/usb-descriptor-tests \
      --output-on-failure
```

Options:

- `-DBH_USB_ENABLE_ASAN=ON` — AddressSanitizer.
- `-DBH_USB_ENABLE_UBSAN=ON` — UndefinedBehaviorSanitizer
  (`-fno-sanitize-recover=all`).
- `-DBH_USB_ENABLE_LIBFUZZER=ON` — adds a Clang libFuzzer target
  (`-fsanitize=fuzzer,address`). Requires Clang.
- `-DBH_USB_WARNINGS_AS_ERRORS=ON` — promote warnings to errors.
- `-DCMAKE_C_COMPILER=clang` — select Clang instead of GCC.

The build always creates the deterministic fuzzing driver
`fuzz_usb_descriptor`, which loads the fixture corpus and runs 30,000
fixed-seed pseudo-random inputs.

## Test matrix

| Requirement | Test file |
|---|---|
| Valid USB device decoding | `test_usb_device.c`, `test_usb_malformed.c` (fixture) |
| Composite device with multiple interfaces | `test_usb_config.c` |
| Alternate settings and endpoint association | `test_usb_config.c` |
| HID and mass-storage recognition | `test_usb_config.c`, `test_usb_classify.c`, `test_usb_malformed.c` |
| String descriptor UTF-16 decoding and validation | `test_usb_string.c`, `test_usb_malformed.c` |
| Truncated input rejected | `test_usb_device.c`, `test_usb_config.c`, `test_usb_endpoint.c`, `test_usb_malformed.c` |
| Zero-length descriptor rejected without infinite loop | `test_usb_endpoint.c`, `test_usb_malformed.c` |
| Excessive counts and descriptor limits | `test_usb_config.c`, `test_usb_endpoint.c` |
| Unknown/class-specific descriptor skipped or reported | `test_usb_config.c`, `test_usb_endpoint.c` |
| Invalid endpoint rejected | `test_usb_endpoint.c`, `test_usb_config.c` |
| Malformed total length rejected | `test_usb_config.c`, `test_usb_malformed.c` |
| Random input without crash | `test_usb_malformed.c`, `fuzz_usb_descriptor.c` |
| Unaligned input buffer | `test_usb_device.c`, `test_usb_config.c`, `test_usb_string.c`, `test_usb_malformed.c` |
| Concurrent parser instances | `test_usb_endpoint.c` (interleaved iterators and pthreads when available) |
| Deterministic malformed corpus | `fixtures/malformed/`, `fixtures/random/`, `test_usb_malformed.c` |
| Optional libFuzzer testing | `fuzz_usb_descriptor.c` (`BH_USB_ENABLE_LIBFUZZER=ON`) |

## Test evidence (this environment)

Host: Linux x86_64, GCC 13.3.0, CMake 4.5.1 (pip-installed in the sandbox).

| Check | Result |
|---|---|
| GCC 13.3.0, `-DBH_USB_WARNINGS_AS_ERRORS=ON` | PASS, 7/7 CTest tests |
| AddressSanitizer (`BH_USB_ENABLE_ASAN=ON`) | PASS, 7/7 CTest tests |
| UndefinedBehaviorSanitizer (`BH_USB_ENABLE_UBSAN=ON`) | PASS, 7/7 CTest tests |
| ASan + UBSan together | PASS, 7/7 CTest tests |
| Deterministic fuzzing driver (fixtures + 30,000 inputs) | PASS |
| Freestanding compile (`-ffreestanding -fno-builtin -nostdlib -Werror`) | PASS, no external symbols, no mutable globals, no float/vector instructions |
| Clang | BLOCKED: Clang is not installed in this sandbox; the build accepts `-DCMAKE_C_COMPILER=clang` and the libFuzzer target is provided when Clang is available |
| libFuzzer | BLOCKED: needs Clang (see above) |

## Future follow-up work (not part of this task)

BH-USB-002 controller-independent enumeration state machine with simulated
transport; BH-USB-003 HID report descriptor parser; BH-USB-004 hub topology
and hotplug state; BH-USB-005 QEMU xHCI integration; BH-USB-006 keyboard and
mouse integration; BH-USB-007 mass-storage integration. Controller and
class-driver work requires coordination with the kernel, input and storage
owners; hardware enumeration and controller integration are not implemented
by this change.
