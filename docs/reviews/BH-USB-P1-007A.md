# BH-USB-P1-007A — Portable USB Hub Protocol, Multi-Device Topology and Hotplug Lifecycle

## Scope

Implemented a freestanding C11 module under `core/drivers/bus/usb/hub/`:

- `usb_hub.h/.c`: USB 2.0 hub descriptor parsing, hub/port status decoding,
  interrupt change bitmap parsing, hub device protocol/TT support reporting,
  and class request builders (GET_STATUS, SET/CLEAR_FEATURE, port power,
  reset, suspend/resume).
- `usb_topology.h/.c`: bounded topology manager with root/external hubs,
  nested hubs, parent-child links, stable paths, address ownership and
  duplicate prevention.
- `usb_hotplug.h/.c`: deterministic port/device hotplug lifecycle with
  debounce, reset, enumeration, activation, removal, overcurrent and retry
  handling using an injectable clock.
- Standalone CMake and tests under `quality/tests/usb_hub/`.

## Memory footprint (host x86_64, GCC 13.3.0)

| Item | Bytes |
|---|---:|
| `bh_usb_hub_descriptor_t` | 74 |
| `bh_usb_hub_status_t` | 8 |
| `bh_usb_hub_port_status_t` | 16 |
| `bh_usb_topo_node_t` | 164 |
| `bh_usb_topology_t` (128 nodes) | 21080 |
| `bh_usb_hotplug_port_t` | 88 |
| `bh_usb_hotplug_manager_t` (32 ports) | 2896 |

## Validation

- 7/7 hub tests pass under GCC 13.3.0.
- ASan + UBSan run: 7/7 tests pass.
- Stress test: 20,000 topology operations.
- Malformed descriptor/bitmap inputs tested.

## Non-claims

- No hardware qualification.
- USB 3.x and transaction translator functionality are explicitly reported
  as unsupported.
- No kernel scheduler, HMEM, DMA, xHCI MMIO or filesystem changes.
