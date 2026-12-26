# Controller-Independent USB Enumeration and Virtual HCD (BH-USB-002)

Status: implemented as standalone freestanding C11 libraries plus a host-only
virtual host controller and CTest suite. Builds directly on `BH-USB-P0-001`
(`core/drivers/bus/usb/descriptor/`, kept read-only).

## What this milestone does NOT implement

- No physical host controller driver (no xHCI, EHCI, or embedded USB MMIO).
- No DMA, PCI, or hardware interrupt handling.
- No USB hub topology or downstream hotplug trees (`BH-USB-004`).
- No HID report parser (`BH-USB-003`) or operational keyboard, mouse, serial,
  or mass-storage class drivers.
- No USB 3.x / SuperSpeed support (`bcdUSB >= 0x0300` fails closed).
- No kernel, scheduler, GUI, networking, storage, or `usb_core.h` changes.
- No global CMake tree integration.

## Directory layout

| Path | Purpose |
|---|---|
| `core/drivers/bus/usb/enumeration/usb_transport.h` | Status codes, speeds, port status, setup/control request, completion, transport & clock vtables |
| `core/drivers/bus/usb/enumeration/usb_control.h`, `.c` | Explicit little-endian setup packet codec and standard Chapter 9 request builders |
| `core/drivers/bus/usb/enumeration/usb_address_pool.h`, `.c` | Bounded `1..127` address pool, default address `0` serialization, retiring-address guard |
| `core/drivers/bus/usb/enumeration/usb_device.h` | Device lifecycle states and per-device bounded record |
| `core/drivers/bus/usb/enumeration/usb_enum.h`, `.c` | Event-driven USB 1.x/2.x enumeration engine and speed-aware descriptor checks |
| `core/drivers/bus/usb/enumeration/CMakeLists.txt` | Standalone `bh_usb_enumeration` static library |
| `core/drivers/bus/usb/simulation/` | Host-only virtual device fixtures and deterministic virtual HCD (`bh_usb_virtual_hcd`) |
| `quality/tests/usb_enumeration/` | Standalone CTest suite (8 test executables) |

## Lifecycle state machine

```
DISCONNECTED -> ATTACHED -> DEBOUNCE -> RESET_ASSERT -> RESET_RECOVERY
  -> DEFAULT_ADDR -> GET_DEVICE_DESC_SHORT -> SET_ADDRESS -> SET_ADDRESS_SETTLE
  -> GET_DEVICE_DESC_FULL -> GET_CONFIG_HEADER -> GET_CONFIG_FULL
  -> VALIDATE_DESCRIPTORS -> SELECT_CONFIG -> SET_CONFIGURATION -> CONFIGURED
```

Any failure, timeout exhaustion, or disconnect transitions through:
- `CLEANUP_WAIT` when `cancel_transfer()` returns `BH_USB_IN_PROGRESS` (holds
  default address, retiring bus address, and scratch buffer until completion
  confirms cancellation).
- `DISCONNECTED` (on detach) or `FAILED` (on error) once quiesced.

`ready_for_class_drivers` and `configured` remain `false` until full validation
and `SET_CONFIGURATION` succeed.

## Reuse and known descriptor-parser boundary

The engine reuses `bh_usb_parse_device_desc()`, `bh_usb_parse_config_desc()`,
`bh_usb_parse_interface_desc()`, `bh_usb_parse_endpoint_desc()`,
`bh_usb_validate_configuration()`, `bh_usb_descriptor_iter_next()`,
`bh_usb_classify_device()`, and `bh_usb_classify_interface()` without
duplicating parsing logic.

Boundary notes (documented without modifying `descriptor/`):
- **Initial short device descriptor**: `GET_DESCRIPTOR(DEVICE, 8)` returns an
  8-byte prefix. Enumeration validates `bLength == 18`, `bDescriptorType == 1`,
  and speed-appropriate `bMaxPacketSize0` directly, rather than passing the
  partial buffer to `bh_usb_parse_device_desc()`.
- **Speed-aware validation**: the existing parser validates endpoint fields
  independently of the negotiated link speed. Enumeration adds
  `bh_usb_validate_device_for_speed()` and `bh_usb_validate_config_for_speed()`:
  - Low speed: `bMaxPacketSize0 == 8`; interrupt endpoints `<= 8` bytes only;
    bulk and isochronous forbidden.
  - Full speed: `bMaxPacketSize0` in `{8,16,32,64}`; bulk MPS in
    `{8,16,32,64}`; interrupt `<= 64`; iso `<= 1023`; multiplier `== 0`.
  - High speed: `bcdUSB >= 0x0200`; `bMaxPacketSize0 == 64`; bulk MPS `== 512`;
    interrupt/iso `<= 1024`, multiplier `<= 2`, `bInterval` in `1..16`.
  - Unknown speed: rejected (`BH_USB_ERR_UNSUPPORTED`).
- **Configuration buffer limit**: `BH_USB_ENUM_CONFIG_BUF_SIZE` defaults to
  `1024` bytes (lower than `BH_USB_DESC_MAX_CONFIGURATION_BYTES == 4096`) to
  keep per-device memory compact. Configurations larger than the buffer fail
  closed with `BH_USB_ERR_LIMIT`. Override at compile time if needed.
- **No string fetches during enumeration**: string descriptors (`iManufacturer`,
  `iProduct`, `iSerialNumber`) are not queried in this milestone; they remain
  available for class drivers / device info queries later.
- **Prior validation gap carried forward**: Clang/libFuzzer testing for
  `BH-USB-P0-001` (`descriptor/`) was not executed in this task and remains
  open.

## Memory and stack footprint

Measured on Ubuntu 24.04 x86_64 with GCC 13.3.0 (`-std=c11 -O2 -ffreestanding -fno-builtin -nostdlib -fstack-usage`):

- Dynamic heap allocation: **0 bytes** (no `malloc`/`free`/`string.h`).
- Global mutable state: **0 bytes**.
- Floating point: **none**.
- Undefined external symbols (`nm -u`):
  - `usb_control.o`: **none**
  - `usb_address_pool.o`: **none**
  - `usb_enum.o`: only `bh_usb_*` symbols from `usb_descriptor`, `usb_control`,
    and `usb_address_pool`.
- Struct sizes (default limits: `MAX_DEVICES=8`, `MAX_INTERFACES=16`,
  `CONFIG_BUF_SIZE=1024`):
  - `sizeof(bh_usb_address_pool_t)`: `48` bytes
  - `sizeof(bh_usb_device_t)`: `1808` bytes (includes `1024`-byte `scratch`)
  - `sizeof(bh_usb_enumerator_t)`: `14632` bytes
- Largest stack frames:
  - `bh_usb_validate_config_for_speed`: `176` bytes (static)
  - `bh_usb_enum_on_completion`: `176` bytes (static)
  - `submit_step`: `160` bytes (dynamic, bounded)
  - `bh_usb_enum_init`: `112` bytes (static)
  - `bh_usb_enum_tick`: `80` bytes (static)
  - `bh_usb_control_prepare`: `32` bytes (static)
  - `bh_usb_address_pool_alloc`: `24` bytes (static)

## Verification results

Standalone build commands:

```sh
cmake -G Ninja -S quality/tests/usb_enumeration -B build/usb-enumeration-tests
cmake --build build/usb-enumeration-tests
ctest --test-dir build/usb-enumeration-tests --output-on-failure
```

| Configuration | Compiler | Flags | Result |
|---|---|---|---|
| Host GCC (Windows MSYS2 UCRT64) | GCC 15.2.0 | `-std=c11 -UNDEBUG -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror` | **8/8 PASS** (0.54 s) |
| Host Clang + ASan + UBSan (WSL) | Clang 18.1.3 | Same + `-fsanitize=address,undefined -fno-omit-frame-pointer -g` | **8/8 PASS** (0.07 s) |
| Host GCC + ASan + UBSan (WSL) | GCC 13.3.0 | Same + `-fsanitize=address,undefined -fno-omit-frame-pointer -g` | **8/8 PASS** (0.08 s) |
| Freestanding object build (WSL) | GCC 13.3.0 | `-std=c11 -O2 -ffreestanding -fno-builtin -nostdlib -Werror -fstack-usage` | **PASS** (0 libc symbols) |

Cross-architecture builds (`x86_64`, `arm64`, `arm32`, `riscv64`, `riscv32`) were
**not** executed for this milestone and are not claimed as qualified.

## Test coverage (8 executables)

- `test_control_requests`: setup packet LE round-trip, `SET_ADDRESS`/`SET_CONFIGURATION`/`GET_CONFIGURATION`/`SET_INTERFACE`, invalid `bh_usb_control_prepare` arguments.
- `test_address_pool`: default address `0` serialization, 127-address exhaustion, no duplicate allocation, retiring-address reuse guard.
- `test_enumeration`: LS keyboard, FS mouse, HS mass-storage, FS CDC ACM serial, FS composite (HID + MSC), multi-config deterministic selection (default, explicit alt, missing), 200 repeated attach/enumerate/detach cycles with zero leaks.
- `test_timeouts`: delayed transfer within timeout, single dropped completion retry recovery, permanent drop exhausting retries to `BH_USB_ERR_TIMEOUT`.
- `test_disconnect`: disconnect during reset, disconnect during in-flight transfer with async cancel (`CLEANUP_WAIT`, busy reattach refusal, flush, reconnect with fresh generation), reset failure cleanup.
- `test_malformed_device`: invalid short device descriptor, `<8`-byte short response, invalid `bMaxPacketSize0`, USB 3.x rejection, LS bulk endpoint, HS 64-byte bulk endpoint, zero-length inner descriptor, oversized config (`>1024`), truncated config reply, address pool exhaustion, `STALL` response.
- `test_stale_completion`: duplicate completion auto-ignored, bogus `transaction_id` rejected as `BH_USB_ERR_STALE`, zero `transaction_id` rejected, non-existent port ignored.
- `test_multiple_devices`: 4 simultaneous devices sharing default address `0` sequentially without duplicate addresses, isolated detach, two independent `bh_usb_enumerator_t` instances (reentrancy).
