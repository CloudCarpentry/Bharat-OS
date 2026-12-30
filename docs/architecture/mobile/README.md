---
title: Native Bharat Mobile OS Architecture and Hardware Capability Matrix
status: Active
owner: Mobile Working Group
last_updated: 2026-12-27
tags:
  - docs
  - architecture
  - mobile
  - telephony
see_also:
  - AT_RESPONSE_PARSER.md
  - AT_TRANSACTION_CLIENT.md
  - MODEM_STATUS_MONITOR.md
---
# Native Bharat Mobile OS Architecture

## 1. Native vs. Compatibility Personality Separation

Bharat Mobile OS is built directly on the **Bharat Microkernel** (`MMU_FULL`, per-core scheduling, capability-mediated IPC, and userland system services `namesvc`, `process_manager`, `vm_manager`).

- **Native Mobile Stack**: All telephony, SIM, cellular data, and mobile lifecycle policies live in userland services (`core/services/mobile/`) communicating over capability-checked fixed-width IPC (`interface/contracts/mobile/bharat_telephony_v1.h`). No new kernel syscalls are added for telephony.
- **GUI & Display Guidelines (ADR-035 / ADR-034)**:
  - Headless mobile targets (`*_mobile_headless.yaml`) use **Tier 0** (`BHARAT_BOOT_GUI=OFF`, zero display bloat).
  - Graphical mobile targets (`*_mobile_gui.yaml`) use **Tier 2** (`BHARAT_ENABLE_FBUI=ON`, `BHARAT_UI_LVGL=ON`, `480x800` portrait display, `virtio-tablet-pci` followed by `virtio-multitouch-pci`), routing through `experience/shell/`, `display_broker`, and capability-mediated `inputmgr` (never mapping screen memory directly into apps or adding a second shell).
- **Optional Android / Linux Personalities**: Android (`*_mobile_*_android.yaml`) and Linux (`*_mobile_*_linux.yaml`) remain strictly separate optional personalities. Native mobile targets (`*_mobile_headless.yaml`, `*_mobile_gui.yaml`) exclude `android_layer` and `linux_layer`.

## 2. Mobile Hardware Abstraction & Cellular Modem Architecture

```
Native Mobile Apps (experience/mobile/cli/mobile_ctl.c)
        │  Capability-checked IPC (BH_TEL_CAP_*)
        ▼
Native Telephony Service (core/services/mobile/sim_cellular_service.c)
        │  bh_modem_backend_ops_t (bounded commands + timeouts + async event queue)
        ├──► Simulated Backend (sim_modem_v1, is_simulated=1, QEMU/host)
        └──► Physical Backend  (physical_unsupported -> BH_TEL_ERR_UNSUPPORTED)
```

- **No Android RIL / Linux Daemon**: Modem transport is abstracted behind `bh_modem_backend_ops_t` (`core/drivers/modem/modem_backend.h`) with explicit monotonic timeouts and bounded event queues.
- **Fail-Closed Physical Path**: Until real USB/UART/PCIe QMI/MBIM/AT hardware drivers are integrated, `bh_modem_phys_backend_ops()` returns `BH_TEL_ERR_UNSUPPORTED` on every operation.
- **Bounded AT Parsing**: The freestanding streaming AT response parser (`core/drivers/modem/at_response_parser.c`) classifies final codes and URCs with caller-owned fixed buffers. See [AT_RESPONSE_PARSER.md](AT_RESPONSE_PARSER.md). The bounded command transaction client (`core/drivers/modem/at_transaction_client.c`) adds one in-flight command, echo/solicited/URC separation, deadlines, cancellation, and quiet-period recovery. See [AT_TRANSACTION_CLIENT.md](AT_TRANSACTION_CLIENT.md). The bounded modem status monitor (`core/drivers/modem/modem_status_monitor.c`) runs CPIN/CREG/COPS/CSQ queries and parses SIM, registration, operator, and signal status with URC updates. See [MODEM_STATUS_MONITOR.md](MODEM_STATUS_MONITOR.md). All are host-tested only and not wired into the runtime yet.

## 3. SIM Security Model

- All `mobile.telephony` IPC operations require explicit capability bits (`BH_TEL_CAP_READ_STATE`, `BH_TEL_CAP_CALL_CONTROL`, `BH_TEL_CAP_SMS_READ`, `BH_TEL_CAP_SMS_SEND`, `BH_TEL_CAP_DATA_CONTROL`, `BH_TEL_CAP_RADIO_POWER`, `BH_TEL_CAP_SIM_ADMIN`).
- `bh_sim_status_t` never exposes raw PINs, PUKs, IMSIs, or authentication keys.
- Failed PIN attempts decrement `pin_retries_left` and transition to `BH_SIM_STATE_PUK_REQUIRED` on exhaustion.

## 4. Simulation vs. Hardware Evidence

- Every simulated struct (`bh_modem_info_t`, `bh_sim_status_t`, `bh_reg_status_t`, `bh_signal_quality_t`, `bh_call_info_t`, `bh_sms_message_t`, `bh_data_session_t`, `bh_modem_event_t`) carries `is_simulated = 1`.
- Simulated tests never print physical hardware qualification markers and never claim real cellular calls, SMS, or mobile data work without physical modem hardware and an authorized cellular network.

## 5. Hardware Capability & Architecture Support Matrix

| Capability / Component | ARM64 (`qemu-virt`) | RISC-V64 (`virt`) | x86_64 (`q35`) | Future PinePhone (`A64`) |
|---|---|---|---|---|
| Native Microkernel & IPC | REAL (QEMU) | REAL (QEMU) | REAL (QEMU) | PLANNED |
| Headless Mobile Target | `arm64_mobile_headless` | `riscv64_mobile_headless` | `x86_64_mobile_headless` | PLANNED (`pinephone_a64`) |
| GUI Mobile Target | `arm64_mobile_gui` | `riscv64_mobile_gui` | `x86_64_mobile_gui` | PLANNED |
| Native Smartphone Pack | `smartphone_arm64` (BLOCKED on `MMU_FULL` proof) | `smartphone_riscv64` (BLOCKED on `MMU_FULL` proof) | `smartphone_x86_64` (BLOCKED on `MMU_FULL` proof) | PLANNED |
| Telephony IPC Contract v1 | REAL (`bharat_telephony_v1.h`) | REAL (`bharat_telephony_v1.h`) | REAL (`bharat_telephony_v1.h`) | REAL |
| Simulated Cellular Service | SIMULATED (`sim_modem_v1`) | SIMULATED (`sim_modem_v1`) | SIMULATED (`sim_modem_v1`) | N/A |
| Physical Cellular Modem (EG25-G / QMI / AT) | UNSUPPORTED | UNSUPPORTED | UNSUPPORTED | REQUIRED (UART/USB) |

## 6. WP-003 Bootable Mobile Runtime Architecture

In graphical mobile builds (`x86_64_mobile_gui`, `arm64_mobile_gui`, `riscv64_mobile_gui`), `init` (`BHARAT_DEFAULT_INIT_PROFILE=MOBILE`) spawns independent native userspace processes:
- `namesvc` & `process_manager` & `vm_manager`
- `display_broker` & `input_service`
- `mobile_telephony` (`core/services/mobile/main.c`) registering `"mobile.telephony"`
- `device_power` (`core/services/device_power/main.c`) registering `"system.device_power"`
- `gui_showcase` (`experience/apps/gui_showcase/main.c` + `experience/mobile/ui/mobile_ui.c`) rendering the LVGL mobile launcher, Anku mascot, themes, and apps (Phone, Messages, Contacts, Connectivity, Power, System Info) over authenticated kernel IPC (`bharat_ipc_call_ex` / `bharat_ipc_answer_and_recv`).

### Kernel IPC Payload Ceiling (`<= 72 bytes`)
`BHARAT_IPC_CONTRACT_PAYLOAD_MAX` is `72` bytes (`128 - 56`). `bharat_mobile_native_ipc.c` and `bharat_power_native_ipc.c` transparently transfer SMS via bounded 64-byte chunks (`BH_TEL_OP_SEND_SMS_CHUNK` / `BH_TEL_OP_RECV_SMS_CHUNK`) and thermal telemetry via `BH_PWR_OP_GET_THERMAL_SUMMARY` (24 bytes) + `BH_PWR_OP_GET_THERMAL_ZONE` (8 bytes).

### WP-003R Security Hardening & Portrait Display
- **Deny-by-default ACLs**: Both `mobile.telephony` (`BH_TEL_OP_GRANT_CLIENT` / `BH_TEL_OP_REVOKE_CLIENT`) and `system.device_power` (`BH_PWR_OP_GRANT_CLIENT` / `BH_PWR_OP_REVOKE_CLIENT`) deny all clients by default. Trusted `init` (`pid <= 8` with `BH_IPC_AUTHORITY_TYPE_PROCESS`) provisions explicit capability grants bound to `(sender_pid, process_object_id, boot_session_id)`.
- **PID-reuse & session eviction**: Any mismatch in `process_object_id` or `boot_session_id` evicts the stale ACL entry and any active SMS assembly sessions, returning `BH_TEL_ERR_UNAUTHORIZED` / `BH_PWR_ERR_UNAUTHORIZED`.
- **x86_64 Portrait (`480x800`)**: `core/arch/x86/x86_64/boot/boot.S` and `core/arch/x86/x86_64/boot_video_efi.c` select `480x800` when `BHARAT_PROFILE_MOBILE` is enabled while preserving `1024x768` for desktop targets.

### Build and QEMU Launch Commands
**Linux / WSL:**
```bash
python3 tools/test/qemu_mobile_e2e.py --arch all --timeout 90
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/arm64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/riscv64_mobile_gui.yaml --input --click 55 230
python3 tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/x86_64_mobile_gui.yaml --input --click 55 230
```
**Windows PowerShell:**
```powershell
.\nirmaan.ps1 build arm64_mobile_gui
python tools/test/qemu_mobile_e2e.py --arch all --timeout 90
python tools/test/qemu_gui_smoke.py --target delivery/targets/qemu/arm64_mobile_gui.yaml --input --click 55 230
```

| Wi-Fi / Bluetooth / GNSS / Audio / Camera | UNSUPPORTED | UNSUPPORTED | UNSUPPORTED | REQUIRED |
| Battery / Charging / Thermal PMIC | UNSUPPORTED | UNSUPPORTED | UNSUPPORTED | REQUIRED (AXP803) |

## 7. Required Future PinePhone (Allwinner A64) Board Support

To bring up Bharat Mobile OS on physical PinePhone hardware:
1. Board manifest (`platform/boards/pinephone_a64/`) with Allwinner A64 DTB, UART0 console, and MMIO regions.
2. AXP803 PMIC driver for battery, charging, and modem power rail sequencing.
3. Quectel EG25-G physical modem backend implementing `bh_modem_backend_ops_t` over USB/UART (AT + QMI/MBIM).
4. MIPI-DSI panel + Goodix GT917S touch + I2S audio codec drivers.
