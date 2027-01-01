# BH-AUTO-002C — Native CAN Client SDK and Multi-ECU Automotive Demonstration

**Branch:** `feature/bh-auto-002c-can-sdk`  
**Base:** `developer` (`af41605`)  
**Status Summary:**
- Host CAN SDK & Multi-ECU Simulation: `HOST_PASS` (10/10 CTest CAN/ISO-TP/UDS/vehicle tests, 24/24 DBC codegen tests, ASan+UBSan clean)
- ARM64 Automotive Kernel Boot (`arm64_automotive_headless.yaml`): `PASS` (23/23 boot contract markers)
- Native QEMU Multi-ECU CAN Runtime: `BLOCKED` (native IPC adapter fails closed with `BH_ERR_NOT_SUPPORTED`; see Blocker Report)
- Physical Hardware: `HARDWARE_NOT_TESTED`

---

## 1. Deliverables Implemented

1. **Reusable Native CAN Client SDK (`bharat_libcan_client` / `libcan_client`)**
   - `core/lib/can_client/include/bharat/can_client/can_client.h`
   - `core/lib/can_client/src/can_client.c`
   - `core/lib/can_client/src/can_client_native_ipc.c`
   - `core/lib/can_client/CMakeLists.txt` (registered in `core/lib/CMakeLists.txt`)
   - Design properties:
     - Transport-independent backend (`bh_can_transport_ops_t`) separated from the native IPC adapter (`bh_can_native_ipc_transport()`, `bh_can_native_ipc_init()`).
     - Caller-owned bounded receive ring (`bh_can_rx_slot_t *`), zero heap allocation, zero busy polling, fixed-width types, zero POSIX/Linux or `<string.h>` dependencies.
     - Fail-closed native IPC adapter returning `BH_ERR_NOT_SUPPORTED` when no endpoint capability or shared-buffer transport is bound.
     - Supports connect, register, release, controller selection, filter subscribe/unsubscribe, send, RX delivery/receive, state/stats query, timeout tracking, overflow backpressure, and service restart filter replay.

2. **Read-Only Simulated EV Multi-ECU Components (`examples/vehicle/multi_ecu/`)**
   - `vehicle_ev.dbc` + build-time `dbc_codegen.py` catalogue (`11` signals across `0x180`, `0x280`, `0x380`).
   - `ecu_battery.c`: Synthetic pack voltage, pack current, SoC, cell temperature, diagnostic status, and sequence nibble.
   - `ecu_motor.c`: Synthetic motor speed, motor temperature, operational status.
   - `ecu_thermal.c`: Synthetic coolant temperature, monitoring status, over-temperature diagnostic event.
   - `ecu_diag.c`: Read-only UDS (`0x22` ReadDataByIdentifier for `0xF190` 17-byte VIN & `0xD001` health; `0x19` ReadDTCInformation) over ISO-TP multi-frame (`bh_isotp_*`, `bh_uds_*`), with timeout and negative-response (`0x7F`) handling.
   - `central_monitor.c`: Subscribes via `libcan_client`, decodes via `bh_vehicle_signal_decode_frame()`, tracks per-ECU freshness, flags `DEGRADED_MISSING` / `DEGRADED_STALE` / `FAULT_MALFORMED` / `FAULT_BUS_OFF` / `FAULT_OVERFLOW`, and formats deterministic JSON telemetry (`"simulated": true, "read_only": true`).
   - All telemetry is synthetic and read-only; no physical actuator commands are generated.

3. **Automated Host & Fault-Simulation Tests (`quality/tests/host/`)**
   - `test_can_client_sdk.c` (`host_test_can_client_sdk`)
   - `test_multi_ecu_sim.c` (`host_test_multi_ecu_sim`) — exercises all 11 required fault scenarios:
     1. Missing ECU (`DEGRADED_MISSING` / `DEGRADED_STALE`)
     2. Stale signal (`DEGRADED_STALE`)
     3. Malformed frame (`FAULT_MALFORMED`)
     4. Receive queue overflow (`FAULT_OVERFLOW` + `rx_drops_overflow`)
     5. Controller bus-off (`FAULT_BUS_OFF`)
     6. Simulated controller recovery (`HEALTH_OK`)
     7. ECU restart (`restart_count++` and telemetry recovery)
     8. Diagnostic timeout (`BH_ERR_TIMEOUT` and `timeouts++`)
     9. Unauthorized client access (`BH_ERR_ACCESS_DENIED`)
     10. Service restart (`bh_can_client_handle_service_restart()` + filter replay)
     11. Duplicate / out-of-order application messages (`duplicate_or_ooo_frames > 0`)

---

## 2. Cross-Architecture Code Size & Memory Footprint

### `libbharat_libcan_client.a` (`llvm-size`, `.data = 0`, `.bss = 0` on all 5 architectures)

| Architecture | Preset | `.text` (bytes) | `.data` (bytes) | `.bss` (bytes) |
|---|---|---:|---:|---:|
| **ARM64** | `arm64-edge` | 7,032 | 0 | 0 |
| **x86_64** | `x86_64-qemu-desktop-release` | 4,470 | 0 | 0 |
| **RISC-V 64** | `riscv64-edge` | 3,172 | 0 | 0 |
| **ARM32** | `arm32-qemu-mmu-lite-headless` | 5,708 | 0 | 0 |
| **RISC-V 32** | `riscv32-qemu-mmu-lite-headless` | 4,792 | 0 | 0 |

### Simulated ECU Static State Footprint (`sizeof()` on x86_64 host)

| Component | Static Struct Size (bytes) | Notes |
|---|---:|---|
| `bh_can_client_t` | 336 | Excluding caller-owned RX ring |
| `bh_ev_battery_ecu_t` | 1,128 | Includes 8-slot RX ring |
| `bh_ev_motor_ecu_t` | 1,120 | Includes 8-slot RX ring |
| `bh_ev_thermal_ecu_t` | 1,120 | Includes 8-slot RX ring |
| `bh_ev_diag_ecu_t` | 2,032 | Includes ISO-TP TX/RX buffers + UDS DID/DTC tables |
| `bh_ev_central_monitor_t` | 3,952 | Includes 32-slot RX ring + 11-signal store |

---

## 3. Measured Host Latency (`test_can_client_sdk` / `test_multi_ecu_sim`)

*(Host x86_64 measurements; not physical hardware WCET.)*

| Metric | p50 (ns) | p95 (ns) | p99 (ns) |
|---|---:|---:|---:|
| `bh_can_client_send()` (no sanitizer) | 61 | 90 | 143 |
| Multi-ECU 3-frame cycle + decode (no sanitizer) | 1,813 | 2,070 | 55,258 |
| ISO-TP multi-frame UDS `0x22` (`0xF190` 17-byte VIN) | 1,966 | 5,759 | 5,759 |

---

## 4. Native QEMU Automotive Runtime Blocker Report

- `python3 tools/build.py all --target-yaml delivery/targets/qemu/arm64_automotive_headless.yaml --smoke` **passed** kernel + `user_init` boot (`23/23` boot contract markers, evidence written to `build/evidence/arm64_automotive_headless_evidence.json`).
- Native multi-ECU CAN execution inside QEMU is **`BLOCKED`** because:
  1. `bh_can_native_ipc_init()` / `bh_can_native_ipc_transport()` requires an approved shared-buffer or extended IPC transport for `can_ipc_request_t` (which exceeds the 8-byte RTOS inline control payload limit) and live `canmgr_service` endpoint capability wiring in `init`.
  2. Per `AGENTS.md`, `libcan_client` fails closed with `BH_ERR_NOT_SUPPORTED` rather than truncating payloads or bypassing capability authority.

---

## 5. Verification Gates

| Gate | Command | Result |
|---|---|---|
| CAN / SDK / Multi-ECU / ISO-TP / UDS / Vehicle CTest | `ctest --test-dir build/host-test -R "can\|isotp\|uds\|vehicle\|multi_ecu" --output-on-failure` | `HOST_PASS` (10/10 passed) |
| DBC Codegen Unit Tests | `python3 -m unittest tools/vehicle/tests/test_dbc_codegen.py` | `HOST_PASS` (24/24 passed) |
| ASan + UBSan (`test_can_client_sdk`, `test_multi_ecu_sim`) | `clang -fsanitize=address,undefined ...` | `HOST_PASS` (0 errors) |
| ARM64 Automotive Build & QEMU Smoke | `python3 tools/build.py all --target-yaml delivery/targets/qemu/arm64_automotive_headless.yaml --smoke` | `PASS` (boot markers 23/23; native CAN runtime `BLOCKED`) |
| Cross-Arch `bharat_libcan_client` Builds | `x86_64`, `arm64`, `riscv64`, `arm32`, `riscv32` | `PASS` (5/5 built, 0 warnings) |
| Syscall ABI Check | `python3 tools/abi/syscall_abi.py --check` | `PASS` |
| Agent Verification Linters | `python3 tools/agents/verify.py --changed-files ...` | `PASS` |
